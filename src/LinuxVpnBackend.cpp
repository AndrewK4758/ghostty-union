#include "LinuxVpnBackend.h"

#include "VpnManager.h"

#include <QAbstractSocket>
#include <QFile>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>

namespace {

QString queryInterfaceIpv4(const QString &ifName) {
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

bool readSysfsCounter(const QString &path, quint64 &value) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray raw = file.readAll().trimmed();
    bool ok = false;
    const quint64 parsed = raw.toULongLong(&ok);
    if (!ok) {
        return false;
    }
    value = parsed;
    return true;
}

} // namespace

LinuxVpnBackend::LinuxVpnBackend(QObject *parent)
    : VpnBackendBase(parent) {
}

void LinuxVpnBackend::discoverProfilesAsync() {
    const QStringList args = {
        QStringLiteral("-t"),
        QStringLiteral("-f"),
        QStringLiteral("NAME,UUID,TYPE,STATE,DEVICE"),
        QStringLiteral("connection"),
        QStringLiteral("show"),
    };
    runCommandAsync(QStringLiteral("nmcli"), args,
                    [this](const QString &stdOut, const QString &stdErr, int exitCode) {
                        if (exitCode != 0) {
                            const QString err = stdErr.isEmpty()
                                                    ? QStringLiteral("nmcli exited with code %1").arg(exitCode)
                                                    : stdErr;
                            Q_EMIT profilesDiscovered({}, err);
                            return;
                        }
                        QList<VpnProfileEntry> profiles = VpnManager::parseNmcliConnections(stdOut);
                        for (VpnProfileEntry &entry : profiles) {
                            if (entry.isActive() && !entry.interfaceName.isEmpty()) {
                                entry.ipv4 = queryInterfaceIpv4(entry.interfaceName);
                            }
                        }
                        Q_EMIT profilesDiscovered(profiles, {});
                    });
}

void LinuxVpnBackend::setProfileActiveAsync(const QString &id, bool active) {
    if (!VpnManager::isValidIdentifier(id)) {
        Q_EMIT profileOperationFinished(id, false, QStringLiteral("Invalid WireGuard profile identifier."));
        return;
    }
    const QStringList args = VpnManager::buildLinuxToggleArgs(id, active);
    runCommandAsync(QStringLiteral("nmcli"), args,
                    [this, id](const QString & /*stdOut*/, const QString &stdErr, int exitCode) {
                        if (exitCode != 0) {
                            const QString err = stdErr.isEmpty()
                                                    ? QStringLiteral("nmcli exited with code %1").arg(exitCode)
                                                    : stdErr;
                            Q_EMIT profileOperationFinished(id, false, err);
                            return;
                        }
                        Q_EMIT profileOperationFinished(id, true, {});
                    });
}

QHash<QString, VpnTrafficSample> LinuxVpnBackend::sampleInterfaceCounters(
    const QStringList &interfaceNames) {
    QHash<QString, VpnTrafficSample> result;
    QStringList fallbackIfaces;

    for (const QString &iface : interfaceNames) {
        if (!VpnManager::isValidIdentifier(iface) || iface.contains(QLatin1Char('/'))) {
            continue;
        }
        quint64 rx = 0;
        quint64 tx = 0;
        const QString base = QStringLiteral("/sys/class/net/%1/statistics").arg(iface);
        if (readSysfsCounter(base + QStringLiteral("/rx_bytes"), rx) &&
            readSysfsCounter(base + QStringLiteral("/tx_bytes"), tx)) {
            result.insert(iface, VpnTrafficSample{rx, tx, true});
        } else {
            fallbackIfaces.append(iface);
        }
    }

    if (!fallbackIfaces.isEmpty()) {
        QFile procNet(QStringLiteral("/proc/net/dev"));
        if (procNet.open(QIODevice::ReadOnly)) {
            const QHash<QString, VpnTrafficSample> parsed =
                VpnManager::parseLinuxProcNetDevForInterfaces(procNet.readAll(), fallbackIfaces);
            for (auto it = parsed.cbegin(); it != parsed.cend(); ++it) {
                result.insert(it.key(), it.value());
            }
        }
    }

    return result;
}
