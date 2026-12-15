#include "ShellProfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

namespace GhosttyUnionShell {

namespace {

constexpr int kProfilesConfigVersion = 1;

void emitConfigDiagnostic(QStringList &diagnostics, const QString &message) {
    diagnostics.append(message);
    QTextStream(stderr) << "ghostty-union: " << message << "\n";
}

bool isValidEnvKey(const QString &key) {
    if (key.isEmpty() || hasInvalidControlChars(key)) {
        return false;
    }
    return !key.contains(QLatin1Char('='));
}

bool parseEnvObject(const QJsonObject &envObj, QMap<QString, QString> &outEnv, QString &errorOut) {
    for (auto it = envObj.constBegin(); it != envObj.constEnd(); ++it) {
        if (!isValidEnvKey(it.key()) || !it.value().isString()) {
            errorOut = QStringLiteral("invalid env entry '%1'").arg(it.key());
            return false;
        }
        const QString val = it.value().toString();
        if (hasInvalidControlChars(val)) {
            errorOut = QStringLiteral("control characters in env value for '%1'").arg(it.key());
            return false;
        }
        outEnv.insert(it.key(), val);
    }
    return true;
}

bool parseArgsArray(const QJsonArray &arr, QStringList &outArgs, QString &errorOut) {
    for (const QJsonValue &v : arr) {
        if (!v.isString()) {
            errorOut = QStringLiteral("non-string element in args array");
            return false;
        }
        const QString s = v.toString();
        if (hasInvalidControlChars(s)) {
            errorOut = QStringLiteral("control characters in args element");
            return false;
        }
        outArgs.append(s);
    }
    return true;
}

int findProfileIndexById(const QList<ShellProfile> &profiles, const QString &id) {
    for (int i = 0; i < profiles.size(); ++i) {
        if (profiles[i].id.compare(id, Qt::CaseInsensitive) == 0) {
            return i;
        }
    }
    return -1;
}

} // namespace

QString defaultProfilesFilePath() {
    const QString envOverride = qEnvironmentVariable("GHOSTTY_UNION_PROFILES_PATH").trimmed();
    if (!envOverride.isEmpty()) {
        return envOverride;
    }
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config/ghostty-union");
    }
    return QDir(configDir).filePath(QStringLiteral("profiles.json"));
}

QString loadDefaultProfileId() {
    const QSettings settings;
    const QString saved = settings.value(QStringLiteral("shell/defaultProfile")).toString().trimmed();
    if (saved.isEmpty() || hasInvalidControlChars(saved)) {
        return {};
    }
    return saved;
}

void saveDefaultProfileId(const QString &profileId) {
    const QString trimmed = profileId.trimmed();
    if (trimmed.isEmpty() || hasInvalidControlChars(trimmed)) {
        return;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("shell/defaultProfile"), trimmed);
}

ProfilesMergeResult mergeUserProfilesFile(const QList<ShellProfile> &builtInProfiles,
                                          const QString &filePath) {
    ProfilesMergeResult result;
    result.mergedProfiles = builtInProfiles;

    const QString resolvedPath = filePath.isEmpty() ? defaultProfilesFilePath() : filePath;
    QFile file(resolvedPath);
    if (!file.exists()) {
        return result;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        emitConfigDiagnostic(
            result.diagnostics,
            QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                           "path=%1 reason=unreadable")
                .arg(resolvedPath));
        return result;
    }

    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        emitConfigDiagnostic(
            result.diagnostics,
            QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                           "path=%1 reason=json_parse_error")
                .arg(resolvedPath));
        return result;
    }

    const QJsonObject root = doc.object();
    if (root.contains(QStringLiteral("version")) &&
        root.value(QStringLiteral("version")).toInt(0) != kProfilesConfigVersion) {
        emitConfigDiagnostic(
            result.diagnostics,
            QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                           "path=%1 reason=unsupported_version")
                .arg(resolvedPath));
        return result;
    }

    const QString cfgDefault = root.value(QStringLiteral("defaultProfile")).toString().trimmed();
    if (!cfgDefault.isEmpty() && !hasInvalidControlChars(cfgDefault)) {
        result.configDefaultProfileId = cfgDefault;
    }

    if (!root.contains(QStringLiteral("profiles"))) {
        return result;
    }
    if (!root.value(QStringLiteral("profiles")).isArray()) {
        emitConfigDiagnostic(
            result.diagnostics,
            QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                           "path=%1 reason=profiles_not_array")
                .arg(resolvedPath));
        return result;
    }

    const QJsonArray profilesArr = root.value(QStringLiteral("profiles")).toArray();
    for (int idx = 0; idx < profilesArr.size(); ++idx) {
        if (!profilesArr[idx].isObject()) {
            emitConfigDiagnostic(
                result.diagnostics,
                QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                               "index=%1 reason=entry_not_object")
                    .arg(idx));
            continue;
        }

        const QJsonObject obj = profilesArr[idx].toObject();
        const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty() || hasInvalidControlChars(id)) {
            emitConfigDiagnostic(
                result.diagnostics,
                QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                               "index=%1 reason=invalid_id")
                    .arg(idx));
            continue;
        }

        const int existingIdx = findProfileIndexById(result.mergedProfiles, id);
        const bool isBuiltInOverride = (existingIdx >= 0 && result.mergedProfiles[existingIdx].builtIn);
        ShellProfile candidate = (existingIdx >= 0) ? result.mergedProfiles[existingIdx] : ShellProfile{};
        if (existingIdx < 0) {
            candidate.id = id;
            candidate.builtIn = false;
        }

        bool entryValid = true;
        QString reason;

        if (obj.contains(QStringLiteral("name"))) {
            if (!obj.value(QStringLiteral("name")).isString()) {
                entryValid = false;
                reason = QStringLiteral("invalid_name");
            } else {
                const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
                if (hasInvalidControlChars(name)) {
                    entryValid = false;
                    reason = QStringLiteral("control_chars_in_name");
                } else if (!name.isEmpty()) {
                    candidate.displayName = name;
                }
            }
        }

        if (entryValid && obj.contains(QStringLiteral("program"))) {
            if (!obj.value(QStringLiteral("program")).isString()) {
                entryValid = false;
                reason = QStringLiteral("invalid_program");
            } else {
                const QString prog = obj.value(QStringLiteral("program")).toString().trimmed();
                if (prog.isEmpty() || hasInvalidControlChars(prog)) {
                    entryValid = false;
                    reason = QStringLiteral("empty_or_invalid_program");
                } else {
                    candidate.program = prog;
                    if (candidate.wslDistro.isEmpty()) {
                        candidate.kind = classifyShellExecutable(prog);
                    }
                }
            }
        } else if (entryValid && !isBuiltInOverride && candidate.program.isEmpty()) {
            entryValid = false;
            reason = QStringLiteral("missing_program");
        }

        if (entryValid && obj.contains(QStringLiteral("args"))) {
            if (!obj.value(QStringLiteral("args")).isArray()) {
                entryValid = false;
                reason = QStringLiteral("args_not_array");
            } else {
                QStringList parsedArgs;
                if (!parseArgsArray(obj.value(QStringLiteral("args")).toArray(), parsedArgs, reason)) {
                    entryValid = false;
                } else {
                    candidate.args = std::move(parsedArgs);
                }
            }
        }

        if (entryValid && obj.contains(QStringLiteral("env"))) {
            if (!obj.value(QStringLiteral("env")).isObject()) {
                entryValid = false;
                reason = QStringLiteral("env_not_object");
            } else {
                QMap<QString, QString> parsedEnv = candidate.env;
                if (!parseEnvObject(obj.value(QStringLiteral("env")).toObject(), parsedEnv, reason)) {
                    entryValid = false;
                } else {
                    candidate.env = std::move(parsedEnv);
                }
            }
        }

        if (entryValid && obj.contains(QStringLiteral("startingDirectory"))) {
            if (!obj.value(QStringLiteral("startingDirectory")).isString()) {
                entryValid = false;
                reason = QStringLiteral("invalid_starting_directory");
            } else {
                const QString startDir = obj.value(QStringLiteral("startingDirectory")).toString().trimmed();
                if (hasInvalidControlChars(startDir)) {
                    entryValid = false;
                    reason = QStringLiteral("control_chars_in_starting_directory");
                } else {
                    candidate.startingDirectory = startDir;
                }
            }
        }

        if (entryValid && obj.contains(QStringLiteral("wslDistro"))) {
            if (!obj.value(QStringLiteral("wslDistro")).isString()) {
                entryValid = false;
                reason = QStringLiteral("invalid_wsl_distro");
            } else {
                const QString distro = obj.value(QStringLiteral("wslDistro")).toString().trimmed();
                if (!distro.isEmpty() && !isValidWslDistroName(distro)) {
                    entryValid = false;
                    reason = QStringLiteral("invalid_wsl_distro_name");
                } else if (!distro.isEmpty()) {
                    candidate.wslDistro = distro;
                    candidate.kind = ShellKind::WindowsWsl;
                }
            }
        }

        if (entryValid && obj.contains(QStringLiteral("hidden"))) {
            if (!obj.value(QStringLiteral("hidden")).isBool()) {
                entryValid = false;
                reason = QStringLiteral("invalid_hidden_flag");
            } else {
                candidate.hidden = obj.value(QStringLiteral("hidden")).toBool();
            }
        }

        if (entryValid && candidate.kind == ShellKind::WindowsWsl && candidate.wslDistro.isEmpty()) {
            for (int i = 0; i < candidate.args.size(); ++i) {
                if (candidate.args[i] == QLatin1String("-d") || candidate.args[i] == QLatin1String("--distribution")) {
                    if (i + 1 >= candidate.args.size() || !isValidWslDistroName(candidate.args[i + 1])) {
                        entryValid = false;
                        reason = QStringLiteral("invalid_wsl_distro_name");
                    } else {
                        candidate.wslDistro = candidate.args[i + 1];
                        candidate.args.removeAt(i + 1);
                        candidate.args.removeAt(i);
                    }
                    break;
                }
            }
        }
        if (entryValid && candidate.displayName.isEmpty()) candidate.displayName = candidate.fallbackTitle();
        if (entryValid && !candidate.isValid()) {
            entryValid = false;
            reason = QStringLiteral("profile_invariant_failed");
        }

        if (!entryValid) {
            emitConfigDiagnostic(
                result.diagnostics,
                QStringLiteral("seam_type=BOUNDARY_FAULT event_name=shell.profiles.config_invalid "
                               "id=%1 reason=%2")
                    .arg(id, reason));
            continue;
        }

        if (existingIdx >= 0) {
            result.mergedProfiles[existingIdx] = std::move(candidate);
        } else {
            result.mergedProfiles.append(std::move(candidate));
        }
    }

    return result;
}

bool saveUserProfilesFile(const QList<ShellProfile> &profiles,
                          const QString &defaultProfileId,
                          const QString &filePath) {
    const QString resolvedPath = filePath.isEmpty() ? defaultProfilesFilePath() : filePath;
    const QFileInfo fi(resolvedPath);
    if (!QDir().mkpath(fi.absolutePath())) {
        return false;
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kProfilesConfigVersion);
    if (!defaultProfileId.trimmed().isEmpty() && !hasInvalidControlChars(defaultProfileId)) {
        root.insert(QStringLiteral("defaultProfile"), defaultProfileId.trimmed());
    }

    QJsonArray arr;
    for (const ShellProfile &p : profiles) {
        if (!p.isValid()) continue;
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), p.id);
        obj.insert(QStringLiteral("name"), p.displayName);
        obj.insert(QStringLiteral("program"), p.program);
        if (!p.args.isEmpty()) {
            QJsonArray argsArr;
            for (const QString &a : p.args) argsArr.append(a);
            obj.insert(QStringLiteral("args"), argsArr);
        }
        if (!p.env.isEmpty()) {
            QJsonObject envObj;
            for (auto it = p.env.constBegin(); it != p.env.constEnd(); ++it) envObj.insert(it.key(), it.value());
            obj.insert(QStringLiteral("env"), envObj);
        }
        if (!p.startingDirectory.isEmpty()) obj.insert(QStringLiteral("startingDirectory"), p.startingDirectory);
        if (!p.wslDistro.isEmpty()) obj.insert(QStringLiteral("wslDistro"), p.wslDistro);
        if (p.hidden) obj.insert(QStringLiteral("hidden"), true);
        arr.append(obj);
    }
    root.insert(QStringLiteral("profiles"), arr);

    QSaveFile out(resolvedPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
#ifndef Q_OS_WIN
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(bytes) != bytes.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

} // namespace GhosttyUnionShell
