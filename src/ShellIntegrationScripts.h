#pragma once

#include <QByteArray>
#include <QString>

namespace GhosttyUnionHistory {

struct GhosttyResourcesDetection {
    bool found = false;
    QString resourcesDir;
    QString binDir;
};

[[nodiscard]] GhosttyResourcesDetection detectGhosttyResources();
[[nodiscard]] QString detectGhosttyBashIntegrationPath();
[[nodiscard]] QByteArray zshEnvWrapperScript();
[[nodiscard]] QByteArray bashRcWrapperScript();
[[nodiscard]] QString powerShellInitScript(bool includeHistory, bool includeOsc133);
[[nodiscard]] QString encodePowerShellCommand(const QString &script);

} // namespace GhosttyUnionHistory
