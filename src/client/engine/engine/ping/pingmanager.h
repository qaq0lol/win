#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

#include <QObject>
#include <QTimer>
#include <QDateTime>
#include <QHash>

#include <wsnet/WSNet.h>

#include "engine/connectstatecontroller/iconnectstatecontroller.h"
#include "engine/networkdetectionmanager/inetworkdetectionmanager.h"
#include "pingstorage.h"
#include "types/locationid.h"

struct PingIpInfo
{
    QString ip;
    QString hostname;  // used for PING_CURL type
    QString city;      // only for log
    QString nick;      // only for log
    wsnet::PingType pingType;
};

// logic of ping all nodes (taken into account connected/disconnected state, latest ping time, repeat failed pings)
// starts ping on updateIps(...) and repeat ping every 24 hours
class PingManager : public QObject
{
    Q_OBJECT
public:
    explicit PingManager(QObject *parent, IConnectStateController *stateController, INetworkDetectionManager *networkDetectionManager,
                         const QString &storageSettingName);
    ~PingManager() override;

    void updateIps(const QVector<PingIpInfo> &ips);
    void clearIps();

    void rePingAll();
    void rePingIp(const QString &ip);

    void setPaused(bool isPaused);
    bool isPaused() const { return isPaused_; }
    static void setBlockedByFirewall(bool isBlocked);
    static bool isBlockedByFirewall();

    bool isAllNodesHaveCurIteration() const;
    PingTime getPing(const QString &ip) const;
    void setPing(const QString &ip, PingTime pingTime);

signals:
    void pingInfoChanged(const QString &ip, int timems);

private slots:
    void onPingTimer();
    void onConnectStateChanged(CONNECT_STATE state, DISCONNECT_REASON reason, ConnectError err, const QString &errorDetail, const LocationID &location);

private:
    static constexpr int PING_TIMER_INTERVAL = 1000;
    static constexpr int MAX_FAILED_PING_IN_ROW = 3;
    static constexpr int MIN_DELAY_FOR_FAILED_IN_ROW_PINGS = 1;
    static constexpr int NEXT_PERIOD_SECS = 2*60*60*24;   //  How many secs to wait until the next ping (48 hours)
    static constexpr int MAX_CONCURRENT_PINGS = 16;

    static std::atomic<bool> s_isBlockedByFirewall_;

    IConnectStateController* const connectStateController_;
    INetworkDetectionManager* const networkDetectionManager_;

    QString storageSettingName_;
    PingStorage pingStorage_;

    struct PingIpState
    {
        PingIpInfo ipInfo;
        qint64 iterationTime = 0;
        bool latestPingFailed = false;
        bool nowPinging = false;
        int failedPingsInRow = 0;
        qint64 nextTimeForFailedPing = 0;
        int curDelayForFailedPing = MIN_DELAY_FOR_FAILED_IN_ROW_PINGS;
        bool existThisIp = false;
        bool isManualPing = false;

        PingIpState()
        {
            resetState();
        }

        PingIpState(const PingIpInfo &ipInfo, qint64 iterTime, bool isLatestPingFailed) : ipInfo(ipInfo)
        {
            resetState();
            existThisIp = true;
            iterationTime = iterTime;
            latestPingFailed = isLatestPingFailed;
        }

        void resetState(bool preserveNowPinging = false)
        {
            iterationTime = 0;
            latestPingFailed = false;
            if (!preserveNowPinging) {
                nowPinging = false;
            }
            failedPingsInRow = 0;
            nextTimeForFailedPing = 0;
            curDelayForFailedPing = MIN_DELAY_FOR_FAILED_IN_ROW_PINGS;
            existThisIp = false;
            isManualPing = false;
        }
    };

    QHash<QString, PingIpState> ips_;
    QTimer pingTimer_;
    bool isLogPings_;
    bool isUseIcmpPings_;
    bool isPaused_ = false;
    bool hasPendingIps_ = false;
    std::uint64_t iterationId_ = 0;
    std::shared_ptr<bool> lifetimeGuard_;

    // IPs to update when in disconnected state
    QVector<PingIpInfo> pendingIps_;

    bool isBlocked() const;
    void issuePing(PingIpState &pni);
    void onPingFinished(const std::string &ip, bool isSuccess, std::int32_t timeMs, bool isFromDisconnectedVpnState, std::uint64_t iterId);

    // Process location updates when disconnected
    void processLocationUpdate(const QVector<PingIpInfo> &ips);

    // Exponential Backoff algorithm, get next delay
    // We start re-ping failed nodes after 1 second. Then the delay increases according to the algorithm to a maximum of 1 minute.
    int exponentialBackoff_GetNextDelay(int curDelay, float factor = 2.0f, float jitter = 0.1f, float maxDelay = 60.0f);

    void addLog(const QString &tag, const QString &str);
};
