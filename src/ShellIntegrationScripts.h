#pragma once

#include <QByteArray>
#include <QString>

namespace GhosttyUnionHistory {

[[nodiscard]] QString detectGhosttyBashIntegrationPath();
[[nodiscard]] QByteArray zshEnvWrapperScript();
[[nodiscard]] QByteArray bashRcWrapperScript();

} // namespace GhosttyUnionHistory
