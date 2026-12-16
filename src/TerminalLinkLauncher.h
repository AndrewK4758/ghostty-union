#pragma once

#include "AppConfig.h"

#include <QString>
#include <QStringList>

namespace GhosttyUnionLink {

struct LinkEditorInvocation {
    bool valid = false;
    bool useBuiltInFallback = false;
    QString program;
    QStringList args;
    QString errorReason;
};

[[nodiscard]] QStringList buildEditorArgv(const QString &absPath,
                                          int line,
                                          int column,
                                          const GhosttyUnionConfig::LinksConfig &linksConfig);

[[nodiscard]] LinkEditorInvocation buildLinkEditorInvocation(
    const QString &filePath,
    int line,
    int column,
    const GhosttyUnionConfig::LinksConfig &linksConfig);

[[nodiscard]] LinkEditorInvocation buildOsFallbackInvocation(
    const QString &filePath,
    GhosttyUnionShell::TargetOs targetOs = GhosttyUnionShell::currentTargetOs(),
    const QString &fallbackProgramOverride = {});

bool openLocalFile(const QString &filePath,
                   int line,
                   int column,
                   const GhosttyUnionConfig::LinksConfig &linksConfig);

} // namespace GhosttyUnionLink
