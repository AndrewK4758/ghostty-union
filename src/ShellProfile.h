#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace GhosttyUnionShell {

enum class TargetOs {
    Linux,
    MacOS,
    Windows,
};

[[nodiscard]] TargetOs currentTargetOs();

enum class ShellKind {
    PosixZsh,
    PosixBash,
    PosixFish,
    PosixSh,
    PowerShell,
    WindowsCmd,
    WindowsWsl,
    Custom,
};

struct ShellProfile {
    QString id;
    QString displayName;
    QString program;
    QStringList args;
    QMap<QString, QString> env;
    QString startingDirectory;
    QString wslDistro;
    ShellKind kind = ShellKind::Custom;
    bool builtIn = true;
    bool hidden = false;

    [[nodiscard]] bool isValid() const;
    [[nodiscard]] QString fallbackTitle() const;

    bool operator==(const ShellProfile &other) const = default;
};

struct LxssDistroRecord {
    QString name;
    bool isDefault = false;
    int state = 1;
};

struct ShellDiscoveryContext {
    TargetOs targetOs = currentTargetOs();
    QString profilesConfigPath;
    QString tomlProfilesConfigPath;
    std::optional<QString> envShellOverride;
    std::optional<QString> tomlDefaultProfileOverride;
    std::optional<QString> defaultProfileSettingOverride;
    std::optional<QList<LxssDistroRecord>> lxssRecordsOverride;
    std::optional<QStringList> posixShellCandidatesOverride;
    std::optional<QString> posixEnvShellOverride;
    bool skipSettingsRead = false;
};

struct ShellCatalog {
    QList<ShellProfile> allProfiles;
    QList<ShellProfile> visibleProfiles;
    QString defaultProfileId;
    QString configDefaultProfileId;
    QStringList diagnostics;
};

struct RestoreProfileResult {
    ShellProfile profile;
    bool usedFallback = false;
    QString diagnostic;
};

struct CliProfileResult {
    std::optional<ShellProfile> profile;
    bool bypassSessionRestore = false;
    QStringList warnings;
};

struct ProfilesMergeResult {
    QList<ShellProfile> mergedProfiles;
    QString configDefaultProfileId;
    QStringList diagnostics;
};

[[nodiscard]] bool hasInvalidControlChars(const QString &value);
[[nodiscard]] bool isValidWslDistroName(const QString &name);
[[nodiscard]] bool extractWslDistroFromArgs(QStringList &args, QString &outDistro);
[[nodiscard]] ShellKind classifyShellExecutable(const QString &programOrName);
[[nodiscard]] QStringList tokenizeShellCommandString(const QString &raw);
[[nodiscard]] ShellProfile profileFromCommandOverride(const QString &shellOverride,
                                                      TargetOs os = currentTargetOs());

[[nodiscard]] QList<ShellProfile> parseLxssDistros(
    const QList<LxssDistroRecord> &records,
    const QString &wslExecutable = QStringLiteral("wsl.exe"));

[[nodiscard]] QList<ShellProfile> parseWslListQuietOutput(
    const QByteArray &rawBytes,
    const QString &wslExecutable = QStringLiteral("wsl.exe"));

[[nodiscard]] QString resolveProfilesFilePath(const QString &tomlProfilesConfigPath = {});
[[nodiscard]] QString defaultProfilesFilePath();
[[nodiscard]] QString loadDefaultProfileId();
void saveDefaultProfileId(const QString &profileId);

[[nodiscard]] ProfilesMergeResult mergeUserProfilesFile(
    const QList<ShellProfile> &builtInProfiles,
    const QString &filePath = {});

[[nodiscard]] bool saveUserProfilesFile(
    const QList<ShellProfile> &profiles,
    const QString &defaultProfileId = {},
    const QString &filePath = {});

[[nodiscard]] ShellCatalog discoverProfiles(const ShellDiscoveryContext &ctx = {});

[[nodiscard]] std::optional<ShellProfile> findProfileByIdOrName(
    const QList<ShellProfile> &profiles,
    const QString &query);

[[nodiscard]] ShellProfile resolveDefaultProfile(
    const ShellCatalog &catalog,
    const std::optional<QString> &envShellOverride = std::nullopt,
    TargetOs os = currentTargetOs());

[[nodiscard]] RestoreProfileResult resolveProfileForRestore(
    const QString &savedProfileId,
    const QString &savedProgram,
    const QStringList &savedArgs,
    const ShellCatalog &catalog,
    const std::optional<QString> &envShellOverride = std::nullopt,
    TargetOs os = currentTargetOs());

[[nodiscard]] CliProfileResult resolveCliProfile(
    const QString &profileArg,
    const QString &shellArg,
    const ShellCatalog &catalog,
    TargetOs os = currentTargetOs());

} // namespace GhosttyUnionShell
