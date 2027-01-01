#pragma once

#include "AppConfig.h"
#include "VpnTypes.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

#if GHOSTTY_UNION_USE_KSYSGUARD
#include <systemstats/SensorInfo.h>
#endif

class ClockPillWidget;
class EvenDeltaRowLayout;
class QNetworkAccessManager;
class QNetworkReply;
class QPaintEvent;
class QTimer;
class StatsCardWidget;
class VpnManager;
class VpnPopupWidget;

#if GHOSTTY_UNION_USE_KSYSGUARD
class QDBusServiceWatcher;
namespace KSysGuard::SystemStats {
class DBusInterface;
}
#endif

/**
 * Visual single-row telemetry bar (`74px`) mounted directly above the terminal tabs.
 *
 * Renders full-width Union/Solar-Forge obsidian-glass cockpit telemetry cards across
 * CPU, RAM, 1 to N dynamically enumerated GPU cards, NET, VPN, and ClockPill with
 * equal growth and shrinkage. Displays full-width recessed oscilloscope sparklines
 * with neon bloom curves, animated progress gauges, thermal/load thresholds,
 * private/public IPs, a live VPN beacon, and a stacked 1-second chronometer fed by
 * KDE `org.kde.ksystemstats1` and network interfaces.
 */
class StatsBarWidget final : public QWidget {
    Q_OBJECT

public:
    struct GpuDescriptor {
        QString prefix;
        QString name;
        QString tag;
        bool hasPower = true;
    };

    struct VpnInterfaceCandidate {
        QString name;        // OS interface name (e.g. "wg-andrew", "home-lan", "btg", "utun3")
        QString displayName; // Friendly display name (e.g. Windows adapter Alias or OS name)
        QString description; // Platform driver/devtype hint (Linux uevent DEVTYPE / "tun", Windows Description)
        QString ipv4;        // IPv4 address string
        bool isUp = false;
        bool isRunning = false;
        bool isPointToPoint = false;
        bool isLoopback = false;
    };

    struct ActiveVpnInfo {
        QString interfaceName;
        QString ipv4;
        [[nodiscard]] bool isActive() const { return !ipv4.isEmpty(); }
    };

    struct TelemetrySnapshot {
        QString cpuText;
        QString ramText;
        QString privateIp;
        QString publicIp;
        QString vpnSummary;
    };

    explicit StatsBarWidget(QWidget *parent = nullptr, bool startSensorsImmediately = true);
#if GHOSTTY_UNION_USE_KSYSGUARD
    StatsBarWidget(QWidget *parent, const QString &dbusServiceName, bool startSensorsImmediately = true);
    void setDbusDisconnectGraceMsForTesting(int ms);
#endif
    ~StatsBarWidget() override;

    /// Subscribe or unsubscribe from ksystemstats D-Bus updates (e.g. when hidden/minimized).
    void setSensorsEnabled(bool enabled);

    /// Apply live [telemetry] configuration (visibility, public IP toggle/interval, VPN interface).
    void applyTelemetryConfig(const GhosttyUnionConfig::TelemetryConfig &cfg);
    [[nodiscard]] bool isTelemetryVisibleConfig() const { return m_telemetryVisible; }
    [[nodiscard]] bool isPublicIpEnabled() const { return m_publicIpEnabled; }
    [[nodiscard]] int publicIpPollIntervalMs() const;
    [[nodiscard]] int publicIpRequestCountForTesting() const { return m_publicIpRequestCount; }

    /// Current primary display strings of the active telemetry cards (CPU, RAM, 1 to N GPUs, NET, VPN).
    [[nodiscard]] QStringList summaryTexts() const;

    /// Number of currently active GPU cards (1 to N).
    [[nodiscard]] int gpuCardCount() const { return static_cast<int>(m_gpuEntries.size()); }

    /// Short display tags of the currently active GPU cards in bar order.
    [[nodiscard]] QStringList gpuTags() const;

    /// Override active GPU descriptors deterministically for testing.
    void setGpusForTesting(const QList<GpuDescriptor> &gpus);

    /// Current number of recorded 1Hz sparkline history samples.
    [[nodiscard]] int historySampleCount() const;

    [[nodiscard]] QString privateIp() const { return m_lastPrivateIp; }
    [[nodiscard]] QString publicIp() const { return m_lastPublicIp; }
    [[nodiscard]] QString vpnIp() const { return m_lastVpnIp; }
    [[nodiscard]] QString vpnInterface() const { return m_lastVpnInterface; }
    [[nodiscard]] TelemetrySnapshot telemetrySnapshot() const;
    [[nodiscard]] VpnManager *vpnManager() const;
    [[nodiscard]] VpnPopupWidget *vpnPopup() const { return m_vpnPopup; }
    void setVpnManager(VpnManager *manager);
    void setVpnManagerForTesting(VpnManager *manager);
    void setVpnTunnelsForTesting(const QList<VpnCardTunnelRow> &tunnels);
    void setPublicIpForTesting(const QString &ip);

    static bool isIntegratedGpuName(const QString &name);
    static QString formatGpuShortTag(const QString &name, int fallbackIndex = 0);
    static QStringList readConnectedNvidiaModelsFromProc(
        const QString &procRoot = QStringLiteral("/proc/driver/nvidia/gpus"));
    static QList<GpuDescriptor> selectActiveGpus(
        const QList<GpuDescriptor> &candidates,
        const QStringList &connectedNvidiaModels,
        bool enforceNvidiaProcFilter);

    static QString parsePublicIpv4Response(const QByteArray &body);
    static QString queryPrimaryPrivateIpv4();
    static bool isVirtualOrTunnelInterface(const QString &ifName);
    static QString readLinuxNetDevType(const QString &ifName,
                                       const QString &sysNetRoot = QStringLiteral("/sys/class/net"));
    static bool isLinuxTunInterface(const QString &ifName,
                                    const QString &sysNetRoot = QStringLiteral("/sys/class/net"));
    static QList<ActiveVpnInfo> selectActiveVpns(const QList<VpnInterfaceCandidate> &candidates,
                                                 const QString &preferredInterface = QString());
    static ActiveVpnInfo selectActiveVpn(const QList<VpnInterfaceCandidate> &candidates,
                                         const QString &preferredInterface = QString());
    static QList<ActiveVpnInfo> queryActiveVpns(const QString &preferredInterface = QString());
    static ActiveVpnInfo queryActiveVpn(const QString &preferredInterface = QString());

    static bool parseLinuxProcStat(const QByteArray &content, quint64 &idleTicks, quint64 &totalTicks);
    static bool parseLinuxMeminfo(const QByteArray &content, quint64 &usedBytes, quint64 &totalBytes);
    static bool parseLinuxProcNetDev(const QByteArray &content, quint64 &rxBytes, quint64 &txBytes);
    static bool readLinuxCpuTempCelsius(double &tempCelsius,
                                        const QString &thermalRoot = QStringLiteral("/sys/class/thermal"));

protected:
    void paintEvent(QPaintEvent *event) override;

private Q_SLOTS:
#if GHOSTTY_UNION_USE_KSYSGUARD
    void onNewSensorData(const KSysGuard::SensorDataList &updates);
    void onDbusServiceOwnerChanged(const QString &serviceName,
                                   const QString &oldOwner,
                                   const QString &newOwner);
    void onDbusDisconnectGraceTimeout();
#endif
    void refreshDisplay();
    void refreshVpnAndClock();
    void refreshPublicIp();

private:
    struct GpuCardEntry {
        QString prefix;
        QString name;
        QString tag;
        QString usageId;
        QString tempId;
        QString powerId;
        QString nameId;
        bool hasPower = true;
        StatsCardWidget *card = nullptr;
    };

    void buildUi();
#if GHOSTTY_UNION_USE_KSYSGUARD
    void reconnectDbusInterface();
    void requestDbusServiceActivationIfNeeded();
#endif
    void discoverGpusFromDbus();
    void applyGpuDescriptors(const QList<GpuDescriptor> &gpus);
    void syncSensorSubscriptions();
#if !GHOSTTY_UNION_USE_KSYSGUARD
    void pollNativeSensors();
#endif
    void pushHistorySample();
    void requestPublicIpEndpoint(int endpointIndex);
    void schedulePublicIpRefresh();
    void updateNetToolTip() const;
    void connectVpnManagerSignals();
    void syncVpnCardFromState(const QList<ActiveVpnInfo> &osVpns);
    [[nodiscard]] QString formatPercentValue(const QString &sensorId) const;
    [[nodiscard]] QString formatTempValue(const QString &sensorId) const;
    [[nodiscard]] QString formatRateCompact(const QString &sensorId) const;
    static QString queryIpv4ForInterface(const QString &ifName);

#if GHOSTTY_UNION_USE_KSYSGUARD
    QString m_dbusServiceName;
    KSysGuard::SystemStats::DBusInterface *m_dbus = nullptr;
    QDBusServiceWatcher *m_dbusWatcher = nullptr;
    QTimer *m_dbusDisconnectTimer = nullptr;
    quint64 m_dbusGeneration = 0;
    bool m_dbusServiceAvailable = false;
    bool m_dbusSeenAvailable = false;
    bool m_dbusActivationAttempted = false;
#else
    quint64 m_prevCpuIdle = 0;
    quint64 m_prevCpuTotal = 0;
    bool m_hasPrevCpu = false;
    quint64 m_prevNetRxBytes = 0;
    quint64 m_prevNetTxBytes = 0;
    qint64 m_prevNetSampleMs = 0;
    bool m_hasPrevNet = false;
#endif
    QStringList m_baseSensorIds;
    QStringList m_subscribedSensorIds;
    QHash<QString, QVariant> m_values;
    bool m_sensorsEnabled = false;
    bool m_testingGpusOverride = false;
    bool m_discoveryInFlight = false;
    bool m_discoveryPending = false;
    QStringList m_lastProcNvidiaModels;
    QList<GpuCardEntry> m_gpuEntries;

    EvenDeltaRowLayout *m_rowLayout = nullptr;
    QFont m_valueFont;
    QFont m_tagFont;
    StatsCardWidget *m_cpuCard = nullptr;
    StatsCardWidget *m_ramCard = nullptr;
    StatsCardWidget *m_netCard = nullptr;
    StatsCardWidget *m_vpnCard = nullptr;
    ClockPillWidget *m_clockPill = nullptr;
    QTimer *m_clockTimer = nullptr;
    QPointer<VpnManager> m_vpnManager;
    VpnPopupWidget *m_vpnPopup = nullptr;
    QHash<QString, VpnTrafficSample> m_externalVpnSamples;
    QHash<QString, double> m_externalVpnRxBps;
    QHash<QString, double> m_externalVpnTxBps;
    qint64 m_lastVpnSampleMs = 0;
    bool m_testingVpnOverride = false;

    QNetworkAccessManager *m_netAccess = nullptr;
    QPointer<QNetworkReply> m_publicIpReply;
    QTimer *m_publicIpTimer = nullptr;
    QTimer *m_publicIpDebounceTimer = nullptr;

    QString m_lastPrivateIp;
    QString m_lastPublicIp;
    QString m_lastVpnIp;
    QString m_lastVpnInterface;
    QString m_prevPublicIpTriggerPrivate;
    QString m_prevPublicIpTriggerVpn;
    QString m_prevPublicIpTriggerVpnInterface;
    bool m_telemetryVisible = true;
    bool m_publicIpEnabled = true;
    QString m_configuredVpnInterface;
    int m_publicIpRequestCount = 0;
};
