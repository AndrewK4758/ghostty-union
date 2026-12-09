#pragma once

#include <QSet>
#include <QString>

namespace GhosttyUnionHistory {

[[nodiscard]] QString generatePaneId();
[[nodiscard]] bool isValidPaneId(const QString &paneId);

[[nodiscard]] QString historyDirectory();
[[nodiscard]] QString historyFilePath(const QString &paneId);
QString ensureHistoryFile(const QString &paneId);

bool removePaneHistory(const QString &paneId);
int pruneHistoryFiles(const QSet<QString> &keepPaneIds, qint64 minAgeSeconds = 0);
int removeSpecificPaneHistories(const QSet<QString> &candidatePaneIds,
                                const QSet<QString> &keepPaneIds);

[[nodiscard]] QString ensureZshWrapperDir();
[[nodiscard]] QString ensureBashRcFile();
[[nodiscard]] QString detectGhosttyZshEnvPath();

[[nodiscard]] QString powerShellInitCommand();
[[nodiscard]] bool isPowerShellExecutable(const QString &shellPathOrName);
[[nodiscard]] QString buildWindowsShellCommandLine(const QString &shellOverride,
                                                   const QString &resolvedShellExe,
                                                   bool hasPaneHistory);

} // namespace GhosttyUnionHistory
