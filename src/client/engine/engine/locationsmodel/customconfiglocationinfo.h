#pragma once

#include <memory>
#include <vector>

#include <QHostInfo>
#include <QSharedPointer>
#include <wsnet/WSNet.h>
#include "baselocationinfo.h"
#include "engine/customconfigs/icustomconfig.h"
#include "engine/wireguardconfig/wireguardconfig.h"

namespace wsnet {
class WSNetCancelableCallback;
}

#ifdef WINDSCRIBE_BUILD_TESTS
class TestCustomConfigLocationInfo;
#endif

namespace locationsmodel {

// describe consig location
class CustomConfigLocationInfo : public BaseLocationInfo
{
    Q_OBJECT
public:
    explicit CustomConfigLocationInfo(const LocationID &locationId,
                                      QSharedPointer<const customconfigs::ICustomConfig> config);
    ~CustomConfigLocationInfo() override;

    bool isExistSelectedNode() const override;
    QString getLogString() const override;
    QString getVerifyX509name() const override { return ""; }

    void resolveHostnames();

    // ovpn-specific
    QString getSelectedIp() const;
    uint getSelectedPort() const;
    QString getSelectedProtocol() const;
    // The finished .ovpn text for the selected endpoint: config body plus the selected remote
    // line with the resolved IP substituted.
    QString getOvpnConfigForSelectedEndpoint() const;
    QString getFilename() const;
    CUSTOM_CONFIG_TYPE configType() const { return config_->type(); }
    QSharedPointer<WireGuardConfig> getWireguardCustomConfig(const QString &endpointIp) const;
    bool isAllowFirewallAfterConnection() const;
    void selectNextNode();


signals:
    void hostnamesResolved();

private slots:
    void onDnsRequestFinished(const std::string &hostname, std::shared_ptr<wsnet::WSNetDnsRequestResult> result);

private:
#ifdef WINDSCRIBE_BUILD_TESTS
    // Tests seed remotes_ directly for the resolved-hostname case; real resolution goes through
    // wsnet DNS.
    friend class ::TestCustomConfigLocationInfo;
#endif

    struct RemoteDescr
    {
        QString ipOrHostname_;
        bool isHostname;
        bool isResolved;
        QStringList ipsForHostname_;

        QString remoteCmdLine;
        uint port;              // 0 if not set
        QString protocol;       // empty if not set
    };

    void resolveHostnamesForWireGuardConfig();
    void resolveHostnamesForOVPNConfig();
    void cancelAllDnsRequests();
    void startDnsLookup(const QString &hostname);
    QString getSelectedRemoteCommand() const;
    QString getOvpnData() const;

    QSharedPointer<const customconfigs::ICustomConfig> config_;
    QVector<RemoteDescr> remotes_;
    QString globalProtocol_;
    uint globalPort_;

    bool bAllResolved_;
    int selected_;          // index in remotes_ array
    int selectedHostname_;  // index in remotes_[selected].ipsForHostname, or 0 if
                            // remotes_[selected].isHostname == false

    std::shared_ptr<bool> lifetimeGuard_;
    std::vector<std::shared_ptr<wsnet::WSNetCancelableCallback>> dnsRequests_;

    bool isAllResolved() const;

};

} //namespace locationsmodel
