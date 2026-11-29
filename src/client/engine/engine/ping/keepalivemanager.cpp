#include "keepalivemanager.h"

#include <algorithm>
#include <wsnet/WSNetCancelableCallback.h>

#include "engine/connectstatecontroller/iconnectstatecontroller.h"
#include "utils/hardcodedsettings.h"
#include "utils/utils.h"

using namespace wsnet;

KeepAliveManager::KeepAliveManager(QObject *parent, IConnectStateController *stateController) : QObject(parent),
    isEnabled_(false), curConnectState_(CONNECT_STATE_DISCONNECTED),
    lifetimeGuard_(std::make_shared<bool>(true))
{
    dnsRetryTimer_.setSingleShot(true);
    connect(stateController, &IConnectStateController::stateChanged, this, &KeepAliveManager::onConnectStateChanged);
    connect(&timer_, &QTimer::timeout, this, &KeepAliveManager::onTimer);
    connect(&dnsRetryTimer_, &QTimer::timeout, this, &KeepAliveManager::doDnsRequest);
}

KeepAliveManager::~KeepAliveManager()
{
    lifetimeGuard_.reset();
    stopAndCancelRequests();
}

void KeepAliveManager::setEnabled(bool isEnabled)
{
    isEnabled_ = isEnabled;
    if (curConnectState_ == CONNECT_STATE_CONNECTED && isEnabled_) {
        dnsRetryTimeoutMs_ = DNS_RETRY_INITIAL_TIMEOUT_MS;
        dnsRetryTimer_.stop();
        doDnsRequest();
    } else {
        stopAndCancelRequests();
    }
}

void KeepAliveManager::onConnectStateChanged(CONNECT_STATE state, DISCONNECT_REASON reason, ConnectError err, const QString &errorDetail, const LocationID &location)
{
    Q_UNUSED(reason);
    Q_UNUSED(err);
    Q_UNUSED(errorDetail);
    Q_UNUSED(location);

    curConnectState_ = state;
    if (state == CONNECT_STATE_CONNECTED && isEnabled_) {
        dnsRetryTimeoutMs_ = DNS_RETRY_INITIAL_TIMEOUT_MS;
        dnsRetryTimer_.stop();
        doDnsRequest();
    } else {
        stopAndCancelRequests();
    }
}

void KeepAliveManager::stopAndCancelRequests()
{
    timer_.stop();
    dnsRetryTimer_.stop();
    dnsRetryTimeoutMs_ = DNS_RETRY_INITIAL_TIMEOUT_MS;
    if (dnsRequest_) {
        dnsRequest_->cancel();
        dnsRequest_.reset();
    }
}

void KeepAliveManager::onTimer()
{
    std::string targetIp;
    for (int i = 0; i < ips_.count(); ++i) {
        if (!ips_[i].bFailed_) {
            targetIp = ips_[i].ip_.toStdString();
            break;
        }
    }
    // if all failed then select random
    if (targetIp.empty() && ips_.count() > 0) {
        int ind = Utils::generateIntegerRandom(0, ips_.count() - 1);
        targetIp = ips_[ind].ip_.toStdString();
    }
    if (targetIp.empty()) {
        return;
    }

    std::weak_ptr<bool> guard = lifetimeGuard_;
    auto callback = [this, guard](const std::string &ip, bool isSuccess, std::int32_t timeMs, bool isFromDisconnectedVpnState) {
        if (guard.expired()) {
            return;
        }
        QMetaObject::invokeMethod(this, [this, guard, ip, isSuccess, timeMs, isFromDisconnectedVpnState] { // NOLINT: false positive for memory leak
            if (guard.expired()) {
                return;
            }
            onPingFinished(ip, isSuccess, timeMs, isFromDisconnectedVpnState);
        }, Qt::QueuedConnection);
    };

    WSNet::instance()->pingManager()->ping(targetIp, std::string(), wsnet::PingType::kIcmp, callback);
}

void KeepAliveManager::onDnsRequestFinished(std::uint64_t requestId, const std::string &hostname, std::shared_ptr<WSNetDnsRequestResult> result)
{
    Q_UNUSED(requestId);
    Q_UNUSED(hostname);

    dnsRequest_.reset();

    if (result && result->error()->isSuccess()) {
        dnsRetryTimeoutMs_ = DNS_RETRY_INITIAL_TIMEOUT_MS;
        dnsRetryTimer_.stop();
        ips_.clear();
        for (const auto &ip : result->ips()) {
            ips_ << IP_DESCR(QString::fromStdString(ip));
        }
        if (curConnectState_ == CONNECT_STATE_CONNECTED && isEnabled_) {
            timer_.start(KEEP_ALIVE_TIMEOUT);
        }
    } else {
        if (curConnectState_ == CONNECT_STATE_CONNECTED && isEnabled_) {
            dnsRetryTimer_.start(dnsRetryTimeoutMs_);
            dnsRetryTimeoutMs_ = std::min(dnsRetryTimeoutMs_ * 2, DNS_RETRY_MAX_TIMEOUT_MS);
        }
    }
}

void KeepAliveManager::onPingFinished(const std::string &ip, bool isSuccess, int32_t timeMs, bool isFromDisconnectedVpnState)
{
    Q_UNUSED(timeMs);
    Q_UNUSED(isFromDisconnectedVpnState);

    QString ipStr = QString::fromStdString(ip);
    for (int i = 0; i < ips_.count(); ++i) {
        if (ips_[i].ip_ == ipStr) {
            ips_[i].bFailed_ = !isSuccess;
            break;
        }
    }
}

void KeepAliveManager::doDnsRequest()
{
    if (dnsRequest_) {
        dnsRequest_->cancel();
        dnsRequest_.reset();
    }

    std::weak_ptr<bool> guard = lifetimeGuard_;
    auto callback = [this, guard](std::uint64_t requestId, const std::string &hostname, std::shared_ptr<WSNetDnsRequestResult> result) {
        if (guard.expired()) {
            return;
        }
        QMetaObject::invokeMethod(this, [this, guard, requestId, hostname, result] { // NOLINT: false positive for memory leak
            if (guard.expired()) {
                return;
            }
            onDnsRequestFinished(requestId, hostname, result);
        }, Qt::QueuedConnection);
    };
    dnsRequest_ = WSNet::instance()->dnsResolver()->lookup(HardcodedSettings::instance().windscribeServerUrl().toStdString(), 0, IpFamily::kIpv4, callback);
}
