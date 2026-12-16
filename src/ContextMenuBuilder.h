#pragma once

#include <functional>

class QMenu;

namespace GhosttyUnionKeybinds {
class KeybindRegistry;
}

namespace GhosttyUnionMenus {

struct SharedMenuCallbacks {
    std::function<void()> onOpenConfig;
    std::function<void()> onReloadConfig;
    std::function<void()> onCopyConfigPath;
    std::function<void()> onOpenHelpGuide;
    std::function<void()> onDockHelpGuide;
    std::function<void()> onCheckForUpdates;
};

QMenu *addConfigSubmenu(QMenu *parentMenu,
                        const GhosttyUnionKeybinds::KeybindRegistry *keybinds,
                        const SharedMenuCallbacks &callbacks);

QMenu *addHelpSubmenu(QMenu *parentMenu,
                      const SharedMenuCallbacks &callbacks);

} // namespace GhosttyUnionMenus
