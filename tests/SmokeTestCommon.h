#pragma once

#include "TestShellIsolation.h"

#include <Qt>
#include <memory>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

namespace GhosttyUnionTest {

#if defined(Q_OS_WIN)
inline constexpr int kLiveShellTimeoutMs = 8000;
#else
inline constexpr int kLiveShellTimeoutMs = 5000;
#endif

#if defined(Q_OS_MACOS)
inline constexpr Qt::KeyboardModifiers kPhysicalCtrlMod = Qt::MetaModifier;
inline constexpr Qt::KeyboardModifiers kNewTabShortcutMods = Qt::ControlModifier;
inline constexpr Qt::KeyboardModifiers kCloseTabShortcutMods = Qt::ControlModifier;
#else
inline constexpr Qt::KeyboardModifiers kPhysicalCtrlMod = Qt::ControlModifier;
inline constexpr Qt::KeyboardModifiers kNewTabShortcutMods = Qt::ControlModifier | Qt::ShiftModifier;
inline constexpr Qt::KeyboardModifiers kCloseTabShortcutMods = Qt::ControlModifier | Qt::ShiftModifier;
#endif

inline bool initSmokeTestIsolation(std::unique_ptr<ShellTestIsolation> &iso) {
    iso = std::make_unique<ShellTestIsolation>();
    if (!iso->activate()) {
        return false;
    }
#if defined(Q_OS_WIN)
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    return true;
}

inline void cleanupSmokeTestIsolation(std::unique_ptr<ShellTestIsolation> &iso) {
    if (iso) {
        iso->restore();
        iso.reset();
    }
}

} // namespace GhosttyUnionTest
