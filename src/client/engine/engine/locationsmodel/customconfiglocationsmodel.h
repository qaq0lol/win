#pragma once

#include <memory>

#include <QHash>
#include <QHostInfo>
#include <QObject>
#include <QSet>
#include <wsnet/WSNet.h>
#include "baselocationinfo.h"
#include "engine/customconfigs/icustomconfig.h"
#include "engine/ping/pingmanager.h"
#include "types/location.h"
#include "types/locationid.h"
#include "wsnet/WSNetDnsRequestResult.h"

namespace wsnet {
class WSNetCancelableCallback;
}

class INetworkDetectionManager;

namespace locationsmodel {

// Managing locations (generic API-locations and static IPs locations). Converts the apiinfo::Location vector to LocationItem vector.
// Detecting and adding best location. Makes and updates the ping for each location.
class CustomConfigLocationsModel : public QObject
{
    Q_OBJECT
public:
    explicit CustomConfigLocationsModel(QObject *parent, IConnectStateController *stateController, INetworkDetectionManager *networkDetectionManager);
    ~CustomConfigLocationsModel() override;

    void setCustomConfigs(const QVector<QSharedPointer<const customconfigs::ICustomConfig>> &customConfigs);
    void clear();

    void rePingAll();
    void rePingLocation(const LocationID &locationId);

    QSharedPointer<BaseLocationInfo> getMutableLocationInfoById(const LocationID &locationId);

signals:
    void locationsUpdated( QSharedPointer<types::Location> location);
    void locationPingTimeChanged(const LocationID &id, PingTime timeMs);
    void whitelistIpsChanged(const QStringList &ips);

private slots:
    void onPingInfoChanged(const QString &ip, int timems);
    void onOnlineStateChanged(bool isOnline);

private:
    PingManager pingManager_;
    std::shared_ptr<bool> lifetimeGuard_;
    QHash<QString, std::shared_ptr<wsnet::WSNetCancelableCallback>> inFlightDnsRequests_;
    QSet<QString> manualResolveHostnames_;

    struct IpItem
    {
        QString ip;
        PingTime pingTime;
    };

    struct RemoteItem
    {
        IpItem ipOrHostname;       // hostname or ip depending isHostname value
        bool isHostname;

        // make sense only for hostname
        bool isResolved;
        bool isResolving;
        bool isResolveFailed;
        QVector<IpItem> ips;

        RemoteItem() : isHostname(false), isResolved(false), isResolving(false), isResolveFailed(false) {}
    };

    struct CustomConfigWithPingInfo
    {
        QSharedPointer<const customconfigs::ICustomConfig> customConfig;

        QVector<RemoteItem> remotes;

        PingTime getPing() const;
        bool setPingTime(const QString &ip, PingTime pingTime);
    };

    QVector<CustomConfigWithPingInfo> pingInfos_;

    void cancelAllDnsRequests();
    void startDnsLookup(const QString &hostname, bool isManual);
    bool isAllResolved() const;
    void startPingAndWhitelistIps();
    void generateLocationsUpdated();
    void onDnsRequestFinished(const QString &hostname, std::shared_ptr<wsnet::WSNetDnsRequestResult> result);
};

} //namespace locationsmodel
