#pragma once

#include "AppConfig.h"

#include <QList>
#include <QString>

namespace GhosttyUnionConfig::Detail {

/**
 * Validates a relay WebSocket URL strictly (`wss://`, no userinfo/query/fragment/control
 * characters, <= 2048 bytes). Plaintext `ws://` is rejected unless `allowLoopbackWs` is
 * explicitly enabled by tests and the host is loopback (`localhost`, `127.0.0.1`, `::1`).
 */
[[nodiscard]] bool isValidRelayUrl(const QString &url,
                                   bool allowLoopbackWs = false,
                                   QString *reasonOut = nullptr);

/**
 * Resolves the effective relay URL for new pairings using strict precedence:
 * `envUrl > configUrl > envFileUrl`.
 */
[[nodiscard]] QString resolveEffectiveRelayUrl(const QString &envUrl,
                                               const QString &configUrl,
                                               const QString &envFileUrl,
                                               bool allowLoopbackWs = false);

} // namespace GhosttyUnionConfig::Detail
