#include "StatsBarTelemetry.h"

#if defined(Q_OS_WIN)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#endif

#include <QDir>
#include <QFile>
#include <QHash>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <vector>

namespace GhosttyUnionTelemetry {

QString formatNetBytesPerSec(double bytesPerSec) {
    if (bytesPerSec < 0.0 || !std::isfinite(bytesPerSec)) {
        return QStringLiteral("0B/s");
    }
    if (bytesPerSec < 1024.0) {
        return QString::number(qRound(bytesPerSec)) + QStringLiteral("B/s");
    }
    const double kib = bytesPerSec / 1024.0;
    if (kib < 1024.0) {
        return QString::number(kib, 'f', kib < 10.0 ? 1 : 0) + QStringLiteral("K/s");
    }
    const double mib = kib / 1024.0;
    if (mib < 1024.0) {
        return QString::number(mib, 'f', 1) + QStringLiteral("M/s");
    }
    return QString::number(mib / 1024.0, 'f', 2) + QStringLiteral("G/s");
}

bool isIntegratedGpuName(const QString &name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    if (trimmed.contains(QLatin1String("NVIDIA"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("GeForce"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("Quadro"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("Tesla"), Qt::CaseInsensitive)) {
        return false;
    }
    if (trimmed.contains(QLatin1String("Radeon RX"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("Radeon PRO"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("Instinct"), Qt::CaseInsensitive) ||
        trimmed.contains(QLatin1String("Arc"), Qt::CaseInsensitive)) {
        return false;
    }
    static const char *kIntegratedHints[] = {
        "Integrated", "UHD Graphics", "Iris", "HD Graphics",
        "Granite Ridge", "Raphael", "Phoenix", "Hawk Point",
        "Strix", "Rembrandt", "Cezanne", "Renoir", "Krackan",
    };
    for (const char *hint : kIntegratedHints) {
        if (trimmed.contains(QLatin1String(hint), Qt::CaseInsensitive)) {
            return true;
        }
    }
    static const QRegularExpression reApu(
        QStringLiteral("\\bRadeon\\s+\\d{3}M\\b"),
        QRegularExpression::CaseInsensitiveOption);
    if (reApu.match(trimmed).hasMatch()) {
        return true;
    }
    static const QRegularExpression reGenericIntegratedGpu(
        QStringLiteral("^(?:AMD\\s+Radeon(?:\\(TM\\))?\\s+Graphics|Intel\\(R\\)\\s+Graphics)$"),
        QRegularExpression::CaseInsensitiveOption);
    return reGenericIntegratedGpu.match(trimmed).hasMatch();
}

QString formatGpuShortTag(const QString &name, int fallbackIndex) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return QStringLiteral("GPU%1").arg(fallbackIndex);
    }

    static const QRegularExpression reConsumer(
        QStringLiteral("(?:RTX|GTX|RX|Arc(?:\\(TM\\))?|Radeon)\\s+([A-Z]?\\d{3,4})"
                       "(M\\b|\\s+(?:Ti\\s*SUPER|Ti|SUPER|XTX|XT|GRE|M)\\b)?"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = reConsumer.match(trimmed);
    if (m.hasMatch()) {
        const QString num = m.captured(1).toUpper();
        const QString rawSuf = m.captured(2).simplified().toUpper();
        QString normSuf;
        if (rawSuf == QLatin1String("TI SUPER")) {
            normSuf = QStringLiteral("TiS");
        } else if (rawSuf == QLatin1String("TI")) {
            normSuf = QStringLiteral("Ti");
        } else if (rawSuf == QLatin1String("SUPER")) {
            normSuf = QStringLiteral("S");
        } else if (!rawSuf.isEmpty()) {
            normSuf = rawSuf;
        }
        return num + normSuf;
    }

    static const QRegularExpression rePro(
        QStringLiteral("(?:RTX|Quadro|Tesla|NVIDIA)\\s+([A-Z]\\d{2,4}[A-Z]?|\\d{4}\\s*Ada)"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch mPro = rePro.match(trimmed);
    if (mPro.hasMatch()) {
        return mPro.captured(1).simplified().remove(QLatin1Char(' '));
    }

    return QStringLiteral("GPU%1").arg(fallbackIndex);
}

QStringList readConnectedNvidiaModelsFromProc(const QString &procRoot) {
    QDir dir(procRoot);
    if (!dir.exists()) {
        return {};
    }
    const QStringList subdirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QStringList models;
    for (const QString &sub : subdirs) {
        QFile f(dir.filePath(sub + QStringLiteral("/information")));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        const QList<QByteArray> lines = f.readAll().split('\n');
        for (const QByteArray &rawLine : lines) {
            const QString line = QString::fromUtf8(rawLine);
            if (line.startsWith(QLatin1String("Model:"))) {
                const QString model = line.mid(6).trimmed();
                if (!model.isEmpty()) {
                    models.append(model);
                }
                break;
            }
        }
    }
    return models;
}

bool parseLinuxProcStat(const QByteArray &content, quint64 &idleTicks, quint64 &totalTicks) {
    const QList<QByteArray> lines = content.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromLatin1(rawLine).trimmed();
        if (!line.startsWith(QLatin1String("cpu ")) && !line.startsWith(QLatin1String("cpu\t"))) {
            continue;
        }
        const QStringList parts = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (parts.size() < 5) {
            return false;
        }
        // Linux /proc/stat columns: user nice system idle [iowait irq softirq steal]
        // (guest/guest_nice at indices 9..10 are already included in user/nice per proc_stat(5))
        const int maxFields = std::min<int>(static_cast<int>(parts.size()), 9);
        quint64 sum = 0;
        quint64 idle = 0;
        for (int i = 1; i < maxFields; ++i) {
            bool ok = false;
            const quint64 v = parts[i].toULongLong(&ok);
            if (!ok) {
                return false;
            }
            sum += v;
            if (i == 4 || i == 5) {
                idle += v;
            }
        }
        if (sum == 0) {
            return false;
        }
        idleTicks = idle;
        totalTicks = sum;
        return true;
    }
    return false;
}

bool parseLinuxMeminfo(const QByteArray &content, quint64 &usedBytes, quint64 &totalBytes) {
    bool hasTotal = false;
    bool hasAvail = false;
    bool hasFree = false;
    quint64 memTotalKiB = 0;
    quint64 memAvailKiB = 0;
    quint64 memFreeKiB = 0;
    quint64 buffersKiB = 0;
    quint64 cachedKiB = 0;

    const QList<QByteArray> lines = content.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromLatin1(rawLine).trimmed();
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString key = line.left(colon).trimmed();
        const QStringList parts = line.mid(colon + 1).split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (parts.isEmpty()) {
            continue;
        }
        bool ok = false;
        const quint64 val = parts[0].toULongLong(&ok);
        if (!ok) {
            continue;
        }
        if (key == QLatin1String("MemTotal")) {
            memTotalKiB = val;
            hasTotal = true;
        } else if (key == QLatin1String("MemAvailable")) {
            memAvailKiB = val;
            hasAvail = true;
        } else if (key == QLatin1String("MemFree")) {
            memFreeKiB = val;
            hasFree = true;
        } else if (key == QLatin1String("Buffers")) {
            buffersKiB = val;
        } else if (key == QLatin1String("Cached")) {
            cachedKiB = val;
        }
    }

    if (!hasTotal || memTotalKiB == 0 || (!hasAvail && !hasFree)) {
        return false;
    }
    const quint64 availKiB = hasAvail ? memAvailKiB : (memFreeKiB + buffersKiB + cachedKiB);
    const quint64 usedKiB = (memTotalKiB >= availKiB) ? (memTotalKiB - availKiB) : 0;
    totalBytes = memTotalKiB * 1024ULL;
    usedBytes = usedKiB * 1024ULL;
    return true;
}

bool parseLinuxProcNetDev(const QByteArray &content, quint64 &rxBytes, quint64 &txBytes) {
    quint64 rxSum = 0;
    quint64 txSum = 0;
    bool found = false;

    const QList<QByteArray> lines = content.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromLatin1(rawLine);
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0) {
            continue;
        }
        const QString ifName = line.left(colon).trimmed();
        if (ifName.isEmpty() || isVirtualOrTunnelInterface(ifName)) {
            continue;
        }
        const QStringList cols = line.mid(colon + 1).split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (cols.size() < 9) {
            continue;
        }
        bool rxOk = false;
        bool txOk = false;
        const quint64 rx = cols[0].toULongLong(&rxOk);
        const quint64 tx = cols[8].toULongLong(&txOk);
        if (!rxOk || !txOk) {
            continue;
        }
        rxSum += rx;
        txSum += tx;
        found = true;
    }

    if (!found) {
        return false;
    }
    rxBytes = rxSum;
    txBytes = txSum;
    return true;
}

bool readLinuxCpuTempCelsius(double &tempCelsius, const QString &thermalRoot) {
    QDir dir(thermalRoot);
    if (!dir.exists()) {
        return false;
    }
    const QStringList zones = dir.entryList({QStringLiteral("thermal_zone*")},
                                            QDir::Dirs | QDir::NoDotAndDotDot,
                                            QDir::Name);
    bool hasCpuTemp = false;
    double bestCpuTemp = 0.0;
    bool hasAnyTemp = false;
    double bestAnyTemp = 0.0;

    for (const QString &zone : zones) {
        QFile tempFile(dir.filePath(zone + QStringLiteral("/temp")));
        if (!tempFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        bool ok = false;
        const double milliC = QString::fromLatin1(tempFile.readAll()).trimmed().toDouble(&ok);
        if (!ok) {
            continue;
        }
        const double celsius = milliC / 1000.0;
        if (!std::isfinite(celsius) || celsius <= 0.0 || celsius >= 150.0) {
            continue;
        }

        QString zoneType;
        QFile typeFile(dir.filePath(zone + QStringLiteral("/type")));
        if (typeFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            zoneType = QString::fromLatin1(typeFile.readAll()).trimmed().toLower();
        }
        const bool isCpuZone = zoneType.contains(QLatin1String("x86_pkg_temp")) ||
                               zoneType.contains(QLatin1String("k10temp")) ||
                               zoneType.contains(QLatin1String("coretemp")) ||
                               zoneType.contains(QLatin1String("tctl")) ||
                               zoneType.contains(QLatin1String("cpu"));
        if (isCpuZone) {
            if (!hasCpuTemp || celsius > bestCpuTemp) {
                bestCpuTemp = celsius;
                hasCpuTemp = true;
            }
        }
        if (!hasAnyTemp || celsius > bestAnyTemp) {
            bestAnyTemp = celsius;
            hasAnyTemp = true;
        }
    }

    if (hasCpuTemp) {
        tempCelsius = bestCpuTemp;
        return true;
    }
    if (hasAnyTemp) {
        tempCelsius = bestAnyTemp;
        return true;
    }
    return false;
}

QList<GpuDescriptor> selectActiveGpus(
    const QList<GpuDescriptor> &candidates,
    const QStringList &connectedNvidiaModels,
    bool enforceNvidiaProcFilter) {
    QStringList remainingNvidia = connectedNvidiaModels;
    QList<GpuDescriptor> connected;
    connected.reserve(candidates.size());

    for (const GpuDescriptor &candidate : candidates) {
        const bool isNvidia = candidate.name.contains(QLatin1String("NVIDIA"), Qt::CaseInsensitive) ||
                              candidate.name.contains(QLatin1String("GeForce"), Qt::CaseInsensitive);
        if (enforceNvidiaProcFilter && isNvidia) {
            int matchIdx = -1;
            for (int i = 0; i < remainingNvidia.size(); ++i) {
                if (remainingNvidia[i].compare(candidate.name.trimmed(), Qt::CaseInsensitive) == 0) {
                    matchIdx = i;
                    break;
                }
            }
            if (matchIdx < 0) {
                continue;
            }
            remainingNvidia.removeAt(matchIdx);
        }
        connected.append(candidate);
    }

    QList<GpuDescriptor> discrete;
    QList<GpuDescriptor> integrated;
    for (const GpuDescriptor &candidate : connected) {
        if (isIntegratedGpuName(candidate.name)) {
            integrated.append(candidate);
        } else {
            discrete.append(candidate);
        }
    }

    QList<GpuDescriptor> chosen = !discrete.isEmpty() ? std::move(discrete) : std::move(integrated);

    QHash<QString, int> tagCounts;
    for (int i = 0; i < chosen.size(); ++i) {
        if (chosen[i].tag.isEmpty()) {
            chosen[i].tag = formatGpuShortTag(chosen[i].name, i);
        }
        tagCounts[chosen[i].tag] = tagCounts.value(chosen[i].tag, 0) + 1;
    }

    QHash<QString, int> seenCounts;
    for (GpuDescriptor &d : chosen) {
        if (tagCounts.value(d.tag) > 1) {
            const int occ = seenCounts.value(d.tag, 0);
            seenCounts[d.tag] = occ + 1;
            d.tag = QStringLiteral("%1#%2").arg(d.tag).arg(occ);
        }
    }

    return chosen;
}

bool isVirtualOrTunnelInterface(const QString &ifName) {
    if (ifName == QLatin1String("lo") || ifName == QLatin1String("home-lan")) {
        return true;
    }
    static constexpr const char *kVirtualPrefixes[] = {
        "docker", "br-", "veth", "virbr", "cni", "podman",
        "wg", "tun", "tap", "tailscale", "zt",
        "utun", "ppp", "ipsec", "nordlynx", "mullvad",
        "proton", "cscotun", "gpd", "nebula",
    };
    return std::ranges::any_of(kVirtualPrefixes, [&ifName](const char *prefix) {
        return ifName.startsWith(QLatin1String(prefix));
    });
}

QString readLinuxNetDevType(const QString &ifName, const QString &sysNetRoot) {
    const QString trimmedName = ifName.trimmed();
    if (trimmedName.isEmpty() ||
        trimmedName.contains(QLatin1Char('/')) ||
        trimmedName.contains(QLatin1Char('\\')) ||
        trimmedName.contains(QLatin1String(".."))) {
        return {};
    }
    QFile uevent(QDir(sysNetRoot).filePath(trimmedName + QStringLiteral("/uevent")));
    if (!uevent.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    const QList<QByteArray> lines = uevent.readAll().split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromUtf8(rawLine).trimmed();
        if (line.startsWith(QLatin1String("DEVTYPE="))) {
            return line.mid(8).trimmed();
        }
    }
    return {};
}

bool isLinuxTunInterface(const QString &ifName, const QString &sysNetRoot) {
    const QString trimmedName = ifName.trimmed();
    if (trimmedName.isEmpty() ||
        trimmedName.contains(QLatin1Char('/')) ||
        trimmedName.contains(QLatin1Char('\\')) ||
        trimmedName.contains(QLatin1String(".."))) {
        return false;
    }
    return QFile::exists(QDir(sysNetRoot).filePath(trimmedName + QStringLiteral("/tun_flags")));
}

namespace {

bool isValidVpnIpv4(const QString &ipv4) {
    const QHostAddress addr(ipv4.trimmed());
    return !addr.isNull() &&
           addr.protocol() == QAbstractSocket::IPv4Protocol &&
           !addr.isLoopback() &&
           !addr.isLinkLocal();
}

bool isExcludedNonVpn(const VpnInterfaceCandidate &candidate) {
    if (candidate.isLoopback) {
        return true;
    }
    const QString nameLower = candidate.name.trimmed().toLower();
    const QString displayLower = candidate.displayName.trimmed().toLower();
    const QString descLower = candidate.description.trimmed().toLower();

    static const QRegularExpression reLoopbackName(QStringLiteral("^lo[0-9]*$"));
    if (reLoopbackName.match(nameLower).hasMatch() || reLoopbackName.match(displayLower).hasMatch()) {
        return true;
    }

    static constexpr const char *kExcludedPrefixes[] = {
        "docker", "br-", "veth", "virbr", "cni", "podman",
        "kube-", "flannel", "cali", "lxc", "incus", "vboxnet",
        "vmnet", "awdl", "llw", "bridge", "anpi", "gif", "stf",
    };
    for (const char *prefix : kExcludedPrefixes) {
        const QLatin1String p(prefix);
        if (nameLower.startsWith(p) || displayLower.startsWith(p)) {
            return true;
        }
    }

    static constexpr const char *kExcludedSubstrings[] = {
        "hyper-v", "vethernet", "wsl", "virtualbox", "vmware",
        "loopback", "teredo", "isatap", "6to4", "km-test",
        "npcap", "bluetooth",
    };
    for (const char *sub : kExcludedSubstrings) {
        const QLatin1String s(sub);
        if (descLower.contains(s) || displayLower.contains(s)) {
            return true;
        }
    }
    return false;
}

int classifyVpnCandidateTier(const VpnInterfaceCandidate &candidate,
                             const QString &preferredInterface) {
    const QString pref = preferredInterface.trimmed();
    if (!pref.isEmpty() &&
        (candidate.name.compare(pref, Qt::CaseInsensitive) == 0 ||
         candidate.displayName.compare(pref, Qt::CaseInsensitive) == 0)) {
        return 0;
    }

    const QString nameTrim = candidate.name.trimmed();
    const QString displayTrim = candidate.displayName.trimmed();
    const QString descTrim = candidate.description.trimmed();

    // Tier 1: WireGuard interfaces across Linux (DEVTYPE=wireguard), Windows (WireGuard/Wintun), and custom names
    if (descTrim.compare(QLatin1String("wireguard"), Qt::CaseInsensitive) == 0 ||
        descTrim.contains(QLatin1String("wireguard"), Qt::CaseInsensitive) ||
        descTrim.contains(QLatin1String("wintun"), Qt::CaseInsensitive)) {
        return 1;
    }
    static const QRegularExpression reWg(
        QStringLiteral("^wg([0-9_-].*)?$"),
        QRegularExpression::CaseInsensitiveOption);
    if (nameTrim.compare(QLatin1String("home-lan"), Qt::CaseInsensitive) == 0 ||
        displayTrim.compare(QLatin1String("home-lan"), Qt::CaseInsensitive) == 0 ||
        nameTrim.contains(QLatin1String("wireguard"), Qt::CaseInsensitive) ||
        displayTrim.contains(QLatin1String("wireguard"), Qt::CaseInsensitive) ||
        reWg.match(nameTrim).hasMatch() ||
        reWg.match(displayTrim).hasMatch()) {
        return 1;
    }

    // Tier 2: Known VPN / tunnel drivers and OS interface prefixes
    if (candidate.isPointToPoint && descTrim.compare(QLatin1String("tun"), Qt::CaseInsensitive) == 0) {
        return 2;
    }
    static constexpr const char *kVpnDescKeywords[] = {
        "openvpn", "tap-windows", "tailscale", "zerotier", "nordlynx",
        "mullvad", "protonvpn", "cisco anyconnect", "pangp", "globalprotect",
        "fortinet", "vpn", "tunnel",
    };
    for (const char *kw : kVpnDescKeywords) {
        const QLatin1String k(kw);
        if (descTrim.contains(k, Qt::CaseInsensitive) ||
            displayTrim.contains(k, Qt::CaseInsensitive)) {
            return 2;
        }
    }

    static const QRegularExpression reTunnelName(
        QStringLiteral("^(?:utun[0-9]+|tun([0-9_-].*)?|tap([0-9_-].*)?|"
                       "tailscale[0-9_-]*|zt[a-z0-9_-]+|ppp[0-9]+|ipsec[0-9]+|"
                       "nordlynx.*|mullvad.*|proton.*|cscotun.*|gpd[0-9]*|"
                       "nebula.*|ovpn.*|openvpn.*)$"),
        QRegularExpression::CaseInsensitiveOption);
    if (reTunnelName.match(nameTrim).hasMatch() || reTunnelName.match(displayTrim).hasMatch()) {
        return 2;
    }

    return -1;
}

} // namespace

QList<ActiveVpnInfo> selectActiveVpns(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface) {
    struct RankedCandidate {
        int tier = -1;
        VpnInterfaceCandidate candidate;
        QString label;
    };

    QList<RankedCandidate> matches;
    for (const VpnInterfaceCandidate &c : candidates) {
        if (!c.isUp || !isValidVpnIpv4(c.ipv4) || isExcludedNonVpn(c)) {
            continue;
        }
        const int tier = classifyVpnCandidateTier(c, preferredInterface);
        if (tier < 0) {
            continue;
        }
        const QString display = c.displayName.trimmed();
        const QString label = !display.isEmpty() ? display : c.name.trimmed();
        matches.append(RankedCandidate{tier, c, label});
    }

    if (matches.isEmpty()) {
        return {};
    }

    std::sort(matches.begin(), matches.end(),
              [](const RankedCandidate &a, const RankedCandidate &b) {
                  if (a.tier != b.tier) {
                      return a.tier < b.tier;
                  }
                  if (a.candidate.isRunning != b.candidate.isRunning) {
                      return a.candidate.isRunning && !b.candidate.isRunning;
                  }
                  const bool aHomeLan = (a.candidate.name.compare(QLatin1String("home-lan"), Qt::CaseInsensitive) == 0);
                  const bool bHomeLan = (b.candidate.name.compare(QLatin1String("home-lan"), Qt::CaseInsensitive) == 0);
                  if (aHomeLan != bHomeLan) {
                      return aHomeLan && !bHomeLan;
                  }
                  const int cmp = QString::compare(a.label, b.label, Qt::CaseInsensitive);
                  if (cmp != 0) {
                      return cmp < 0;
                  }
                  return a.candidate.name < b.candidate.name;
              });

    QList<ActiveVpnInfo> result;
    result.reserve(matches.size());
    for (const RankedCandidate &m : matches) {
        result.append(ActiveVpnInfo{m.label, m.candidate.ipv4.trimmed()});
    }
    return result;
}

ActiveVpnInfo selectActiveVpn(
    const QList<VpnInterfaceCandidate> &candidates,
    const QString &preferredInterface) {
    const QList<ActiveVpnInfo> active = selectActiveVpns(candidates, preferredInterface);
    return active.isEmpty() ? ActiveVpnInfo{} : active.first();
}

QList<ActiveVpnInfo> queryActiveVpns(
    const QString &preferredInterface) {
    QString effectivePreferred = qEnvironmentVariable("GHOSTTY_UNION_VPN_INTERFACE").trimmed();
    if (effectivePreferred.isEmpty()) {
        effectivePreferred = preferredInterface.trimmed();
    }

    QList<VpnInterfaceCandidate> candidates;

#if defined(Q_OS_WIN)
    ULONG bufSize = 16384;
    std::vector<unsigned char> buffer;
    ULONG ret = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && ret == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(bufSize);
        ret = ::GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr,
            reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
            &bufSize);
    }
    if (ret == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
             adapter != nullptr;
             adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp ||
                adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                continue;
            }
            QString ipv4Str;
            for (PIP_ADAPTER_UNICAST_ADDRESS ua = adapter->FirstUnicastAddress;
                 ua != nullptr;
                 ua = ua->Next) {
                if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }
                const auto *sin = reinterpret_cast<const struct sockaddr_in *>(ua->Address.lpSockaddr);
                const quint32 ipv4Host = qFromBigEndian<quint32>(
                    reinterpret_cast<const uchar *>(&sin->sin_addr));
                const QHostAddress addr(ipv4Host);
                if (!addr.isNull() && !addr.isLoopback() && !addr.isLinkLocal()) {
                    ipv4Str = addr.toString();
                    break;
                }
            }
            if (ipv4Str.isEmpty()) {
                continue;
            }
            VpnInterfaceCandidate cand;
            cand.name = QString::fromLatin1(adapter->AdapterName);
            cand.displayName = adapter->FriendlyName ? QString::fromWCharArray(adapter->FriendlyName) : QString();
            cand.description = adapter->Description ? QString::fromWCharArray(adapter->Description) : QString();
            cand.ipv4 = ipv4Str;
            cand.isUp = true;
            cand.isRunning = true;
            cand.isPointToPoint = (adapter->IfType == IF_TYPE_PPP || adapter->IfType == IF_TYPE_TUNNEL);
#ifdef IF_TYPE_PROP_VIRTUAL
            cand.isPointToPoint = cand.isPointToPoint || (adapter->IfType == IF_TYPE_PROP_VIRTUAL);
#endif
            cand.isLoopback = false;
            candidates.append(cand);
        }
    }
#else
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    candidates.reserve(interfaces.size());
    for (const QNetworkInterface &netInterface : interfaces) {
        if (!netInterface.isValid()) {
            continue;
        }
        const auto flags = netInterface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        QString ipv4Str;
        for (const QNetworkAddressEntry &entry : netInterface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                !ip.isLoopback() && !ip.isLinkLocal()) {
                ipv4Str = ip.toString();
                break;
            }
        }
        if (ipv4Str.isEmpty()) {
            continue;
        }
        const QString name = netInterface.name();
        const QString human = netInterface.humanReadableName();
        VpnInterfaceCandidate cand;
        cand.name = name;
        cand.displayName = human.isEmpty() ? name : human;
        cand.ipv4 = ipv4Str;
        cand.isUp = flags.testFlag(QNetworkInterface::IsUp);
        cand.isRunning = flags.testFlag(QNetworkInterface::IsRunning);
        cand.isPointToPoint = flags.testFlag(QNetworkInterface::IsPointToPoint);
        cand.isLoopback = false;
#if defined(Q_OS_LINUX)
        cand.description = readLinuxNetDevType(name);
        if (cand.description.isEmpty() && cand.isPointToPoint && isLinuxTunInterface(name)) {
            cand.description = QStringLiteral("tun");
        }
#endif
        candidates.append(cand);
    }
#endif

    return selectActiveVpns(candidates, effectivePreferred);
}

ActiveVpnInfo queryActiveVpn(const QString &preferredInterface) {
    const QList<ActiveVpnInfo> active = queryActiveVpns(preferredInterface);
    return active.isEmpty() ? ActiveVpnInfo{} : active.first();
}

QString queryIpv4ForInterface(const QString &ifName) {
    const QNetworkInterface netInterface = QNetworkInterface::interfaceFromName(ifName);
    if (!netInterface.isValid() || !netInterface.flags().testFlag(QNetworkInterface::IsUp)) {
        return {};
    }
    for (const QNetworkAddressEntry &entry : netInterface.addressEntries()) {
        if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
            return entry.ip().toString();
        }
    }
    return {};
}

QString queryPrimaryPrivateIpv4() {
    QString wlanIp = queryIpv4ForInterface(QStringLiteral("wlan0"));
    if (!wlanIp.isEmpty()) {
        return wlanIp;
    }

    QString fallbackIp;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &netInterface : interfaces) {
        if (!netInterface.isValid()) {
            continue;
        }
        const auto flags = netInterface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack) ||
            flags.testFlag(QNetworkInterface::IsPointToPoint)) {
            continue;
        }
        const QString name = netInterface.name();
        if (isVirtualOrTunnelInterface(name)) {
            continue;
        }
#if defined(Q_OS_LINUX)
        if (readLinuxNetDevType(name).compare(QLatin1String("wireguard"), Qt::CaseInsensitive) == 0 ||
            isLinuxTunInterface(name)) {
            continue;
        }
#endif
        for (const QNetworkAddressEntry &entry : netInterface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                !ip.isLoopback() && !ip.isLinkLocal()) {
                if (name.startsWith(QLatin1String("wl")) ||
                    name.startsWith(QLatin1String("en")) ||
                    name.startsWith(QLatin1String("eth"))) {
                    return ip.toString();
                }
                if (fallbackIp.isEmpty()) {
                    fallbackIp = ip.toString();
                }
            }
        }
    }
    return fallbackIp;
}

QString parsePublicIpv4Response(const QByteArray &body) {
    if (body.isEmpty() || body.size() > 64) {
        return {};
    }
    const QString trimmed = QString::fromUtf8(body).trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    for (const QChar ch : trimmed) {
        if (ch.isSpace()) {
            return {};
        }
    }
    const QHostAddress addr(trimmed);
    if (addr.isNull() ||
        addr.protocol() != QAbstractSocket::IPv4Protocol ||
        !addr.isGlobal() ||
        addr.isPrivateUse() ||
        addr.isLoopback()) {
        return {};
    }
    return addr.toString();
}

} // namespace GhosttyUnionTelemetry
