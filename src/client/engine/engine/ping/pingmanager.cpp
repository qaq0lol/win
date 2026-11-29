#include "pingmanager.h"

#include <algorithm>
#include <QSet>
#include <QTimeZone>

#include "../connectstatecontroller/iconnectstatecontroller.h"
#include "types/pingtime.h"
#include "utils/extraconfig.h"
#include "utils/utils.h"

using namespace wsnet;

std::atomic<bool> PingManager::s_isBlockedByFirewall_{false};

PingManager::PingManager(QObject *parent, IConnectStateController *stateController,
                         INetworkDetectionManager *networkDetectionManager, const QString &storageSettingName) : QObject(parent),
    connectStateController_(stateController), networkDetectionManager_(networkDetectionManager), storageSettingName_(storageSettingName), pingStorage_(storageSettingName),
    lifetimeGuard_(std::make_shared<bool>(true))
{
    isLogPings_ = ExtraConfig::instance().getLogPings();
    isUseIcmpPings_ = ExtraConfig::instance().getUseICMPPings();

    // Check if pings are disabled and clear existing ping data if so
    if (ExtraConfig::instance().getNoPings()) {
        pingStorage_.clearAllPingData();
        addLog("PingManager::PingManager", "Cleared all existing ping data");
    }

    connect(&pingTimer_, &QTimer::timeout, this, &PingManager::onPingTimer);
    if (connectStateController_) {
        connect(connectStateController_, &IConnectStateController::stateChanged, this, &PingManager::onConnectStateChanged);
    }
}

PingManager::~PingManager()
{
    lifetimeGuard_.reset();
    pingTimer_.stop();
}

void PingManager::setPaused(bool isPaused)
{
    isPaused_ = isPaused;
    if (!isBlocked()) {
        onPingTimer();
    }
}

void PingManager::setBlockedByFirewall(bool isBlocked)
{
    s_isBlockedByFirewall_.store(isBlocked, std::memory_order_relaxed);
}

bool PingManager::isBlockedByFirewall()
{
    return s_isBlockedByFirewall_.load(std::memory_order_relaxed);
}

bool PingManager::isBlocked() const
{
    return isPaused_ || s_isBlockedByFirewall_.load(std::memory_order_relaxed);
}

void PingManager::onConnectStateChanged(CONNECT_STATE state, DISCONNECT_REASON reason, ConnectError err, const QString &errorDetail, const LocationID &location)
{
    Q_UNUSED(reason);
    Q_UNUSED(err);
    Q_UNUSED(errorDetail);
    Q_UNUSED(location);

    if (state == CONNECT_STATE_DISCONNECTED) {
        onPingTimer();
    }
}

void PingManager::updateIps(const QVector<PingIpInfo> &ips)
{
    addLog("PingManager::updateIps", "update ips:" + QString::number(ips.count()));

    // If not disconnected, defer the location update
    if (connectStateController_->currentState() != CONNECT_STATE_DISCONNECTED) {
        pendingIps_ = ips;
        hasPendingIps_ = true;
        if (!ExtraConfig::instance().getNoPings() && !pingTimer_.isActive()) {
            pingTimer_.start(PING_TIMER_INTERVAL);
        }
        addLog("PingManager::updateIps", "Deferring location update until disconnected");
        return;
    }

    // Process the location update immediately (we're disconnected)
    pendingIps_.clear();
    hasPendingIps_ = false;
    processLocationUpdate(ips);
    onPingTimer();
}

void PingManager::clearIps()
{
    addLog("PingManager::clearIps", "Clearing all IPs and stopping ping timer");
    ++iterationId_;
    pingTimer_.stop();
    ips_.clear();
    pendingIps_.clear();
    hasPendingIps_ = false;
    pingStorage_.clearAllPingData();
    pingStorage_.removeUnusedNodes(QSet<QString>());
}

void PingManager::rePingAll()
{
    addLog("PingManager::rePingAll", "Triggered manual re-ping of all nodes");
    if (!networkDetectionManager_->isOnline() || connectStateController_->currentState() != CONNECT_STATE_DISCONNECTED || isBlocked()) {
        addLog("PingManager::rePingAll", "Ignored re-ping: offline, blocked, or not in disconnected state");
        return;
    }

    if (ExtraConfig::instance().getNoPings() || ips_.isEmpty()) {
        return;
    }

    QDateTime curDateTime = QDateTime::currentDateTimeUtc();
    types::NetworkInterface curNetworkInterface;
    networkDetectionManager_->getCurrentNetworkInterface(curNetworkInterface);

    ++iterationId_;
    pingStorage_.setCurrentIterationData(curDateTime.toMSecsSinceEpoch(), curNetworkInterface.networkOrSsid);
    for (auto it = ips_.begin(); it != ips_.end(); ++it) {
        it.value().resetState(false);
        it.value().existThisIp = true;
    }

    onPingTimer();
}

void PingManager::rePingIp(const QString &ip)
{
    addLog("PingManager::rePingIp", "Triggered manual re-ping for IP: " + ip);
    if (!networkDetectionManager_->isOnline() || connectStateController_->currentState() != CONNECT_STATE_DISCONNECTED || isBlocked()) {
        addLog("PingManager::rePingIp", "Ignored single re-ping: offline, blocked, or not in disconnected state");
        return;
    }

    if (ExtraConfig::instance().getNoPings()) {
        return;
    }

    auto it = ips_.find(ip);
    if (it == ips_.end()) {
        addLog("PingManager::rePingIp", "IP not found in ips_: " + ip);
        return;
    }

    PingIpState &pni = it.value();
    if (pni.nowPinging) {
        addLog("PingManager::rePingIp", "Ping already in progress for IP: " + ip);
        pni.isManualPing = true;
        return;
    }

    pni.resetState(false);
    pni.existThisIp = true;
    pni.isManualPing = true;
    pni.nowPinging = true;

    issuePing(pni);
}

void PingManager::issuePing(PingIpState &pni)
{
    // Checking the option ws-use-icmp-pings and force ICMP pings if enabled.
    wsnet::PingType pingType = pni.ipInfo.pingType;
    if (isUseIcmpPings_) {
        pingType = wsnet::PingType::kIcmp;
    }

    std::weak_ptr<bool> guard = lifetimeGuard_;
    const std::uint64_t iterId = iterationId_;
    WSNet::instance()->pingManager()->ping(pni.ipInfo.ip.toStdString(), pni.ipInfo.hostname.toStdString(), pingType,
        [this, guard, iterId](const std::string &ip, bool isSuccess, std::int32_t timeMs, bool isFromDisconnectedVpnState) {
            if (guard.expired()) {
                return;
            }
            QMetaObject::invokeMethod(this, [this, guard, iterId, ip, isSuccess, timeMs, isFromDisconnectedVpnState] { // NOLINT: false positive for memory leak
                if (guard.expired()) {
                    return;
                }
                onPingFinished(ip, isSuccess, timeMs, isFromDisconnectedVpnState, iterId);
            }, Qt::QueuedConnection);
        });
}

bool PingManager::isAllNodesHaveCurIteration() const
{
    return pingStorage_.isAllNodesHaveCurIteration();
}

PingTime PingManager::getPing(const QString &ip) const
{
    return pingStorage_.getPing(ip);
}

void PingManager::setPing(const QString &ip, PingTime pingTime)
{
    pingStorage_.setPing(ip, pingTime);
}

void PingManager::onPingTimer()
{
    // We don't attempt to issue a ping request when state is not DISCONNECTED or Always On+ blocks traffic.
    if (!networkDetectionManager_->isOnline() || connectStateController_->currentState() != CONNECT_STATE_DISCONNECTED || isBlocked())
        return;

    if (ExtraConfig::instance().getNoPings()) {
        return;
    }

    // Process pending location updates first when disconnected
    if (hasPendingIps_) {
        QVector<PingIpInfo> deferredIps = std::move(pendingIps_);
        pendingIps_.clear();
        hasPendingIps_ = false;
        processLocationUpdate(deferredIps);
    }

    if (ips_.isEmpty())
        return;

    QDateTime curDateTime = QDateTime::currentDateTimeUtc();
    QDateTime nextDateTime = QDateTime::fromMSecsSinceEpoch(pingStorage_.currentIterationTime(), QTimeZone::utc()).addSecs(NEXT_PERIOD_SECS);

    // if the network has changed or ping by time, then re-ping all nodes
    types::NetworkInterface curNetworkInterface;
    networkDetectionManager_->getCurrentNetworkInterface(curNetworkInterface);
    if (pingStorage_.currentIterationTime() == 0 || curDateTime > nextDateTime || curNetworkInterface.networkOrSsid != pingStorage_.currentIterationNetworkOrSsid()) {
        ++iterationId_;
        pingStorage_.setCurrentIterationData(curDateTime.toMSecsSinceEpoch(), curNetworkInterface.networkOrSsid);
        for (auto it = ips_.begin(); it != ips_.end(); ++it) {
            it.value().resetState(false);
            it.value().existThisIp = true;
        }
        if (curDateTime > nextDateTime)
            addLog("PingManager::onPingTimer", "Re-ping all nodes by time");
        else
            addLog("PingManager::onPingTimer", "Re-ping all nodes by network change");
    }

    int inFlightPings = 0;
    for (auto it = ips_.cbegin(); it != ips_.cend(); ++it) {
        if (it.value().nowPinging) {
            ++inFlightPings;
        }
    }

    if (inFlightPings >= MAX_CONCURRENT_PINGS) {
        return;
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    for (auto it = ips_.begin(); it != ips_.end(); ++it) {
        if (inFlightPings >= MAX_CONCURRENT_PINGS) {
            break;
        }

        PingIpState &pni = it.value();

        if (pni.nowPinging)
            continue;

        if (pni.latestPingFailed) {
            if (pni.nextTimeForFailedPing == 0 || nowMs >= pni.nextTimeForFailedPing) {
                pni.nowPinging = true;
                ++inFlightPings;
                addLog("PingManager::onPingTimer", "start ping because latest ping failed: " + it.key());
                issuePing(pni);
            }
        } else if (pni.iterationTime != pingStorage_.currentIterationTime()) {
            addLog("PingManager::onPingTimer", QString::fromLatin1("ping new node: %1 (%2 - %3)").arg(pni.ipInfo.ip, pni.ipInfo.city, pni.ipInfo.nick));
            pni.nowPinging = true;
            ++inFlightPings;
            issuePing(pni);
        }
    }
}

void PingManager::onPingFinished(const std::string &ip, bool isSuccess, int32_t timeMs, bool isFromDisconnectedVpnState, std::uint64_t iterId)
{
    QString ipStr = QString::fromStdString(ip);

    if (iterId != iterationId_) {
        addLog("PingManager::onPingFinished", QString::fromLatin1("discarding stale ping callback (iter %1 != %2): %3").arg(iterId).arg(iterationId_).arg(ipStr));
        return;
    }

    auto itNode = ips_.find(ipStr);
    if (itNode == ips_.end()) {
        return;
    }
    itNode->nowPinging = false;

    // Note: we only issue ping requests in the disconnected state.  However, it is possible we transitioned to the
    // connecting/connected state between the time the ping request was issued to PingHost and when it was executed.
    PingIpState &p = itNode.value();
    bool wasManual = p.isManualPing;
    p.isManualPing = false;

    const bool isDisconnectedNow = (connectStateController_->currentState() == CONNECT_STATE_DISCONNECTED);

    if (isSuccess) {
        p.nextTimeForFailedPing = 0;
        p.latestPingFailed = false;
        p.failedPingsInRow = 0;

        // If the ping was executed in the connected state, we'll mark it as never happening and reissue it when
        // we're back in the disconnected state.
        if (isFromDisconnectedVpnState && isDisconnectedNow) {
            p.iterationTime = pingStorage_.currentIterationTime();
            pingStorage_.setPing(ipStr, timeMs);
            emit pingInfoChanged(ipStr, timeMs);
            addLog("PingManager::onPingFinished", QString::fromLatin1("ping successful: %1 (%2 - %3) %4ms").arg(p.ipInfo.ip, p.ipInfo.city, p.ipInfo.nick).arg(timeMs));
        }
        else {
            addLog("PingManager::onPingFinished", QString::fromLatin1("discarding ping while not disconnected: %1 (%2 - %3) %4ms").arg(p.ipInfo.ip, p.ipInfo.city, p.ipInfo.nick).arg(timeMs));
        }
    }
    else {
        if (!isFromDisconnectedVpnState || !isDisconnectedNow || isBlocked()) {
            addLog("PingManager::onPingFinished", QString::fromLatin1("discarding failed ping while not disconnected or blocked: %1 (%2 - %3)").arg(p.ipInfo.ip, p.ipInfo.city, p.ipInfo.nick));
            return;
        }

        p.failedPingsInRow++;

        if (wasManual || p.failedPingsInRow >= MAX_FAILED_PING_IN_ROW) {
            p.latestPingFailed = true;
            p.failedPingsInRow = 0;
            p.nextTimeForFailedPing = QDateTime::currentMSecsSinceEpoch() + 1000 * 60;
            p.curDelayForFailedPing = MIN_DELAY_FOR_FAILED_IN_ROW_PINGS;

            p.iterationTime = pingStorage_.currentIterationTime();
            pingStorage_.setPing(ipStr, PingTime::PING_FAILED);
            emit pingInfoChanged(ipStr, PingTime::PING_FAILED);

            addLog("PingManager::onPingFinished", QString::fromLatin1("ping failed: %1 (%2 - %3)").arg(p.ipInfo.ip, p.ipInfo.city, p.ipInfo.nick));
        }
        else {
            p.latestPingFailed = true;
            p.curDelayForFailedPing = exponentialBackoff_GetNextDelay(p.curDelayForFailedPing);
            p.nextTimeForFailedPing = QDateTime::currentMSecsSinceEpoch() + 1000 * p.curDelayForFailedPing;
        }
    }

    if (isLogPings_ && pingStorage_.isAllNodesHaveCurIteration()) {
        addLog("PingManager::onPingFinished", "All nodes have the same iteration time");
    }

    if (isDisconnectedNow && networkDetectionManager_->isOnline() && !isBlocked()) {
        QMetaObject::invokeMethod(this, &PingManager::onPingTimer, Qt::QueuedConnection);
    }
}

int PingManager::exponentialBackoff_GetNextDelay(int curDelay, float factor, float jitter, float maxDelay)
{
    float res = std::min((float)curDelay * factor, maxDelay);
    return res + Utils::generateDoubleRandom(0, res * jitter);
}


void PingManager::processLocationUpdate(const QVector<PingIpInfo> &ips)
{
    addLog("PingManager::processLocationUpdate", "Processing location update with " + QString::number(ips.count()) + " ips");

    for (auto it = ips_.begin(); it != ips_.end(); ++it) {
        it.value().existThisIp = false;
    }

    QSet<QString> ipsSet;
    for (const PingIpInfo &ip_info : std::as_const(ips)) {
        ipsSet.insert(ip_info.ip);
        auto it = ips_.find(ip_info.ip);
        if (it == ips_.end()) {
            pingStorage_.initPingDataIfNotExists(ip_info.ip);
            PingTime pingTime;
            qint64 iterTime;
            pingStorage_.getPingData(ip_info.ip, pingTime, iterTime);
            ips_[ip_info.ip] = PingIpState(ip_info, iterTime, pingTime == PingTime::PING_FAILED);
        }
        else {
            it.value().ipInfo = ip_info;
            it.value().existThisIp = true;
        }
    }

    // remove unused ips
    auto it = ips_.begin();
    while (it != ips_.end()) {
        if (!it.value().existThisIp) {
            addLog("PingManager::processLocationUpdate", "removed unused ip: " + it.key());
            it = ips_.erase(it);
        }
        else {
            ++it;
        }
    }

    // update ips in the ping storage
    pingStorage_.removeUnusedNodes(ipsSet);

    // Check if pings are disabled via ws-no-pings flag
    if (ExtraConfig::instance().getNoPings()) {
        addLog("PingManager::processLocationUpdate", "Pings disabled by ws-no-pings flag - timer not started, clearing ping data");
        pingTimer_.stop();
        pingStorage_.clearAllPingData();
        return;
    }

    pingTimer_.start(PING_TIMER_INTERVAL);
}

void PingManager::addLog(const QString &tag, const QString &str)
{
    if (isLogPings_)
        qCDebug(LOG_PING) << tag << storageSettingName_  << "   " << str;
}
