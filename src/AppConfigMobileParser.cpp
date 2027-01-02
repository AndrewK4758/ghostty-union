#include "AppConfigMobileParser.h"
#include "AppConfigMobileToml.h"

#include <QSet>
#include <QUrl>

#include <initializer_list>
#include <string_view>

namespace GhosttyUnionConfig::Detail {

namespace {

QString toQStr(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

void warnField(QList<ConfigDiagnostic> &diags,
               const QString &sourcePath,
               const QString &code,
               const QString &msg,
               const toml::node &node) {
    emitFieldWarning(diags, sourcePath, code, msg,
                     static_cast<int>(node.source().begin.line),
                     static_cast<int>(node.source().begin.column));
}

void warnUnknownKeys(QList<ConfigDiagnostic> &diags,
                     const QString &sourcePath,
                     const toml::table &tbl,
                     const QString &section,
                     std::initializer_list<const char *> allowed) {
    QSet<QString> ok;
    for (const char *k : allowed) {
        ok.insert(QLatin1String(k));
    }
    for (const auto &[k, v] : tbl) {
        const QString key = toQStr(k.str());
        if (!ok.contains(key)) {
            warnField(diags, sourcePath, QStringLiteral("config.key.unknown"),
                      QStringLiteral("Unknown configuration key '%1.%2'").arg(section, key), v);
        }
    }
}

bool isLoopbackHost(const QString &host) {
    const QString lower = host.trimmed().toLower();
    return lower == QLatin1String("127.0.0.1") ||
           lower == QLatin1String("::1") ||
           lower == QLatin1String("[::1]");
}

} // namespace

bool isValidRelayUrl(const QString &url, bool allowLoopbackWs, QString *reasonOut) {
    auto fail = [&](const QString &msg) {
        if (reasonOut) {
            *reasonOut = msg;
        }
        return false;
    };
    if (url.isEmpty() || url.toUtf8().size() > 2048) {
        return fail(QStringLiteral("relay_url length must be in 1..2048 bytes"));
    }
    for (const QChar ch : url) {
        const ushort u = ch.unicode();
        if (u <= 0x20 || u >= 0x7F || u == '\\' || u == '"' || u == '<' || u == '>') {
            return fail(QStringLiteral("relay_url contains forbidden characters"));
        }
    }
    if (url.contains(QLatin1Char('?')) || url.contains(QLatin1Char('#'))) {
        return fail(QStringLiteral("relay_url must not contain query or fragment"));
    }

    const bool isWss = url.startsWith(QLatin1String("wss://"));
    const bool isWs = url.startsWith(QLatin1String("ws://"));
    if (!isWss && !isWs) {
        return fail(QStringLiteral("relay_url must use wss://"));
    }

    const QUrl parsed(url, QUrl::StrictMode);
    if (!parsed.isValid() || parsed.host().isEmpty() || !parsed.userInfo().isEmpty()) {
        return fail(QStringLiteral("relay_url must have a valid host and no userinfo"));
    }
    if (parsed.port(443) < 1 || parsed.port(443) > 65535) {
        return fail(QStringLiteral("relay_url port out of range"));
    }
    const QString authority = url.mid(isWss ? 6 : 5).section(QLatin1Char('/'), 0, 0);
    if (authority.contains(QLatin1Char('@'))) {
        return fail(QStringLiteral("relay_url must not contain userinfo"));
    }
    if (isWs && (!allowLoopbackWs || !isLoopbackHost(parsed.host()))) {
        return fail(QStringLiteral("plaintext ws:// is not allowed for relay_url"));
    }
    return true;
}

bool isValidDirectEndpoint(const QString &endpoint, QString *reasonOut) {
    auto fail = [&](const QString &msg) {
        if (reasonOut) *reasonOut = msg;
        return false;
    };
    if (endpoint.isEmpty() || endpoint.toUtf8().size() > 256) {
        return fail(QStringLiteral("direct endpoint length must be in 1..256 bytes"));
    }
    for (const QChar ch : endpoint) {
        const ushort u = ch.unicode();
        if (u <= 0x20 || u >= 0x7F || u == '/' || u == '?' || u == '#' ||
            u == '@' || u == '\\' || u == '"' || u == '<' || u == '>') {
            return fail(QStringLiteral("direct endpoint contains forbidden characters"));
        }
    }
    QString host;
    QString portStr;
    if (endpoint.startsWith(QLatin1Char('['))) {
        const qsizetype close = endpoint.indexOf(QLatin1Char(']'));
        if (close <= 1 || close + 1 >= endpoint.size() ||
            endpoint.at(close + 1) != QLatin1Char(':')) {
            return fail(QStringLiteral("direct endpoint must be [ipv6]:port"));
        }
        host = endpoint.mid(1, close - 1);
        portStr = endpoint.mid(close + 2);
    } else {
        const qsizetype colon = endpoint.lastIndexOf(QLatin1Char(':'));
        if (colon <= 0) {
            return fail(QStringLiteral("direct endpoint must be host:port"));
        }
        host = endpoint.left(colon);
        if (host.contains(QLatin1Char(':')) || host.contains(QLatin1Char('[')) ||
            host.contains(QLatin1Char(']'))) {
            return fail(QStringLiteral("malformed direct endpoint host"));
        }
        portStr = endpoint.mid(colon + 1);
    }
    if (host.isEmpty() || portStr.isEmpty() || portStr.size() > 5) {
        return fail(QStringLiteral("invalid direct endpoint host or port"));
    }
    bool ok = false;
    const uint port = portStr.toUInt(&ok);
    if (!ok || port < 1u || port > 65535u) {
        return fail(QStringLiteral("direct endpoint port must be in 1..65535"));
    }
    return true;
}

QString resolveEffectiveRelayUrl(const QString &envUrl,
                                 const QString &configUrl,
                                 const QString &envFileUrl,
                                 bool allowLoopbackWs) {
    const QString trimmedEnv = envUrl.trimmed();
    if (!trimmedEnv.isEmpty() && isValidRelayUrl(trimmedEnv, allowLoopbackWs)) {
        return trimmedEnv;
    }
    const QString trimmedCfg = configUrl.trimmed();
    if (!trimmedCfg.isEmpty() && isValidRelayUrl(trimmedCfg, allowLoopbackWs)) {
        return trimmedCfg;
    }
    const QString trimmedFile = envFileUrl.trimmed();
    if (!trimmedFile.isEmpty() && isValidRelayUrl(trimmedFile, allowLoopbackWs)) {
        return trimmedFile;
    }
    return {};
}

void parseSessionSection(const toml::table &tbl,
                         const QString &sourcePath,
                         SessionConfig &ioSession,
                         QList<ConfigDiagnostic> &ioDiagnostics) {
    warnUnknownKeys(ioDiagnostics, sourcePath, tbl, QStringLiteral("session"),
                    {"auto_restore", "pane_history_retention_hours", "daemon_enabled"});

    if (const toml::node *n = tbl.get("auto_restore")) {
        if (const auto *b = n->as_boolean()) {
            ioSession.autoRestore = b->get();
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("Expected boolean for [session].auto_restore"), *n);
        }
    }
    if (const toml::node *n = tbl.get("pane_history_retention_hours")) {
        const auto *iv = n->as_integer();
        if (iv && iv->get() >= 1 && iv->get() <= 8760) {
            ioSession.paneHistoryRetentionHours = static_cast<int>(iv->get());
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("[session].pane_history_retention_hours must be an integer in [1, 8760]"), *n);
        }
    }
    if (const toml::node *n = tbl.get("daemon_enabled")) {
        if (const auto *b = n->as_boolean()) {
            ioSession.daemonEnabled = b->get();
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("Expected boolean for [session].daemon_enabled"), *n);
        }
    }
}

void parseMobileSection(const toml::table &tbl,
                        const QString &sourcePath,
                        MobileConfig &ioMobile,
                        QList<ConfigDiagnostic> &ioDiagnostics) {
    warnUnknownKeys(ioDiagnostics, sourcePath, tbl, QStringLiteral("mobile"),
                    {"relay_url", "idle_timeout_minutes", "allow_remote_pane_manage",
                     "direct_listen", "direct_advertise", "allow_remote_file_open"});

    if (const toml::node *n = tbl.get("relay_url")) {
        const auto *sv = n->as_string();
        if (!sv) {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("Expected string for [mobile].relay_url"), *n);
            ioMobile.relayUrl.clear();
        } else {
            const QString candidate = toQStr(sv->get()).trimmed();
            if (candidate.isEmpty()) {
                ioMobile.relayUrl.clear();
            } else {
                QString reason;
                if (isValidRelayUrl(candidate, /*allowLoopbackWs=*/false, &reason)) {
                    ioMobile.relayUrl = candidate;
                } else {
                    warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                              QStringLiteral("Invalid [mobile].relay_url: %1").arg(reason), *n);
                    ioMobile.relayUrl.clear();
                }
            }
        }
    }

    if (const toml::node *n = tbl.get("idle_timeout_minutes")) {
        const auto *iv = n->as_integer();
        if (iv && iv->get() >= 1 && iv->get() <= 240) {
            ioMobile.idleTimeoutMinutes = static_cast<int>(iv->get());
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("[mobile].idle_timeout_minutes must be an integer in [1, 240]"), *n);
            ioMobile.idleTimeoutMinutes = 30;
        }
    }

    if (const toml::node *n = tbl.get("allow_remote_pane_manage")) {
        if (const auto *bv = n->as_boolean()) {
            ioMobile.allowRemotePaneManage = bv->get();
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("Expected boolean for [mobile].allow_remote_pane_manage"), *n);
            ioMobile.allowRemotePaneManage = true;
        }
    }

    if (const toml::node *n = tbl.get("allow_remote_file_open")) {
        if (const auto *bv = n->as_boolean()) {
            ioMobile.allowRemoteFileOpen = bv->get();
        } else {
            warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                      QStringLiteral("Expected boolean for [mobile].allow_remote_file_open"), *n);
            ioMobile.allowRemoteFileOpen = false;
        }
    }

    const auto parseEndpointField = [&](const char *key, QString &dst) {
        if (const toml::node *n = tbl.get(key)) {
            const auto *sv = n->as_string();
            if (!sv) {
                warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                          QStringLiteral("Expected string for [mobile].%1").arg(QLatin1String(key)), *n);
                dst.clear();
            } else {
                const QString candidate = toQStr(sv->get()).trimmed();
                if (candidate.isEmpty()) {
                    dst.clear();
                } else {
                    QString reason;
                    if (isValidDirectEndpoint(candidate, &reason)) {
                        dst = candidate;
                    } else {
                        warnField(ioDiagnostics, sourcePath, QStringLiteral("config.field.invalid"),
                                  QStringLiteral("Invalid [mobile].%1: %2").arg(QLatin1String(key), reason), *n);
                        dst.clear();
                    }
                }
            }
        }
    };
    parseEndpointField("direct_listen", ioMobile.directListen);
    parseEndpointField("direct_advertise", ioMobile.directAdvertise);
}

} // namespace GhosttyUnionConfig::Detail
