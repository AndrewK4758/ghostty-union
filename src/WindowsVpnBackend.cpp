#include "WindowsVpnBackend.h"

#include "VpnManager.h"

#include <QDir>
#include <QHash>
#include <QHostAddress>
#include <QSet>
#include <QtEndian>
#include <vector>

#if defined(Q_OS_WIN)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#endif

namespace {

QStringList scanWindowsWireGuardConfNames() {
    const QString programFiles = qEnvironmentVariable("ProgramFiles");
    if (programFiles.isEmpty()) {
        return {};
    }
    const QDir dir(programFiles + QStringLiteral("/WireGuard/Data/Configurations"));
    if (!dir.exists() || !dir.isReadable()) {
        return {};
    }
    const QStringList entries = dir.entryList(
        QStringList{QStringLiteral("*.conf"), QStringLiteral("*.conf.dpapi")},
        QDir::Files | QDir::Readable,
        QDir::Name);
    QStringList paths;
    paths.reserve(entries.size());
    for (const QString &fileName : entries) {
        paths.append(dir.filePath(fileName));
    }
    return VpnManager::parseConfFilenames(paths);
}

#if defined(Q_OS_WIN)
struct WindowsAdapterInfo {
    QString alias;
    QString ipv4;
};

QHash<QString, WindowsAdapterInfo> queryWindowsAdaptersByName() {
    QHash<QString, WindowsAdapterInfo> map;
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
    if (ret != NO_ERROR) {
        return map;
    }
    for (PIP_ADAPTER_ADDRESSES adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         adapter != nullptr;
         adapter = adapter->Next) {
        if (!adapter->FriendlyName) {
            continue;
        }
        const QString alias = QString::fromWCharArray(adapter->FriendlyName);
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
        map.insert(alias.toLower(), WindowsAdapterInfo{alias, ipv4Str});
    }
    return map;
}
#endif

} // namespace

WindowsVpnBackend::WindowsVpnBackend(QObject *parent)
    : VpnBackendBase(parent) {
}

void WindowsVpnBackend::discoverProfilesAsync() {
    const QStringList args = {
        QStringLiteral("query"),
        QStringLiteral("type="),
        QStringLiteral("service"),
        QStringLiteral("state="),
        QStringLiteral("all"),
    };
    runCommandAsync(QStringLiteral("sc.exe"), args,
                    [this](const QString &stdOut, const QString &stdErr, int exitCode) {
                        QList<VpnProfileEntry> profiles;
                        QString err;
                        if (exitCode == 0) {
                            profiles = VpnManager::parseWindowsScQueryServices(stdOut);
                        } else {
                            err = stdErr.isEmpty()
                                      ? QStringLiteral("sc.exe exited with code %1").arg(exitCode)
                                      : stdErr;
                        }

                        QSet<QString> seenNames;
#if defined(Q_OS_WIN)
                        const QHash<QString, WindowsAdapterInfo> adapters = queryWindowsAdaptersByName();
#endif
                        for (VpnProfileEntry &entry : profiles) {
                            seenNames.insert(entry.id.toLower());
                            entry.interfaceName = entry.id;
#if defined(Q_OS_WIN)
                            const auto it = adapters.constFind(entry.id.toLower());
                            if (it != adapters.cend()) {
                                entry.interfaceName = it->alias;
                                if (entry.isActive()) {
                                    entry.ipv4 = it->ipv4;
                                }
                            }
#endif
                        }

                        // Filename-only fallback for Configurations directory (never opens key material)
                        for (const QString &confName : scanWindowsWireGuardConfNames()) {
                            if (seenNames.contains(confName.toLower())) {
                                continue;
                            }
                            VpnProfileEntry entry;
                            entry.id = confName;
                            entry.displayName = confName;
                            entry.interfaceName = confName;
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

void WindowsVpnBackend::setProfileActiveAsync(const QString &id, bool active) {
    if (!VpnManager::isValidIdentifier(id)) {
        Q_EMIT profileOperationFinished(id, false, QStringLiteral("Invalid WireGuard profile identifier."));
        return;
    }
    const QStringList args = VpnManager::buildWindowsToggleArgs(id, active);
    runCommandAsync(QStringLiteral("sc.exe"), args,
                    [this, id](const QString & /*stdOut*/, const QString &stdErr, int exitCode) {
                        if (exitCode != 0) {
                            const QString err = stdErr.isEmpty()
                                                    ? QStringLiteral("sc.exe exited with code %1").arg(exitCode)
                                                    : stdErr;
                            Q_EMIT profileOperationFinished(id, false, err);
                            return;
                        }
                        Q_EMIT profileOperationFinished(id, true, {});
                    });
}

QHash<QString, VpnTrafficSample> WindowsVpnBackend::sampleInterfaceCounters(
    const QStringList &interfaceNames) {
    QHash<QString, VpnTrafficSample> result;
#if defined(Q_OS_WIN)
    if (interfaceNames.isEmpty()) {
        return result;
    }
    PMIB_IF_TABLE2 table = nullptr;
    if (::GetIfTable2(&table) != NO_ERROR || !table) {
        return result;
    }
    QHash<QString, QString> wantedByLower;
    wantedByLower.reserve(interfaceNames.size());
    for (const QString &name : interfaceNames) {
        wantedByLower.insert(name.toLower(), name);
    }
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2 &row = table->Table[i];
        const QString alias = QString::fromWCharArray(row.Alias);
        const auto it = wantedByLower.constFind(alias.toLower());
        if (it == wantedByLower.cend()) {
            continue;
        }
        result.insert(it.value(), VpnTrafficSample{
                                      static_cast<quint64>(row.InOctets),
                                      static_cast<quint64>(row.OutOctets),
                                      true,
                                  });
    }
    ::FreeMibTable(table);
#else
    Q_UNUSED(interfaceNames);
#endif
    return result;
}
