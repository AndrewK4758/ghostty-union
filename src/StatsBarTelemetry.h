#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace GhosttyUnionTelemetry {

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

[[nodiscard]] QString formatNetBytesPerSec(double bytesPerSec);

[[nodiscard]] bool isIntegratedGpuName(const QString &name);
[[nodiscard]] QString formatGpuShortTag(const QString &name, int fallbackIndex = 0);
[[nodiscard]] QStringList readConnectedNvidiaModelsFromProc(
    const QString &procRoot = QStringLiteral("/proc/driver/nvidia/gpus"));
[[nodiscard]] QList<GpuDescriptor> selectActiveGpus(
    const QList<GpuDescriptor> &candidates,
    const QStringList &connectedNvidiaModels,
    bool enforceNvidiaProcFilter);

[[nodiscard]] bool parseLinuxProcStat(const QByteArray &content, quint64 &idleTicks, quint64 &totalTicks);
[[nodiscard]] bool parseLinuxMeminfo(const QByteArray &content, quint64 &usedBytes, quint64 &totalBytes);
[[nodiscard]] bool parseLinuxProcNetDev(const QByteArray &content, quint64 &rxBytes, quint64 &txBytes);
[[nodiscard]] bool readLinuxCpuTempCelsius(
    double &tempCelsius,
    const QString &thermalRoot = QStringLiteral("/sys/class/thermal"));

[[nodiscard]] bool isVirtualOrTunnelInterface(const QString &ifName);
[[nodiscard]] QString readLinuxNetDevType(
    const QString &ifName,
    const QString &sysNetRoot = QStringLiteral("/sys/class/net"));
[[nodiscard]] bool isLinuxTunInterface(
    const QString &ifName,
    const QString &sysNetRoot = QStringLiteral("/sys/class/net"));

[[nodiscard]] QList<ActiveVpnInfo> selectActiveVpns(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface = QString());
[[nodiscard]] ActiveVpnInfo selectActiveVpn(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface = QString());
[[nodiscard]] QList<ActiveVpnInfo> queryActiveVpns(
    const QString &preferredInterface = QString());
[[nodiscard]] ActiveVpnInfo queryActiveVpn(
    const QString &preferredInterface = QString());
[[nodiscard]] QString queryIpv4ForInterface(const QString &ifName);
[[nodiscard]] QString queryPrimaryPrivateIpv4();
[[nodiscard]] QString parsePublicIpv4Response(const QByteArray &body);

} // namespace GhosttyUnionTelemetry
