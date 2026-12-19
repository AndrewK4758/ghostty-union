#include "MacOsVpnBackend.h"

#include "VpnManager.h"

#include <QAbstractSocket>
#include <QDir>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>
#include <QSet>

#if defined(Q_OS_MACOS)
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_dl.h>
#endif

namespace {

QStringList scanWireGuardConfNames() {
    const QStringList dirs = {
        QDir::homePath() + QStringLiteral("/.config/wireguard"),
        QStringLiteral("/opt/homebrew/etc/wireguard"),
        QStringLiteral("/usr/local/etc/wireguard"),
    };
    QStringList paths;
    for (const QString &dirPath : dirs) {
        const QDir dir(dirPath);
        if (!dir.exists() || !dir.isReadable()) {
            continue;
        }
        const QStringList entries = dir.entryList(
            QStringList{QStringLiteral("*.conf")},
            QDir::Files | QDir::Readable,
            QDir::Name);
        for (const QString &fileName : entries) {
            paths.append(dir.filePath(fileName));
        }
    }
    return VpnManager::parseConfFilenames(paths);
}

QString lookupMacInterfaceIpv4(const QString &ifName) {
    if (ifName.isEmpty()) {
        return {};
    }
    const QNetworkInterface iface = QNetworkInterface::interfaceFromName(ifName);
    if (!iface.isValid() || !iface.flags().testFlag(QNetworkInterface::IsUp)) {
        return {};
    }
    for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
        const QHostAddress ip = entry.ip();
        if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
            !ip.isLoopback() && !ip.isLinkLocal()) {
            return ip.toString();
        }
    }
    return {};
}

} // namespace

MacOsVpnBackend::MacOsVpnBackend(QObject *parent)
    : VpnBackendBase(parent) {
}

void MacOsVpnBackend::discoverProfilesAsync() {
    const QStringList args = {QStringLiteral("--nc"), QStringLiteral("list")};
    runCommandAsync(QStringLiteral("scutil"), args,
                    [this](const QString &stdOut, const QString &stdErr, int exitCode) {
                        QList<VpnProfileEntry> profiles;
                        QString err;
                        if (exitCode == 0) {
                            profiles = VpnManager::parseMacScutilNcList(stdOut);
                        } else {
                            err = stdErr.isEmpty()
                                      ? QStringLiteral("scutil exited with code %1").arg(exitCode)
                                      : stdErr;
                        }

                        QSet<QString> seenNames;
                        for (VpnProfileEntry &entry : profiles) {
                            seenNames.insert(entry.displayName.toLower());
                            if (entry.isActive() && !entry.interfaceName.isEmpty()) {
                                entry.ipv4 = lookupMacInterfaceIpv4(entry.interfaceName);
                            }
                        }

                        // Filename-only discovery for user-readable .conf files (never reads key material)
                        for (const QString &confName : scanWireGuardConfNames()) {
                            if (seenNames.contains(confName.toLower())) {
                                continue;
                            }
                            VpnProfileEntry entry;
                            entry.id = confName;
                            entry.displayName = confName;
                            entry.state = VpnProfileState::Disconnected;
                            entry.source = QStringLiteral("wg-conf");
                            entry.toggleable = false;
                            profiles.append(std::move(entry));
                        }

                        if (!profiles.isEmpty()) {
                            err.clear();
                        }
                        Q_EMIT profilesDiscovered(profiles, err);
                    });
}

void MacOsVpnBackend::setProfileActiveAsync(const QString &id, bool active) {
    if (!VpnManager::isValidIdentifier(id)) {
        Q_EMIT profileOperationFinished(id, false, QStringLiteral("Invalid WireGuard profile identifier."));
        return;
    }
    const QStringList args = VpnManager::buildMacScutilToggleArgs(id, active);
    runCommandAsync(QStringLiteral("scutil"), args,
                    [this, id](const QString & /*stdOut*/, const QString &stdErr, int exitCode) {
                        if (exitCode != 0) {
                            const QString err = stdErr.isEmpty()
                                                    ? QStringLiteral("scutil exited with code %1").arg(exitCode)
                                                    : stdErr;
                            Q_EMIT profileOperationFinished(id, false, err);
                            return;
                        }
                        Q_EMIT profileOperationFinished(id, true, {});
                    });
}

QHash<QString, VpnTrafficSample> MacOsVpnBackend::sampleInterfaceCounters(
    const QStringList &interfaceNames) {
    QHash<QString, VpnTrafficSample> result;
#if defined(Q_OS_MACOS)
    if (interfaceNames.isEmpty()) {
        return result;
    }
    struct ifaddrs *ifap = nullptr;
    if (::getifaddrs(&ifap) != 0 || !ifap) {
        return result;
    }
    const QSet<QString> wanted(interfaceNames.cbegin(), interfaceNames.cend());
    for (struct ifaddrs *ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr || !ifa->ifa_data) {
            continue;
        }
        if (ifa->ifa_addr->sa_family != AF_LINK) {
            continue;
        }
        const QString name = QString::fromLatin1(ifa->ifa_name);
        if (!wanted.contains(name)) {
            continue;
        }
        const auto *data = reinterpret_cast<const struct if_data *>(ifa->ifa_data);
        result.insert(name, VpnTrafficSample{
                                static_cast<quint64>(data->ifi_ibytes),
                                static_cast<quint64>(data->ifi_obytes),
                                true,
                            });
    }
    ::freeifaddrs(ifap);
#else
    Q_UNUSED(interfaceNames);
#endif
    return result;
}
