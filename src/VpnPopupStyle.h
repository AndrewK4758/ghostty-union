#pragma once

#include "Theme.h"
#include "VpnTypes.h"

#include <QString>

namespace VpnPopupStyle {

inline QString stateLabelText(VpnProfileState state) {
    switch (state) {
    case VpnProfileState::Connected:
        return QStringLiteral("UP");
    case VpnProfileState::Connecting:
        return QStringLiteral("...");
    case VpnProfileState::Disconnecting:
        return QStringLiteral("STOP");
    case VpnProfileState::Error:
        return QStringLiteral("ERR");
    case VpnProfileState::Disconnected:
        return QStringLiteral("OFF");
    }
    return QStringLiteral("OFF");
}

inline QString stateBadgeStyle(VpnProfileState state) {
    const char *fg = GhosttyUnionTheme::kDimTextHex;
    const char *bg = "rgba(158, 163, 176, 22)";
    const char *bd = "rgba(158, 163, 176, 70)";
    switch (state) {
    case VpnProfileState::Connected:
        fg = GhosttyUnionTheme::kGreenHex;
        bg = "rgba(152, 195, 121, 34)";
        bd = "rgba(152, 195, 121, 130)";
        break;
    case VpnProfileState::Connecting:
    case VpnProfileState::Disconnecting:
        fg = GhosttyUnionTheme::kAmberHex;
        bg = "rgba(255, 152, 0, 34)";
        bd = "rgba(255, 152, 0, 130)";
        break;
    case VpnProfileState::Error:
        fg = GhosttyUnionTheme::kRedOrangeHex;
        bg = "rgba(255, 61, 0, 36)";
        bd = "rgba(255, 61, 0, 145)";
        break;
    case VpnProfileState::Disconnected:
        break;
    }
    return QStringLiteral(
               "QLabel { color: %1; background: %2; border: 1px solid %3;"
               " border-radius: 4px; padding: 1px 6px; font-size: 9.5px; font-weight: 700; }")
        .arg(QString::fromLatin1(fg), QString::fromLatin1(bg), QString::fromLatin1(bd));
}

inline QString popupStyleSheet() {
    return QStringLiteral(
               "QFrame#VpnPopupWidget {"
               "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %1, stop:1 %2);"
               "  border: 1px solid %3;"
               "  border-top: 2px solid %4;"
               "  border-radius: 10px;"
               "}"
               "QFrame#VpnProfileRow {"
               "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %5, stop:1 %6);"
               "  border: 1px solid %7;"
               "  border-radius: 7px;"
               "}"
               "QLabel { color: %8; background: transparent; }"
               "QCheckBox { color: %8; font-size: 12px; font-weight: 600; spacing: 8px; }"
               "QCheckBox::indicator {"
               "  width: 14px; height: 14px; border-radius: 4px;"
               "  border: 1px solid %3; background: %9;"
               "}"
               "QCheckBox::indicator:checked {"
               "  background: %10; border: 1px solid %10;"
               "}"
               "QPushButton {"
               "  color: %8; background: rgba(255, 255, 255, 14);"
               "  border: 1px solid %3; border-radius: 5px;"
               "  padding: 2px 8px; font-size: 10.5px; font-weight: 600;"
               "}"
               "QPushButton:hover { border-color: %4; color: %4; }"
               "QScrollArea { background: transparent; border: none; }"
               "QWidget#VpnListHost { background: transparent; }")
        .arg(QString::fromLatin1(GhosttyUnionTheme::kChromeBarHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeBorderHex),
             QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeCardTopHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeCardBotHex),
             QString::fromLatin1(GhosttyUnionTheme::kDividerHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeTextHex),
             QString::fromLatin1(GhosttyUnionTheme::kChromeDeepHex),
             QString::fromLatin1(GhosttyUnionTheme::kGreenHex));
}

} // namespace VpnPopupStyle
