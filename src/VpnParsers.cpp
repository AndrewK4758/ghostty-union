#include "VpnManager.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

namespace {

QStringList splitNmcliLine(const QString &line) {
    QStringList fields;
    QString current;
    current.reserve(line.size());
    bool escaped = false;
    for (const QChar ch : line) {
        if (escaped) {
            current.append(ch);
            escaped = false;
        } else if (ch == QLatin1Char('\\')) {
            escaped = true;
        } else if (ch == QLatin1Char(':')) {
            fields.append(current);
            current.clear();
        } else {
            current.append(ch);
        }
    }
    if (escaped) {
        current.append(QLatin1Char('\\'));
    }
    fields.append(current);
    return fields;
}

VpnProfileState mapWindowsServiceState(const QString &stateToken) {
    if (stateToken.compare(QLatin1String("RUNNING"), Qt::CaseInsensitive) == 0) {
        return VpnProfileState::Connected;
    }
    if (stateToken.compare(QLatin1String("START_PENDING"), Qt::CaseInsensitive) == 0) {
        return VpnProfileState::Connecting;
    }
    if (stateToken.compare(QLatin1String("STOP_PENDING"), Qt::CaseInsensitive) == 0) {
        return VpnProfileState::Disconnecting;
    }
    return VpnProfileState::Disconnected;
}

} // namespace

bool VpnManager::isValidIdentifier(const QString &id) {
    if (id.isEmpty()) {
        return false;
    }
    if (id.startsWith(QLatin1Char('-')) ||
        id.startsWith(QLatin1Char('/')) ||
        id.startsWith(QLatin1Char('\\')) ||
        id.contains(QLatin1String(".."))) {
        return false;
    }
    for (const QChar c : id) {
        if (c.category() == QChar::Other_Control || c.unicode() < 0x20 || c.unicode() == 0x7F) {
            return false;
        }
    }
    return true;
}

void VpnManager::computeTrafficRates(VpnProfileEntry &entry,
                                     const VpnTrafficSample &sample,
                                     double intervalSec) {
    if (intervalSec <= 0.0 || !sample.valid) {
        return;
    }
    const quint64 rxDelta = (sample.rxBytes >= entry.rxBytes) ? (sample.rxBytes - entry.rxBytes) : 0ULL;
    const quint64 txDelta = (sample.txBytes >= entry.txBytes) ? (sample.txBytes - entry.txBytes) : 0ULL;
    entry.rxBps = static_cast<double>(rxDelta) / intervalSec;
    entry.txBps = static_cast<double>(txDelta) / intervalSec;
    entry.rxBytes = sample.rxBytes;
    entry.txBytes = sample.txBytes;
}

QList<VpnProfileEntry> VpnManager::parseNmcliConnections(const QString &output) {
    QList<VpnProfileEntry> result;
    const QStringList lines = output.split(QLatin1Char('\n'));
    for (QString rawLine : lines) {
        if (rawLine.endsWith(QLatin1Char('\r'))) {
            rawLine.chop(1);
        }
        if (rawLine.isEmpty()) {
            continue;
        }
        const QStringList fields = splitNmcliLine(rawLine);
        if (fields.size() < 5) {
            continue;
        }
        if (fields[2].compare(QLatin1String("wireguard"), Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QString name = fields[0];
        if (!isValidIdentifier(name)) {
            continue;
        }
        VpnProfileEntry entry;
        entry.id = name;
        entry.displayName = name;
        entry.interfaceName = fields[4].trimmed();
        entry.state = (fields[3].compare(QLatin1String("activated"), Qt::CaseInsensitive) == 0)
                          ? VpnProfileState::Connected
                          : VpnProfileState::Disconnected;
        entry.source = QStringLiteral("nmcli");
        result.append(std::move(entry));
    }
    return result;
}

QHash<QString, VpnTrafficSample> VpnManager::parseLinuxProcNetDevForInterfaces(
    const QByteArray &content,
    const QStringList &ifaces) {
    QHash<QString, VpnTrafficSample> result;
    if (content.isEmpty() || ifaces.isEmpty()) {
        return result;
    }
    static const QRegularExpression reWs(QStringLiteral("\\s+"));
    const QStringList lines = QString::fromUtf8(content).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const qsizetype colonPos = line.indexOf(QLatin1Char(':'));
        if (colonPos <= 0) {
            continue;
        }
        const QString iface = line.left(colonPos).trimmed();
        if (!ifaces.contains(iface)) {
            continue;
        }
        const QStringList cols = line.mid(colonPos + 1).split(reWs, Qt::SkipEmptyParts);
        if (cols.size() < 10) {
            continue;
        }
        bool okRx = false;
        bool okTx = false;
        const quint64 rx = cols[0].toULongLong(&okRx);
        const quint64 tx = cols[8].toULongLong(&okTx);
        if (okRx && okTx) {
            result.insert(iface, VpnTrafficSample{rx, tx, true});
        }
    }
    return result;
}

QStringList VpnManager::buildLinuxToggleArgs(const QString &id, bool active) {
    return {QStringLiteral("connection"), active ? QStringLiteral("up") : QStringLiteral("down"), id};
}

QList<VpnProfileEntry> VpnManager::parseMacScutilNcList(const QString &output) {
    QList<VpnProfileEntry> result;
    static const QRegularExpression reStatus(QStringLiteral("\\(([^)]+)\\)"));
    static const QRegularExpression reQuoted(QStringLiteral("\"([^\"]+)\""));

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (!line.contains(QLatin1String("wireguard"), Qt::CaseInsensitive)) {
            continue;
        }
        const auto nameMatch = reQuoted.match(line);
        if (!nameMatch.hasMatch()) {
            continue;
        }
        const QString name = nameMatch.captured(1).trimmed();
        if (!isValidIdentifier(name)) {
            continue;
        }
        VpnProfileState state = VpnProfileState::Disconnected;
        const auto statusMatch = reStatus.match(line);
        if (statusMatch.hasMatch()) {
            const QString s = statusMatch.captured(1).trimmed();
            if (s.compare(QLatin1String("Connected"), Qt::CaseInsensitive) == 0) {
                state = VpnProfileState::Connected;
            } else if (s.compare(QLatin1String("Connecting"), Qt::CaseInsensitive) == 0) {
                state = VpnProfileState::Connecting;
            } else if (s.compare(QLatin1String("Disconnecting"), Qt::CaseInsensitive) == 0) {
                state = VpnProfileState::Disconnecting;
            } else {
                state = VpnProfileState::Disconnected;
            }
        }
        VpnProfileEntry entry;
        entry.id = name;
        entry.displayName = name;
        entry.state = state;
        entry.source = QStringLiteral("scutil");
        result.append(std::move(entry));
    }
    return result;
}

QStringList VpnManager::parseConfFilenames(const QStringList &filePaths) {
    QStringList names;
    QSet<QString> seen;
    for (const QString &rawPath : filePaths) {
        QString fileName = QFileInfo(rawPath.trimmed()).fileName();
        if (fileName.isEmpty()) {
            continue;
        }
        if (fileName.endsWith(QLatin1String(".conf.dpapi"), Qt::CaseInsensitive)) {
            fileName.chop(11);
        } else if (fileName.endsWith(QLatin1String(".conf"), Qt::CaseInsensitive)) {
            fileName.chop(5);
        } else {
            continue;
        }
        if (!isValidIdentifier(fileName) || seen.contains(fileName)) {
            continue;
        }
        seen.insert(fileName);
        names.append(fileName);
    }
    return names;
}

QStringList VpnManager::buildMacScutilToggleArgs(const QString &serviceName, bool active) {
    return {QStringLiteral("--nc"), active ? QStringLiteral("start") : QStringLiteral("stop"), serviceName};
}

QList<VpnProfileEntry> VpnManager::parseWindowsScQueryServices(const QString &output) {
    QList<VpnProfileEntry> result;
    const QString kPrefix = QStringLiteral("WireGuardTunnel$");
    static const QRegularExpression reService(
        QStringLiteral("^\\s*SERVICE_NAME\\s*:\\s*(.+?)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression reState(
        QStringLiteral("^\\s*STATE\\s*:\\s*\\d+\\s+([A-Z_]+)"),
        QRegularExpression::CaseInsensitiveOption);

    QString currentName;
    VpnProfileState currentState = VpnProfileState::Disconnected;
    bool hasService = false;

    auto flushCurrent = [&]() {
        if (!hasService || currentName.isEmpty()) {
            hasService = false;
            currentName.clear();
            currentState = VpnProfileState::Disconnected;
            return;
        }
        VpnProfileEntry entry;
        entry.id = currentName;
        entry.displayName = currentName;
        entry.state = currentState;
        entry.source = QStringLiteral("sc.exe");
        result.append(std::move(entry));
        hasService = false;
        currentName.clear();
        currentState = VpnProfileState::Disconnected;
    };

    const QStringList lines = output.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r'))) {
            line.chop(1);
        }
        const auto svcMatch = reService.match(line);
        if (svcMatch.hasMatch()) {
            flushCurrent();
            const QString svcName = svcMatch.captured(1).trimmed();
            if (svcName.startsWith(kPrefix, Qt::CaseInsensitive)) {
                const QString profileName = svcName.mid(kPrefix.size());
                if (isValidIdentifier(profileName)) {
                    currentName = profileName;
                    hasService = true;
                }
            }
            continue;
        }
        if (hasService) {
            const auto stMatch = reState.match(line);
            if (stMatch.hasMatch()) {
                currentState = mapWindowsServiceState(stMatch.captured(1));
            }
        }
    }
    flushCurrent();
    return result;
}

QStringList VpnManager::buildWindowsToggleArgs(const QString &profileName, bool active) {
    return {active ? QStringLiteral("start") : QStringLiteral("stop"),
            QStringLiteral("WireGuardTunnel$") + profileName};
}
