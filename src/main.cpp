#include "MainWindow.h"
#include "PaneHistory.h"
#include "SessionState.h"
#include "ShellProfile.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QStandardPaths>
#include <QTextStream>
#include <cstdio>
#include <cstring>
#include <optional>
#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <signal.h>
#endif

namespace {

QIcon resolveAppWindowIcon() {
    auto findBundledAppIcon = []() -> QIcon {
        const QDir appDir(QCoreApplication::applicationDirPath());
        for (const QString &fileName : {
                 QStringLiteral("ghostty-union.ico"),
                 QStringLiteral("ghostty-union.png"),
                 QStringLiteral("ghostty-union.svg"),
             }) {
            const QString fullPath = appDir.filePath(fileName);
            if (QFileInfo::exists(fullPath)) {
                const QIcon fileIcon(fullPath);
                if (!fileIcon.isNull()) {
                    return fileIcon;
                }
            }
        }
        return {};
    };

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (const QIcon bundled = findBundledAppIcon(); !bundled.isNull()) {
        return bundled;
    }
#endif

    for (const QString &themeName : {
             QStringLiteral("com.mitchellh.ghostty"),
             QStringLiteral("ghostty-union"),
         }) {
        const QIcon themed = QIcon::fromTheme(themeName);
        if (!themed.isNull()) {
            return themed;
        }
    }

    const QStringList relPaths = {
        QStringLiteral("icons/candy-icons/apps/scalable/com.mitchellh.ghostty.svg"),
        QStringLiteral("icons/hicolor/512x512/apps/com.mitchellh.ghostty.png"),
        QStringLiteral("icons/hicolor/256x256/apps/com.mitchellh.ghostty.png"),
        QStringLiteral("icons/hicolor/128x128/apps/com.mitchellh.ghostty.png"),
        QStringLiteral("icons/hicolor/scalable/apps/ghostty-union.svg"),
    };
    for (const QString &dataDir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation)) {
        for (const QString &rel : relPaths) {
            const QString fullPath = QDir(dataDir).filePath(rel);
            if (QFileInfo::exists(fullPath)) {
                const QIcon fileIcon(fullPath);
                if (!fileIcon.isNull()) {
                    return fileIcon;
                }
            }
        }
    }

#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS)
    if (const QIcon bundled = findBundledAppIcon(); !bundled.isNull()) {
        return bundled;
    }
#endif

    return QIcon::fromTheme(QStringLiteral("utilities-terminal"));
}

} // namespace

int main(int argc, char *argv[]) {
#if defined(Q_OS_WIN)
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#else
    ::signal(SIGPIPE, SIG_IGN);
#endif

    if (argc == 2 && (std::strcmp(argv[1], "--version") == 0 || std::strcmp(argv[1], "-v") == 0)) {
        std::printf("ghostty-union %s\n", GHOSTTY_UNION_VERSION);
        std::fflush(stdout);
        return 0;
    }

    // Set application & desktop identity BEFORE constructing QApplication so Qt6 Wayland
    // binds xdg_toplevel app_id = "ghostty-union" cleanly on the initial surface commit.
    QCoreApplication::setApplicationName(QStringLiteral("ghostty-union"));
    QCoreApplication::setApplicationVersion(QStringLiteral(GHOSTTY_UNION_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("ghostty-union"));
    QGuiApplication::setDesktopFileName(QStringLiteral("ghostty-union"));

    const QApplication app(argc, argv);
    const QIcon appIcon = resolveAppWindowIcon();
    QApplication::setWindowIcon(appIcon);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Union-styled KDE terminal powered by libghostty-vt with mounted system monitor bar"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption cwdOpt(QStringList{QStringLiteral("working-directory"), QStringLiteral("d")},
                              QStringLiteral("Initial working directory"),
                              QStringLiteral("dir"));
    const QCommandLineOption themeOpt(QStringList{QStringLiteral("theme"), QStringLiteral("t")},
                              QStringLiteral("Terminal color theme (solar-forge, ollie)"),
                              QStringLiteral("name"));
    const QCommandLineOption profileOpt(QStringLiteral("profile"),
                              QStringLiteral("Shell profile ID or name to launch (e.g. zsh, pwsh, wsl:Ubuntu)"),
                              QStringLiteral("profile"));
    const QCommandLineOption shellOpt(QStringLiteral("shell"),
                              QStringLiteral("Explicit shell executable or command to launch"),
                              QStringLiteral("command"));
    const QCommandLineOption noRestoreOpt(QStringLiteral("no-restore"),
                              QStringLiteral("Start fresh without restoring the saved session layout"));
    const QCommandLineOption noUpdateCheckOpt(QStringLiteral("no-update-check"),
                              QStringLiteral("Skip the startup check for newer Ghostty Union releases"));
    parser.addOption(cwdOpt);
    parser.addOption(themeOpt);
    parser.addOption(profileOpt);
    parser.addOption(shellOpt);
    parser.addOption(noRestoreOpt);
    parser.addOption(noUpdateCheckOpt);
    parser.process(app);

    // Prune stale (>24h) orphaned history files not present in session.json without
    // touching live unsaved panes belonging to other running Ghostty Union instances.
    GhosttyUnionHistory::pruneHistoryFiles(
        GhosttyUnionSession::savedSessionPaneIds(),
        24LL * 60LL * 60LL);

    std::optional<GhosttyUnionTheme::TerminalThemeId> themeOverride;
    if (parser.isSet(themeOpt)) {
        bool ok = false;
        const auto parsed = GhosttyUnionTheme::parseTerminalThemeId(parser.value(themeOpt), &ok);
        if (ok) {
            themeOverride = parsed;
        } else {
            QTextStream(stderr) << "ghostty-union: unknown theme '" << parser.value(themeOpt)
                                << "' (available: solar-forge, ollie); using default.\n";
        }
    }

    const GhosttyUnionShell::CliProfileResult cliProfile =
        GhosttyUnionShell::resolveCliProfile(
            parser.value(profileOpt),
            parser.value(shellOpt),
            GhosttyUnionShell::discoverProfiles());
    for (const QString &warn : cliProfile.warnings) {
        QTextStream(stderr) << warn << "\n";
    }

    if (!parser.isSet(cwdOpt) && !parser.isSet(noRestoreOpt) && !cliProfile.bypassSessionRestore) {
        if (const auto savedSession = GhosttyUnionSession::loadFromFile(); savedSession && savedSession->isValid()) {
            MainWindow *primaryWin = nullptr;
            for (const GhosttyUnionSession::SessionWindowState &winState : savedSession->windows) {
                auto *win = new MainWindow(winState, nullptr, themeOverride);
                win->setAttribute(Qt::WA_DeleteOnClose);
                win->setWindowIcon(appIcon);
                if (winState.maximized) {
                    win->showMaximized();
                } else {
                    win->show();
                }
                if (!primaryWin) {
                    primaryWin = win;
                }
            }
            if (primaryWin && !parser.isSet(noUpdateCheckOpt)) {
                primaryWin->scheduleStartupUpdateCheck();
            }
            return QApplication::exec();
        }
    }

    MainWindow win(parser.value(cwdOpt), nullptr, themeOverride, cliProfile.profile);
    win.setWindowIcon(appIcon);
    win.show();
    if (!parser.isSet(noUpdateCheckOpt)) {
        win.scheduleStartupUpdateCheck();
    }
    return QApplication::exec();
}
