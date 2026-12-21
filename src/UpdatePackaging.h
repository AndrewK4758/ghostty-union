#pragma once

#include <QString>
#include <QStringView>

namespace GhosttyUnionUpdate {

/**
 * Package manager identities supported for OS-managed Ghostty Union builds.
 * When built with GHOSTTY_UNION_PACKAGED=ON, self-updating is disabled and
 * update dialogs direct users to their native package manager command.
 */
enum class PackageManager {
    None,
    Pacman,
    Apt,
    Rpm,
    Homebrew,
    Winget,
};

[[nodiscard]] bool isPackagedBuild() noexcept;
[[nodiscard]] QString packageManagerId();
[[nodiscard]] PackageManager parsePackageManager(QStringView id) noexcept;
[[nodiscard]] QString packageUpgradeCommand(PackageManager pm);
[[nodiscard]] QString packagedUpdateDialogBody(PackageManager pm,
                                               const QString &targetTag,
                                               const QString &installedVersion);

} // namespace GhosttyUnionUpdate
