#include "AppConfig.h"
#include "AppConfigWatcher.h"
#include "MainWindow.h"
#include "MobileHandoffController.h"
#include "PaneHistory.h"
#include "SessionState.h"
#include "ShellProfile.h"
#include "SystemTrayController.h"
#include "Theme.h"
#include "VpnManager.h"
#include "WorkspaceRegistry.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QScopeGuard>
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

    QApplication app(argc, argv);
    const QIcon appIcon = resolveAppWindowIcon();
    QApplication::setWindowIcon(appIcon);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Union-styled KDE terminal powered by libghostty-vt with mounted system monitor bar"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption configOpt(QStringLiteral("config"),
                              QStringLiteral("Path to TOML configuration file (default: <AppConfigLocation>/config.toml)"),
                              QStringLiteral("path"));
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
    parser.addOption(configOpt);
    parser.addOption(cwdOpt);
    parser.addOption(themeOpt);
    parser.addOption(profileOpt);
    parser.addOption(shellOpt);
    parser.addOption(noRestoreOpt);
    parser.addOption(noUpdateCheckOpt);
    parser.process(app);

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

    GhosttyUnionConfig::CliConfigOverrides cliOverrides;
    cliOverrides.configPath = parser.value(configOpt).trimmed();
    cliOverrides.themeOverride = themeOverride;
    cliOverrides.noRestore = parser.isSet(noRestoreOpt);
    cliOverrides.noUpdateCheck = parser.isSet(noUpdateCheckOpt);

    const GhosttyUnionConfig::ConfigLoadResult cfgResult =
        GhosttyUnionConfig::loadAppConfig(cliOverrides);

    auto *configWatcher = new GhosttyUnionConfig::AppConfigWatcher(cliOverrides, &app);
    auto *workspaceRegistry = new GhosttyUnionWorkspace::WorkspaceRegistry(QString(), &app);
    auto *handoffController = new GhosttyUnionHandoff::MobileHandoffController({}, {}, {}, false, &app);
    handoffController->applyConfig(cfgResult.config);

    auto makeNewWindow = [&app, &appIcon, &cliOverrides, configWatcher, workspaceRegistry, handoffController]() -> MainWindow * {
        const auto liveCfg = configWatcher->lastKnownGood()
                                 ? configWatcher->lastKnownGood()
                                 : GhosttyUnionConfig::AppConfig::defaults();
        auto *win = new MainWindow(QDir::homePath(), nullptr, cliOverrides.themeOverride,
                                   std::nullopt, liveCfg, cliOverrides, {},
                                   configWatcher, workspaceRegistry, handoffController);
        win->setAttribute(Qt::WA_DeleteOnClose);
        win->setWindowIcon(appIcon);
        win->show();
        return win;
    };
    auto *vpnManager = new VpnManager(&app);
    auto *trayController = new SystemTrayController(
        cfgResult.config, configWatcher, workspaceRegistry, handoffController,
        makeNewWindow, std::nullopt, detectTrayDesktopEnv(), &app);
    trayController->setVpnManager(vpnManager);
    MainWindow::setGlobalTrayController(trayController);
    const auto clearTrayGuard = qScopeGuard([]() {
        MainWindow::setGlobalTrayController(nullptr);
    });

    configWatcher->configure(cfgResult.resolvedPath,
                             cfgResult.config->config.autoReload,
                             cfgResult.contentSha256,
                             cfgResult.config);
    QObject::connect(configWatcher, &GhosttyUnionConfig::AppConfigWatcher::autoReloadTriggered,
                     &app, [configWatcher, trayController](const GhosttyUnionConfig::ConfigLoadResult &res, uint64_t epoch) {
                         const QList<MainWindow *> wins = MainWindow::openWindows();
                         if (res.fatalError) {
                             for (MainWindow *mw : wins) {
                                 if (mw) {
                                     mw->showConfigDiagnostics(res.diagnostics);
                                 }
                             }
                             QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                                                 << " outcome=retained_lkg epoch=" << epoch
                                                 << " windows=" << wins.size()
                                                 << " diagnostics=" << res.diagnostics.size() << "\n";
                             return;
                         }
                         configWatcher->configure(res.resolvedPath,
                                                  res.config->config.autoReload,
                                                  res.contentSha256,
                                                  res.config);
                         trayController->applyConfig(res.config);
                         for (MainWindow *mw : wins) {
                             if (mw) {
                                 mw->applyConfig(res.config, res.diagnostics);
                             }
                         }
                         QTextStream(stderr) << "ghostty-union: seam_type=DELTA_AUDIT_GAP event_name=config.reload.propagated"
                                             << " outcome=applied epoch=" << epoch
                                             << " windows=" << wins.size()
                                             << " diagnostics=" << res.diagnostics.size() << "\n";
                     });

    // Prune stale orphaned history files not present in session.json without
    // touching live unsaved panes belonging to other running Ghostty Union instances.
    if (!handoffController->shouldSkipStartupHistoryPrune()) {
        const qint64 retentionSec =
            static_cast<qint64>(cfgResult.config->session.paneHistoryRetentionHours) * 3600LL;
        GhosttyUnionHistory::pruneHistoryFiles(
            GhosttyUnionSession::savedSessionPaneIds(),
            retentionSec);
    }

    const GhosttyUnionShell::CliProfileResult cliProfile =
        GhosttyUnionShell::resolveCliProfile(
            parser.value(profileOpt),
            parser.value(shellOpt),
            GhosttyUnionShell::discoverProfiles(
                GhosttyUnionConfig::buildShellDiscoveryContext(*cfgResult.config)));
    for (const QString &warn : cliProfile.warnings) {
        QTextStream(stderr) << warn << "\n";
    }

    if (!parser.isSet(cwdOpt) && cfgResult.config->session.autoRestore && !cliProfile.bypassSessionRestore) {
        if (const auto savedSession = GhosttyUnionSession::loadFromFile(); savedSession && savedSession->isValid()) {
            MainWindow *primaryWin = nullptr;
            for (const GhosttyUnionSession::SessionWindowState &winState : savedSession->windows) {
                auto *win = new MainWindow(winState, nullptr, themeOverride,
                                           cfgResult.config, cliOverrides, cfgResult.diagnostics,
                                           configWatcher, workspaceRegistry, handoffController);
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
            if (primaryWin && cfgResult.config->updates.checkOnStartup) {
                primaryWin->scheduleStartupUpdateCheck();
            }
            return QApplication::exec();
        }
    }

    auto *win = new MainWindow(parser.value(cwdOpt), nullptr, themeOverride, cliProfile.profile,
                               cfgResult.config, cliOverrides, cfgResult.diagnostics, configWatcher,
                               workspaceRegistry, handoffController);
    win->setAttribute(Qt::WA_DeleteOnClose);
    win->setWindowIcon(appIcon);
    win->show();
    if (cfgResult.config->updates.checkOnStartup) {
        win->scheduleStartupUpdateCheck();
    }
    return QApplication::exec();
}
