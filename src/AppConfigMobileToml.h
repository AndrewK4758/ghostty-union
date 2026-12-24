#pragma once

#include "AppConfig.h"

#include <QList>
#include <QString>

#include <toml.hpp>

namespace GhosttyUnionConfig::Detail {

void parseSessionSection(const toml::table &tbl,
                         const QString &sourcePath,
                         SessionConfig &ioSession,
                         QList<ConfigDiagnostic> &ioDiagnostics);

void parseMobileSection(const toml::table &tbl,
                        const QString &sourcePath,
                        MobileConfig &ioMobile,
                        QList<ConfigDiagnostic> &ioDiagnostics);

} // namespace GhosttyUnionConfig::Detail
