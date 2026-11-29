#include "customconfiglocationsmodel.h"

#include <algorithm>
#include <limits>

#include <QFile>
#include <QTextStream>
#include <wsnet/WSNetCancelableCallback.h>

#include "customconfiglocationinfo.h"
#include "engine/customconfigs/ovpncustomconfig.h"
#include "engine/customconfigs/wireguardcustomconfig.h"
#include "engine/networkdetectionmanager/inetworkdetectionmanager.h"
#include "utils/log/categories.h"
#include "utils/networkingvalidation.h"
#include "utils/ws_assert.h"

namespace locationsmodel {

using namespace wsnet;

CustomConfigLocationsModel::CustomConfigLocationsModel(QObject *parent, IConnectStateController *stateController, INetworkDetectionManager *networkDetectionManager) : QObject(parent),
    pingManager_(this, stateController, networkDetectionManager, "pingStorageCustomConfigs"),
    lifetimeGuard_(std::make_shared<bool>(true))
{
    connect(&pingManager_, &PingManager::pingInfoChanged, this, &CustomConfigLocationsModel::onPingInfoChanged);
    if (networkDetectionManager) {
        connect(networkDetectionManager, &INetworkDetectionManager::onlineStateChanged, this, &CustomConfigLocationsModel::onOnlineStateChanged);
    }
}

CustomConfigLocationsModel::~CustomConfigLocationsModel()
{
    lifetimeGuard_.reset();
    cancelAllDnsRequests();
}

void CustomConfigLocationsModel::cancelAllDnsRequests()
{
    for (auto it = inFlightDnsRequests_.begin(); it != inFlightDnsRequests_.end(); ++it) {
        if (it.value()) {
            it.value()->cancel();
        }
    }
    inFlightDnsRequests_.clear();
    manualResolveHostnames_.clear();
}

void CustomConfigLocationsModel::startDnsLookup(const QString &hostname, bool isManual)
{
    if (isManual) {
        manualResolveHostnames_.insert(hostname);
    }

    if (inFlightDnsRequests_.contains(hostname)) {
        return;
    }

    for (CustomConfigWithPingInfo &config : pingInfos_) {
        for (RemoteItem &ri : config.remotes) {
            if (ri.isHostname && ri.ipOrHostname.ip == hostname) {
                ri.isResolving = true;
                ri.isResolved = false;
                ri.isResolveFailed = false;
            }
        }
    }

    std::weak_ptr<bool> guard = lifetimeGuard_;
    auto callback = [this, guard](std::uint64_t requestId, const std::string &resolvedHostname, std::shared_ptr<WSNetDnsRequestResult> result) {
        Q_UNUSED(requestId);
        if (guard.expired()) {
            return;
        }
        QMetaObject::invokeMethod(this, [this, guard, resolvedHostname, result] { // NOLINT: false positive for memory leak
            if (guard.expired()) {
                return;
            }
            onDnsRequestFinished(QString::fromStdString(resolvedHostname), result);
        }, Qt::QueuedConnection);
    };

    // Custom configs may legitimately point at v6-only or dual-stack hostnames. Ask for
    // both families so we can surface a clear warning when only IPv6 is returned; the
    // VPN data path is still IPv4-only — see onDnsRequestFinished().
    auto handle = WSNet::instance()->dnsResolver()->lookup(hostname.toStdString(), 0, IpFamily::kBoth, callback);
    inFlightDnsRequests_.insert(hostname, handle);
}

void CustomConfigLocationsModel::setCustomConfigs(const QVector<QSharedPointer<const customconfigs::ICustomConfig> > &customConfigs)
{
    // todo synchronize ping time for two instances of PingIpsController
    // todo: check if configs actually changed
    // todo: dns-resolver cache

    cancelAllDnsRequests();

    QSet<QString> hostnamesForResolve;
    // fill pingInfos_ array
    pingInfos_.clear();
    for (const auto &config : customConfigs)
    {
        CustomConfigWithPingInfo cc;
        cc.customConfig = config;

        // fill remotes
        const QStringList hostnames = config->hostnames();
        for (const auto &hostname : hostnames)
        {
            // IPv6 endpoint connections are not implemented yet — skip literal v6 endpoints so
            // we don't ping/whitelist addresses we'll never connect to. Hostnames that *resolve*
            // to v6-only are handled in onDnsRequestFinished.
            if (NetworkingValidation::isIpv6(hostname))
            {
                qCWarning(LOG_BASIC) << "Custom config endpoint" << hostname
                                     << "is an IPv6 literal, skipping. IPv6 endpoint connections are not implemented yet.";
                continue;
            }

            RemoteItem ri;
            ri.ipOrHostname.ip = hostname;
            ri.isHostname = !NetworkingValidation::isIp(hostname);

            if (!ri.isHostname)
            {
                ri.ipOrHostname.pingTime = pingManager_.getPing(hostname);
            }
            else
            {
                hostnamesForResolve.insert(hostname);
            }

            cc.remotes << ri;
        }

        pingInfos_ << cc;
    }

    generateLocationsUpdated();

    if (hostnamesForResolve.isEmpty())
    {
        startPingAndWhitelistIps();
    }
    else
    {
        for (const QString &hostname : std::as_const(hostnamesForResolve))
        {
            startDnsLookup(hostname, false);
        }
    }
}

void CustomConfigLocationsModel::clear()
{
    cancelAllDnsRequests();
    pingInfos_.clear();
    pingManager_.clearIps();
    QSharedPointer<types::Location> empty(new types::Location());
    emit locationsUpdated(empty);
}

void CustomConfigLocationsModel::rePingAll()
{
    QSet<QString> hostnamesToResolve;
    for (CustomConfigWithPingInfo &config : pingInfos_) {
        for (RemoteItem &ri : config.remotes) {
            if (ri.isHostname && (!ri.isResolved || ri.isResolveFailed || ri.ips.isEmpty()) && !ri.isResolving) {
                hostnamesToResolve.insert(ri.ipOrHostname.ip);
            }
        }
    }
    for (const QString &hostname : std::as_const(hostnamesToResolve)) {
        startDnsLookup(hostname, true);
    }
    pingManager_.rePingAll();
}

void CustomConfigLocationsModel::rePingLocation(const LocationID &locationId)
{
    if (!locationId.isCustomConfigsLocation()) {
        return;
    }
    for (CustomConfigWithPingInfo &config : pingInfos_) {
        if (LocationID::createCustomConfigLocationId(config.customConfig->filename()) == locationId) {
            QSet<QString> hostnamesToResolve;
            for (RemoteItem &ri : config.remotes) {
                if (!ri.isHostname) {
                    pingManager_.rePingIp(ri.ipOrHostname.ip);
                } else if (ri.isResolved && !ri.isResolveFailed && !ri.ips.isEmpty()) {
                    for (const IpItem &ipItem : ri.ips) {
                        pingManager_.rePingIp(ipItem.ip);
                    }
                } else if (!ri.isResolving) {
                    // Hostname is not yet resolved or previous resolution failed / had no IPs: re-trigger DNS lookup
                    hostnamesToResolve.insert(ri.ipOrHostname.ip);
                } else {
                    manualResolveHostnames_.insert(ri.ipOrHostname.ip);
                }
            }
            for (const QString &hostname : std::as_const(hostnamesToResolve)) {
                startDnsLookup(hostname, true);
            }
            break;
        }
    }
}

void CustomConfigLocationsModel::onOnlineStateChanged(bool isOnline)
{
    if (!isOnline) {
        return;
    }

    QSet<QString> hostnamesToRetry;
    for (const CustomConfigWithPingInfo &config : std::as_const(pingInfos_)) {
        for (const RemoteItem &ri : config.remotes) {
            if (ri.isHostname && (!ri.isResolved || ri.isResolveFailed) && !ri.isResolving) {
                hostnamesToRetry.insert(ri.ipOrHostname.ip);
            }
        }
    }
    for (const QString &hostname : std::as_const(hostnamesToRetry)) {
        startDnsLookup(hostname, false);
    }
}

QSharedPointer<BaseLocationInfo> CustomConfigLocationsModel::getMutableLocationInfoById(const LocationID &locationId)
{
    WS_ASSERT(locationId.isCustomConfigsLocation());

    for (const CustomConfigWithPingInfo &config : pingInfos_)
    {
        if (LocationID::createCustomConfigLocationId(config.customConfig->filename()) == locationId)
        {
             QSharedPointer<BaseLocationInfo> bli(new CustomConfigLocationInfo(locationId, config.customConfig));
             return bli;
        }
    }

    return NULL;
}

void CustomConfigLocationsModel::onPingInfoChanged(const QString &ip, int timems)
{
    for (auto it = pingInfos_.begin(); it != pingInfos_.end(); ++it)
    {
        if (it->setPingTime(ip, timems))
        {
            emit locationPingTimeChanged(LocationID::createCustomConfigLocationId(it->customConfig->filename()), it->getPing());
        }
    }
}

void CustomConfigLocationsModel::onDnsRequestFinished(const QString &hostname, std::shared_ptr<wsnet::WSNetDnsRequestResult> result)
{
    inFlightDnsRequests_.remove(hostname);
    const bool wasManual = manualResolveHostnames_.remove(hostname);

    // We request kBoth (see setCustomConfigs) so v6-only hostnames don't silently look like a
    // DNS failure. The VPN data path is still IPv4-only today, so keep only v4 results here and
    // log a clear warning when only IPv6 came back — that's the actionable signal for users
    // pointing custom configs at v6-only endpoints.
    QStringList ipv4Strings;
    QStringList ipv6Strings;
    const bool dnsSucceeded = (result && result->error()->isSuccess());
    if (dnsSucceeded) {
        for (const auto &ip : result->ips()) {
            const QString qip = QString::fromStdString(ip);
            if (NetworkingValidation::isIpv4(qip)) {
                ipv4Strings << qip;
            } else if (NetworkingValidation::isIpv6(qip)) {
                ipv6Strings << qip;
            }
        }
    }

    if (ipv4Strings.isEmpty() && !ipv6Strings.isEmpty()) {
        qCWarning(LOG_BASIC) << "Custom config hostname:" << hostname
                             << "resolved only to IPv6 addresses, skipping. IPv6 endpoint connections are not implemented yet. Addresses:"
                             << ipv6Strings.join("; ");
    } else if (!ipv6Strings.isEmpty()) {
        qCInfo(LOG_BASIC) << "Custom config hostname:" << hostname
                          << "also has IPv6 addresses, ignored (IPv6 endpoints are not supported yet):"
                          << ipv6Strings.join("; ");
    }

    const bool resolveFailed = !dnsSucceeded || ipv4Strings.isEmpty();
    bool anyResolved = false;
    for (auto it = pingInfos_.begin(); it != pingInfos_.end(); ++it)
    {
        bool matchedConfig = false;
        for (auto remoteIt = it->remotes.begin(); remoteIt != it->remotes.end(); ++remoteIt)
        {
            if (remoteIt->isHostname && remoteIt->ipOrHostname.ip == hostname)
            {
                remoteIt->isResolving = false;
                remoteIt->isResolved = true;
                remoteIt->isResolveFailed = resolveFailed;
                remoteIt->ips.clear();

                for (const QString &ip : ipv4Strings)
                {
                    IpItem ipItem;
                    ipItem.ip = ip;
                    ipItem.pingTime = pingManager_.getPing(ipItem.ip);
                    remoteIt->ips << ipItem;
                    anyResolved = true;
                }
                matchedConfig = true;
            }
        }
        if (matchedConfig) {
            emit locationPingTimeChanged(LocationID::createCustomConfigLocationId(it->customConfig->filename()), it->getPing());
        }
    }
    if (isAllResolved() || anyResolved)
    {
        startPingAndWhitelistIps();
    }
    if (wasManual && !ipv4Strings.isEmpty())
    {
        for (const QString &ip : std::as_const(ipv4Strings)) {
            pingManager_.rePingIp(ip);
        }
    }
}

bool CustomConfigLocationsModel::isAllResolved() const
{
    for (auto it = pingInfos_.begin(); it != pingInfos_.end(); ++it)
    {
        for (auto remoteIt = it->remotes.begin(); remoteIt != it->remotes.end(); ++remoteIt)
        {
            if (remoteIt->isHostname && !remoteIt->isResolved)
            {
                return false;
            }
        }
    }
    return true;
}

void CustomConfigLocationsModel::startPingAndWhitelistIps()
{
    QVector<PingIpInfo> allIps;
    QStringList strListIps;

    for (auto it = pingInfos_.begin(); it != pingInfos_.end(); ++it)
    {
        for (auto remoteIt = it->remotes.begin(); remoteIt != it->remotes.end(); ++remoteIt)
        {
            if (remoteIt->isHostname)
            {
                for (auto ipIt = remoteIt->ips.begin(); ipIt != remoteIt->ips.end(); ++ipIt)
                {
                    strListIps << ipIt->ip;
                    allIps << PingIpInfo { ipIt->ip, QString(), it->customConfig->name(), it->customConfig->nick(), wsnet::PingType::kIcmp };
                }
            }
            else
            {
                strListIps << remoteIt->ipOrHostname.ip;
                allIps << PingIpInfo { remoteIt->ipOrHostname.ip, QString(), it->customConfig->name(), it->customConfig->nick(), wsnet::PingType::kIcmp };
            }
        }
    }
    emit whitelistIpsChanged(strListIps);
    pingManager_.updateIps(allIps);
}

void CustomConfigLocationsModel::generateLocationsUpdated()
{
    QSharedPointer<types::Location> item(new types::Location());

    item->id = LocationID::createTopCustomConfigsLocationId();
    item->name = QObject::tr("Custom configs");
    item->countryCode = "noflag";
    item->isPremiumOnly = false;

    if (!pingInfos_.isEmpty())
    {
        for (const CustomConfigWithPingInfo &config : pingInfos_)
        {
            types::City city;
            city.id = LocationID::createCustomConfigLocationId(config.customConfig->filename());
            city.city = config.customConfig->name();
            city.nick = config.customConfig->nick();
            city.pingTimeMs = config.getPing();
            city.isPremiumOnly = false;
            city.isDisabled = false;

            city.customConfigType = config.customConfig->type();
            if (config.customConfig->type() == CUSTOM_CONFIG_OPENVPN) {
                const auto *ovpn = static_cast<const customconfigs::OvpnCustomConfig *>(config.customConfig.get());
                city.customConfigProtocol = (ovpn->globalProtocol() == "tcp") ? types::Protocol::OPENVPN_TCP : types::Protocol::OPENVPN_UDP;
                city.customConfigPort = ovpn->globalPort();
                if (city.customConfigPort == 0 && !ovpn->remotes().isEmpty()) {
                    city.customConfigPort = ovpn->remotes().first().port;
                }
            } else {
                const auto *wg = static_cast<const customconfigs::WireguardCustomConfig *>(config.customConfig.get());
                city.customConfigProtocol = types::Protocol::WIREGUARD;
                city.customConfigPort = wg->getEndpointPort();
            }
            city.customConfigIsCorrect = config.customConfig->isCorrect();
            city.customConfigErrorMessage = config.customConfig->getErrorForIncorrect();
            item->cities << city;
        }
    }

    emit locationsUpdated(item);
}

PingTime CustomConfigLocationsModel::CustomConfigWithPingInfo::getPing() const
{
    int minValidPing = std::numeric_limits<int>::max();
    bool hasValidPing = false;
    bool hasNoPingInfo = false;
    bool hasFailedPing = false;

    for (const RemoteItem &ri : remotes)
    {
        if (!ri.isHostname)
        {
            const int p = ri.ipOrHostname.pingTime.toInt();
            if (p >= 0) {
                hasValidPing = true;
                minValidPing = std::min(minValidPing, p);
            } else if (p == PingTime::NO_PING_INFO) {
                hasNoPingInfo = true;
            } else {
                hasFailedPing = true;
            }
        }
        else
        {
            if (!ri.isResolved) {
                hasNoPingInfo = true;
            } else if (ri.ips.isEmpty()) {
                hasFailedPing = true;
            } else {
                for (const IpItem &ipItem : ri.ips)
                {
                    const int p = ipItem.pingTime.toInt();
                    if (p >= 0) {
                        hasValidPing = true;
                        minValidPing = std::min(minValidPing, p);
                    } else if (p == PingTime::NO_PING_INFO) {
                        hasNoPingInfo = true;
                    } else {
                        hasFailedPing = true;
                    }
                }
            }
        }
    }

    if (hasValidPing) {
        return PingTime(minValidPing);
    }
    if (hasNoPingInfo) {
        return PingTime::NO_PING_INFO;
    }
    if (hasFailedPing) {
        return PingTime::PING_FAILED;
    }
    return PingTime::NO_PING_INFO;
}

bool CustomConfigLocationsModel::CustomConfigWithPingInfo::setPingTime(const QString &ip, PingTime pingTime)
{
    bool updated = false;
    for (auto it = remotes.begin(); it != remotes.end(); ++it)
    {
        if (!it->isHostname)
        {
            if (it->ipOrHostname.ip == ip)
            {
                it->ipOrHostname.pingTime = pingTime;
                updated = true;
            }
        }
        else
        {
            for (auto ipIt = it->ips.begin(); ipIt != it->ips.end(); ++ipIt)
            {
                if (ipIt->ip == ip)
                {
                    ipIt->pingTime = pingTime;
                    updated = true;
                }
            }
        }
    }
    return updated;
}

} //namespace locationsmodel
