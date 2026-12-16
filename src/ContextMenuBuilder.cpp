#include "ContextMenuBuilder.h"

#include "KeybindRegistry.h"
#include "Theme.h"

#include <QAction>
#include <QColor>
#include <QMenu>

namespace GhosttyUnionMenus {

namespace {

QString formatLabel(const GhosttyUnionKeybinds::KeybindRegistry *keybinds,
                    const QString &base,
                    GhosttyUnionKeybinds::ActionId action) {
    return keybinds ? keybinds->formatMenuLabel(base, action) : base;
}

void wireCallback(QAction *action, QMenu *context, std::function<void()> fn) {
    if (!action || !context || !fn) {
        return;
    }
    QObject::connect(action, &QAction::triggered, context, [cb = std::move(fn)]() { cb(); });
}

} // namespace

QMenu *addConfigSubmenu(QMenu *parentMenu,
                        const GhosttyUnionKeybinds::KeybindRegistry *keybinds,
                        const SharedMenuCallbacks &callbacks) {
    if (!parentMenu) {
        return nullptr;
    }
    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);
    const QColor cyanCol(GhosttyUnionTheme::kCyanHex);

    QMenu *configMenu = parentMenu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Config, goldCol),
        QStringLiteral("Config"));
    configMenu->setObjectName(QStringLiteral("configSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(configMenu);

    QAction *openAct = configMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::OpenLink, goldCol),
        formatLabel(keybinds, QStringLiteral("Open Config\u2026"), GhosttyUnionKeybinds::ActionId::OpenConfig));
    wireCallback(openAct, configMenu, callbacks.onOpenConfig);

    QAction *reloadAct = configMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, amberCol),
        formatLabel(keybinds, QStringLiteral("Reload Config"), GhosttyUnionKeybinds::ActionId::ReloadConfig));
    wireCallback(reloadAct, configMenu, callbacks.onReloadConfig);

    QAction *copyPathAct = configMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Copy, cyanCol),
        QStringLiteral("Copy Config Path"));
    wireCallback(copyPathAct, configMenu, callbacks.onCopyConfigPath);

    return configMenu;
}

QMenu *addHelpSubmenu(QMenu *parentMenu, const SharedMenuCallbacks &callbacks) {
    if (!parentMenu) {
        return nullptr;
    }
    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);
    const QColor cyanCol(GhosttyUnionTheme::kCyanHex);

    QMenu *helpMenu = parentMenu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Help, cyanCol),
        QStringLiteral("Help"));
    helpMenu->setObjectName(QStringLiteral("helpSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(helpMenu);

    QAction *guideAct = helpMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Help, goldCol),
        QStringLiteral("Config & Keymap Guide\u2026"));
    wireCallback(guideAct, helpMenu, callbacks.onOpenHelpGuide);

    QAction *dockAct = helpMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::DockPane, amberCol),
        QStringLiteral("Dock Guide as Side Pane"));
    wireCallback(dockAct, helpMenu, callbacks.onDockHelpGuide);

    helpMenu->addSeparator();

    QAction *updatesAct = helpMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Update, cyanCol),
        QStringLiteral("Check for Updates\u2026"));
    wireCallback(updatesAct, helpMenu, callbacks.onCheckForUpdates);

    return helpMenu;
}

} // namespace GhosttyUnionMenus
