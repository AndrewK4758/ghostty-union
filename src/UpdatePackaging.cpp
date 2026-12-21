#include "UpdatePackaging.h"

#ifndef GHOSTTY_UNION_PACKAGED
#define GHOSTTY_UNION_PACKAGED 0
#endif

#ifndef GHOSTTY_UNION_PACKAGE_MANAGER
#define GHOSTTY_UNION_PACKAGE_MANAGER ""
#endif

namespace GhosttyUnionUpdate {

namespace {

[[nodiscard]] QString packageManagerDisplayName(PackageManager pm) {
    switch (pm) {
    case PackageManager::Pacman:
        return QStringLiteral("pacman");
    case PackageManager::Apt:
        return QStringLiteral("apt");
    case PackageManager::Rpm:
        return QStringLiteral("dnf");
    case PackageManager::Homebrew:
        return QStringLiteral("Homebrew");
    case PackageManager::Winget:
        return QStringLiteral("winget");
    case PackageManager::None:
        return QStringLiteral("your OS package manager");
    }
    return QStringLiteral("your OS package manager");
}

} // namespace

bool isPackagedBuild() noexcept {
    return (GHOSTTY_UNION_PACKAGED) != 0;
}

QString packageManagerId() {
    if (!isPackagedBuild()) {
        return {};
    }
    return QStringLiteral(GHOSTTY_UNION_PACKAGE_MANAGER).trimmed();
}

PackageManager parsePackageManager(QStringView id) noexcept {
    const QStringView trimmed = id.trimmed();
    if (trimmed.compare(u"pacman", Qt::CaseInsensitive) == 0) {
        return PackageManager::Pacman;
    }
    if (trimmed.compare(u"apt", Qt::CaseInsensitive) == 0) {
        return PackageManager::Apt;
    }
    if (trimmed.compare(u"rpm", Qt::CaseInsensitive) == 0) {
        return PackageManager::Rpm;
    }
    if (trimmed.compare(u"homebrew", Qt::CaseInsensitive) == 0) {
        return PackageManager::Homebrew;
    }
    if (trimmed.compare(u"winget", Qt::CaseInsensitive) == 0) {
        return PackageManager::Winget;
    }
    return PackageManager::None;
}

QString packageUpgradeCommand(PackageManager pm) {
    switch (pm) {
    case PackageManager::Pacman:
        return QStringLiteral("sudo pacman -Syu ghostty-union");
    case PackageManager::Apt:
        return QStringLiteral("sudo apt update && sudo apt install --only-upgrade ghostty-union");
    case PackageManager::Rpm:
        return QStringLiteral("sudo dnf upgrade --refresh ghostty-union");
    case PackageManager::Homebrew:
        return QStringLiteral("brew upgrade andrewk4758/tap/ghostty-union");
    case PackageManager::Winget:
        return QStringLiteral("winget upgrade --id AndrewK4758.GhosttyUnion -e");
    case PackageManager::None:
        return {};
    }
    return {};
}

QString packagedUpdateDialogBody(PackageManager pm,
                                 const QString &targetTag,
                                 const QString &installedVersion) {
    const QString displayName = packageManagerDisplayName(pm);
    const QString cmd = packageUpgradeCommand(pm);
    if (cmd.isEmpty()) {
        return QStringLiteral(
                   "Ghostty Union %1 is available (installed: v%2). "
                   "This build is managed by %3; please upgrade using your package manager.")
            .arg(targetTag, installedVersion, displayName);
    }
    return QStringLiteral(
               "Ghostty Union %1 is available (installed: v%2). "
               "This build is managed by %3. Upgrade using:\n%4")
        .arg(targetTag, installedVersion, displayName, cmd);
}

} // namespace GhosttyUnionUpdate
