#include "KeyMap.h"
#include "MainWindow.h"
#include "SmokeTestCommon.h"
#include "TerminalLink.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"

#include <QApplication> // IWYU pragma: keep
#include <QBuffer>
#include <QClipboard>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QKeyEvent> // IWYU pragma: keep
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <QUrl>
#include <algorithm>
#include <memory>
#include <vector>
#include <ghostty/vt.h>

#ifdef __linux__
#include <linux/input-event-codes.h>
#endif

namespace {

using GhosttyUnionTest::kLiveShellTimeoutMs;
using GhosttyUnionTest::kPhysicalCtrlMod;
using GhosttyUnionTest::kNewTabShortcutMods;
using GhosttyUnionTest::kCloseTabShortcutMods;

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

class TerminalWidgetSmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        QVERIFY(GhosttyUnionTest::initSmokeTestIsolation(g_shellIsolation));
    }

    [[maybe_unused]] static void cleanupTestCase() {
        GhosttyUnionTest::cleanupSmokeTestIsolation(g_shellIsolation);
    }

    [[maybe_unused]] static void testKeyEncoderSequences() {
        GhosttyKeyEncoder enc = nullptr;
        GhosttyKeyEvent ev = nullptr;
        QCOMPARE(ghostty_key_encoder_new(nullptr, &enc), GHOSTTY_SUCCESS);
        QCOMPARE(ghostty_key_event_new(nullptr, &ev), GHOSTTY_SUCCESS);

        auto encodeEvent = [&](GhosttyKittyKeyFlags kittyFlags,
                               const QKeyEvent &qev,
                               GhosttyKeyAction action = GHOSTTY_KEY_ACTION_PRESS) -> QByteArray {
            constexpr bool altEsc = true;
            constexpr GhosttyOptionAsAlt optAsAlt = GHOSTTY_OPTION_AS_ALT_TRUE;
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_ALT_ESC_PREFIX, &altEsc);
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_MACOS_OPTION_AS_ALT, &optAsAlt);
            ghostty_key_encoder_set(enc, GHOSTTY_KEY_ENCODER_OPT_KITTY_FLAGS, &kittyFlags);

            QByteArray utf8Storage;
            GhosttyUnionKeyMap::populateGhosttyKeyEvent(
                ev, &qev, action, utf8Storage, GhosttyUnionShell::TargetOs::Linux);

            uint8_t buf[128];
            size_t len = 0;
            if (ghostty_key_encoder_encode(enc, ev, buf, sizeof(buf), &len) != GHOSTTY_SUCCESS) {
                return QByteArrayLiteral("<ENCODE_ERROR>");
            }
            return {reinterpret_cast<const char *>(buf), static_cast<qsizetype>(len)};
        };

        auto encodeQt = [&](GhosttyKittyKeyFlags kittyFlags,
                            int qtKey,
                            Qt::KeyboardModifiers mods,
                            const QString &text,
                            quint32 nativeScanCode = 0,
                            quint32 nativeVirtualKey = 0,
                            quint32 nativeModifiers = 0) -> QByteArray {
            const QKeyEvent qev(QEvent::KeyPress, qtKey, mods,
                                nativeScanCode, nativeVirtualKey, nativeModifiers, text);
            return encodeEvent(kittyFlags, qev);
        };

        constexpr GhosttyKittyKeyFlags kfLegacy = GHOSTTY_KITTY_KEY_DISABLED;
        constexpr GhosttyKittyKeyFlags kfDisambiguate = GHOSTTY_KITTY_KEY_DISAMBIGUATE;
        constexpr GhosttyKittyKeyFlags kfAlt = GHOSTTY_KITTY_KEY_DISAMBIGUATE | GHOSTTY_KITTY_KEY_REPORT_ALTERNATES;
        constexpr GhosttyKittyKeyFlags kfAll = GHOSTTY_KITTY_KEY_ALL;

        // Basic keys & legacy compatibility
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::NoModifier, QStringLiteral("a")), QByteArray("a"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_C, Qt::ControlModifier, QStringLiteral("\x03")), QByteArray("\x03"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArray("\r"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Up, Qt::NoModifier, QString()), QByteArray("\x1b[A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Backtab, Qt::ShiftModifier, QString()), QByteArray("\x1b[Z"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Backspace, Qt::NoModifier, QStringLiteral("\x7f")), QByteArray("\x7f"));

        // Shift+uppercase letters across legacy and Kitty keyboard protocol flags
        for (const GhosttyKittyKeyFlags kf : {kfLegacy, kfDisambiguate, kfAlt}) {
            QCOMPARE(encodeQt(kf, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A")), QByteArray("A"));
            QCOMPARE(encodeQt(kf, Qt::Key_Z, Qt::ShiftModifier, QStringLiteral("Z")), QByteArray("Z"));
        }
        QCOMPARE(encodeQt(kfAll, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("A")),
                 QByteArray("\x1b[97:65;2;65u"));

        // Shifted digits & punctuation (regression for unshiftedCodepoint + consumed Shift)
        for (const GhosttyKittyKeyFlags kf : {kfLegacy, kfDisambiguate, kfAlt}) {
            QCOMPARE(encodeQt(kf, Qt::Key_Exclam, Qt::ShiftModifier, QStringLiteral("!")), QByteArray("!"));
            QCOMPARE(encodeQt(kf, Qt::Key_Underscore, Qt::ShiftModifier, QStringLiteral("_")), QByteArray("_"));
            QCOMPARE(encodeQt(kf, Qt::Key_Question, Qt::ShiftModifier, QStringLiteral("?")), QByteArray("?"));
            QCOMPARE(encodeQt(kf, Qt::Key_AsciiTilde, Qt::ShiftModifier, QStringLiteral("~")), QByteArray("~"));
        }
        QCOMPARE(encodeQt(kfAll, Qt::Key_Exclam, Qt::ShiftModifier, QStringLiteral("!")),
                 QByteArray("\x1b[49:33;2;33u"));

        // CapsLock & CapsLock+Shift (XKB Lock bit 0x02)
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::NoModifier, QStringLiteral("A"), 0, 0, 0x02u), QByteArray("A"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::NoModifier, QStringLiteral("A"), 0, 0, 0x02u), QByteArray("A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("a"), 0, 0, 0x02u), QByteArray("a"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::ShiftModifier, QStringLiteral("a"), 0, 0, 0x02u), QByteArray("a"));

        // Shift+Space / Shift+Tab / Shift+Return
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Space, Qt::ShiftModifier, QStringLiteral(" ")), QByteArray(" "));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Space, Qt::ShiftModifier, QStringLiteral(" ")), QByteArray("\x1b[32;2u"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Backtab, Qt::ShiftModifier, QString()), QByteArray("\x1b[9;2u"));
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_Return, Qt::ShiftModifier, QStringLiteral("\r")), QByteArray("\x1b[13;2u"));

        // Ctrl+Shift, Ctrl+Space, Alt+Shift, Super
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_AsciiCircum, Qt::ControlModifier | Qt::ShiftModifier, QStringLiteral("\x1e")),
                 QByteArray("\x1e"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Underscore, Qt::ControlModifier | Qt::ShiftModifier, QStringLiteral("\x1f")),
                 QByteArray("\x1f"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Space, Qt::ControlModifier, QString()), QByteArray("\x00", 1));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::AltModifier, QString()), QByteArray("\x1b" "a"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::AltModifier | Qt::ShiftModifier, QStringLiteral("A")),
                 QByteArray("\x1b" "A"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Greater, Qt::AltModifier | Qt::ShiftModifier, QStringLiteral(">")),
                 QByteArray("\x1b>"));
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_A, Qt::MetaModifier, QStringLiteral("a")), QByteArray());
        QCOMPARE(encodeQt(kfDisambiguate, Qt::Key_A, Qt::MetaModifier, QStringLiteral("a")), QByteArray("\x1b[97;9u"));

        // Keypad mapping: NumLock ON vs NumLock OFF (even when evdev scancode is KEY_KP7)
#ifdef __linux__
        constexpr quint32 kp7Scan = KEY_KP7 + 8;
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_7, kp7Scan, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_7);
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_7, Qt::KeypadModifier, QStringLiteral("7"), kp7Scan, 0, 0x10u),
                 QByteArray("7"));
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Home, kp7Scan, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_HOME);
        QCOMPARE(encodeQt(kfLegacy, Qt::Key_Home, Qt::KeypadModifier, QString(), kp7Scan, 0, 0),
                 QByteArray("\x1b[H"));

        // Linux XKB/evdev scancodes (modifiers, international, F13-F24, system, media, clipboard)
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Shift, KEY_LEFTSHIFT + 8), GHOSTTY_KEY_SHIFT_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Shift, KEY_RIGHTSHIFT + 8), GHOSTTY_KEY_SHIFT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, KEY_LEFTCTRL + 8), GHOSTTY_KEY_CONTROL_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Control, KEY_RIGHTCTRL + 8), GHOSTTY_KEY_CONTROL_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Alt, KEY_LEFTALT + 8), GHOSTTY_KEY_ALT_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Alt, KEY_RIGHTALT + 8), GHOSTTY_KEY_ALT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Meta, KEY_LEFTMETA + 8), GHOSTTY_KEY_META_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Meta, KEY_RIGHTMETA + 8), GHOSTTY_KEY_META_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Less, KEY_102ND + 8), GHOSTTY_KEY_INTL_BACKSLASH);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F13, KEY_F13 + 8), GHOSTTY_KEY_F13);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F24, KEY_F24 + 8), GHOSTTY_KEY_F24);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Print, KEY_SYSRQ + 8), GHOSTTY_KEY_PRINT_SCREEN);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_ScrollLock, KEY_SCROLLLOCK + 8), GHOSTTY_KEY_SCROLL_LOCK);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Pause, KEY_PAUSE + 8), GHOSTTY_KEY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_VolumeUp, KEY_VOLUMEUP + 8), GHOSTTY_KEY_AUDIO_VOLUME_UP);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Copy, KEY_COPY + 8), GHOSTTY_KEY_COPY);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Paste, KEY_PASTE + 8), GHOSTTY_KEY_PASTE);
#endif
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Enter, 0), GHOSTTY_KEY_NUMPAD_ENTER);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Plus, 0, Qt::KeypadModifier), GHOSTTY_KEY_NUMPAD_ADD);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F13, 0), GHOSTTY_KEY_F13);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_F25, 0), GHOSTTY_KEY_F25);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Print, 0), GHOSTTY_KEY_PRINT_SCREEN);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_ScrollLock, 0), GHOSTTY_KEY_SCROLL_LOCK);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Pause, 0), GHOSTTY_KEY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Help, 0), GHOSTTY_KEY_HELP);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_AltGr, 0), GHOSTTY_KEY_ALT_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Super_L, 0, Qt::NoModifier, 0,
                                              GhosttyUnionShell::TargetOs::Linux),
                 GHOSTTY_KEY_META_LEFT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Super_R, 0, Qt::NoModifier, 0,
                                              GhosttyUnionShell::TargetOs::Linux),
                 GHOSTTY_KEY_META_RIGHT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_MediaPlay, 0), GHOSTTY_KEY_MEDIA_PLAY_PAUSE);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Copy, 0), GHOSTTY_KEY_COPY);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Cut, 0), GHOSTTY_KEY_CUT);
        QCOMPARE(GhosttyUnionKeyMap::mapQtKey(Qt::Key_Paste, 0), GHOSTTY_KEY_PASTE);

        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_SHIFT_LEFT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_SHIFT_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_CONTROL_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_ALT_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_META_RIGHT));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_CAPS_LOCK));
        QVERIFY(GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_NUM_LOCK));
        QVERIFY(!GhosttyUnionKeyMap::isModifierKey(GHOSTTY_KEY_A));

        ghostty_key_event_free(ev);
        ghostty_key_encoder_free(enc);
    }

    [[maybe_unused]] static void testP10kPromptSpacingAndGlyphs() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(900, 260);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        QVERIFY(cw >= 4);
        QVERIFY(ch >= 8);

        // Construct a representative p10k multiline prompt matching ~/.p10k.zsh (cols 0..41 on row 0)
        const QString vtSeq =
            QStringLiteral("\x1b[38;2;118;131;144m\u256D\u2500"
                           "\x1b[38;2;33;136;255m\u2591\u2592\u2593"
                           "\x1b[48;2;33;136;255;38;2;255;255;255m \uF303 "
                           "\x1b[38;2;33;136;255;48;2;48;54;61m\uE0B0"
                           "\x1b[38;2;230;237;243;48;2;48;54;61m \uF489 ghostty-union "
                           "\x1b[38;2;48;54;61;49m\uE0B0"
                           "\x1b[38;2;118;131;144m\u2500\u2500\u2500\u2500\u2500\u2500"
                           "\x1b[38;2;48;54;61m\uE0B2"
                           "\x1b[48;2;48;54;61;38;2;88;166;255m \U000F10FE "
                           "\x1b[49;38;2;48;54;61m\u2593\u2592\u2591"
                           "\x1b[38;2;118;131;144m\u2500\u256E\r\n"
                           "\x1b[0;38;2;118;131;144m\u2570\u2500\x1b[0m \x1b[38;2;63;185;80m\u276F\x1b[0m ");
        term.feedVtBytes(vtSeq.toUtf8());

        const QString snap = term.plainTextSnapshot();
        QVERIFY(snap.contains(QStringLiteral("ghostty-union")));
        QVERIFY(snap.contains(QStringLiteral("\uF303")));
        QVERIFY(snap.contains(QStringLiteral("\U000F10FE")));
        QVERIFY(snap.contains(QStringLiteral("\u256D\u2500")));
        QVERIFY(snap.contains(QStringLiteral("\u2570\u2500")));

        const QImage img = term.grab().toImage();
        const qreal imgDpr = img.devicePixelRatio();
        QVERIFY(!img.isNull());

        auto colorDist = [](const QColor &a, const QColor &b) {
            return std::abs(a.red() - b.red()) +
                   std::abs(a.green() - b.green()) +
                   std::abs(a.blue() - b.blue());
        };

        auto cellMaxDistFromBg = [&](int col, int row, const QColor &bgCol, int insetX, int insetY) {
            const int xStart = std::max(0, static_cast<int>(std::ceil((pad.x() + col * cw + insetX) * imgDpr)));
            const int xEnd = std::min(img.width(), static_cast<int>(std::floor((pad.x() + (col + 1) * cw - insetX) * imgDpr)));
            const int yStart = std::max(0, static_cast<int>(std::ceil((pad.y() + row * ch + insetY) * imgDpr)));
            const int yEnd = std::min(img.height(), static_cast<int>(std::floor((pad.y() + (row + 1) * ch - insetY) * imgDpr)));
            int maxDist = 0;
            for (int y = yStart; y < yEnd; ++y) {
                for (int x = xStart; x < xEnd; ++x) {
                    maxDist = std::max(maxDist, colorDist(img.pixelColor(x, y), bgCol));
                }
            }
            return maxDist;
        };

        constexpr QColor seg1Bg(0x21, 0x88, 0xff);
        constexpr QColor seg2Bg(0x30, 0x36, 0x3d);

        // Icon cells (col 6 = U+F303, col 10 = U+F489, col 35 = U+F10FE) must render visible fg ink
        QVERIFY2(cellMaxDistFromBg(6, 0, seg1Bg, 0, 0) > 80, "U+F303 icon did not render visible ink");
        QVERIFY2(cellMaxDistFromBg(10, 0, seg2Bg, 0, 0) > 80, "U+F489 icon did not render visible ink");
        QVERIFY2(cellMaxDistFromBg(35, 0, seg2Bg, 0, 0) > 40, "U+F10FE Supplementary PUA-A icon did not render visible ink");

        // Adjacent right space cells (col 7, col 11, col 36) must stay pure segment background (zero overflow)
        QVERIFY2(cellMaxDistFromBg(7, 0, seg1Bg, 1, 1) <= 4, "U+F303 overflowed into right space padding cell");
        QVERIFY2(cellMaxDistFromBg(11, 0, seg2Bg, 1, 1) <= 4, "U+F489 overflowed into right space padding cell");
        QVERIFY2(cellMaxDistFromBg(36, 0, seg2Bg, 1, 1) <= 4, "U+F10FE overflowed into right space padding cell");

        // Horizontal box-drawing filler dashes (cols 28..30, U+2500) must connect with zero gaps
        constexpr QColor gapLineCol(118, 131, 144);
        const int gx0 = static_cast<int>(std::round((pad.x() + 28 * cw) * imgDpr));
        const int gx1 = static_cast<int>(std::round((pad.x() + 31 * cw) * imgDpr));
        const int gy0 = static_cast<int>(std::floor(pad.y() * imgDpr));
        const int gy1 = static_cast<int>(std::ceil((pad.y() + ch) * imgDpr));
        for (int x = gx0; x < gx1; ++x) {
            bool hasLinePx = false;
            for (int y = gy0; y < gy1; ++y) {
                if (colorDist(img.pixelColor(x, y), gapLineCol) <= 20) {
                    hasLinePx = true;
                    break;
                }
            }
            QVERIFY2(hasLinePx, qPrintable(QStringLiteral("Horizontal gap discontinuity at x=%1").arg(x)));
        }

        // Powerline E0B0 left edge (col 8) and E0B2 right edge (col 33) must be flush top-to-bottom
        const int plRightX = static_cast<int>(std::round((pad.x() + 8 * cw) * imgDpr));
        const int plLeftEdgeX = static_cast<int>(std::round((pad.x() + 34 * cw) * imgDpr)) - 1;
        const int pyMin = static_cast<int>(std::ceil((pad.y() + 2) * imgDpr));
        const int pyMax = static_cast<int>(std::floor((pad.y() + ch - 2) * imgDpr));
        for (int y = pyMin; y < pyMax; ++y) {
            QVERIFY2(colorDist(img.pixelColor(plRightX, y), seg1Bg) <= 12,
                     qPrintable(QStringLiteral("Powerline E0B0 left seam at y=%1").arg(y)));
            QVERIFY2(colorDist(img.pixelColor(plLeftEdgeX, y), seg2Bg) <= 12,
                     qPrintable(QStringLiteral("Powerline E0B2 right seam at y=%1").arg(y)));
        }

        // Shade block ▓ (col 37, U+2593) must fill full row height without vertical step against col 36
        const QColor termBg = img.pixelColor(0, 0);
        const double midCellX = static_cast<double>(pad.x() + 37 * cw) + static_cast<double>(cw) * 0.5;
        const int shadeMidX = static_cast<int>(std::round(midCellX * imgDpr));
        const int topRowY = static_cast<int>(std::floor(pad.y() * imgDpr));
        const int botRowY = static_cast<int>(std::ceil((pad.y() + ch) * imgDpr)) - 1;
        QVERIFY2(colorDist(img.pixelColor(shadeMidX, topRowY), termBg) > 8, "Shade U+2593 stepped down from row top");
        QVERIFY2(colorDist(img.pixelColor(shadeMidX, botRowY), termBg) > 8, "Shade U+2593 clipped above row bottom");
    }

    [[maybe_unused]] static void testTerminalScrollbarMouseDragAndClick() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(640, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QVERIFY(term.scrollbarState().total <= term.scrollbarState().len);

        QByteArray lines;
        for (int i = 0; i < 200; ++i) {
            lines.append(QStringLiteral("Line %1\r\n").arg(i, 3, 10, QLatin1Char('0')).toUtf8());
        }
        term.feedVtBytes(lines);

        const auto sbInit = term.scrollbarState();
        QVERIFY(sbInit.total > sbInit.len);
        const uint64_t maxOffset = sbInit.total - sbInit.len;
        QCOMPARE(sbInit.offset, maxOffset);
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 199")));

        // Track click near top jumps viewport to the top of scrollback
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(term.width() - 6, 8));
        QCOMPARE(term.scrollbarState().offset, uint64_t{0});
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 000")));

        // Drag thumb smoothly from top -> middle -> bottom (including horizontal drift outside gutter)
        const QPoint pressPt(term.width() - 6, 10);
        QTest::mousePress(&term, Qt::LeftButton, Qt::NoModifier, pressPt);

        const QPointF midLocal(static_cast<qreal>(term.width() - 6), static_cast<qreal>(term.height()) * 0.5);
        QMouseEvent midMove(QEvent::MouseMove, midLocal,
                            term.mapToGlobal(midLocal.toPoint()),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &midMove);
        const uint64_t midOffset = term.scrollbarState().offset;
        QVERIFY(midOffset > 0);
        QVERIFY(midOffset < maxOffset);

        const QPointF botLocal(static_cast<qreal>(term.width() - 100), static_cast<qreal>(term.height() - 4));
        QMouseEvent botMove(QEvent::MouseMove, botLocal,
                            term.mapToGlobal(botLocal.toPoint()),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &botMove);
        QCOMPARE(term.scrollbarState().offset, maxOffset);
        QVERIFY(term.plainTextSnapshot().contains(QStringLiteral("Line 199")));

        QTest::mouseRelease(&term, Qt::LeftButton, Qt::NoModifier, botLocal.toPoint());
        QVERIFY(!term.grab().toImage().isNull());

        // Scrollbar gutter keeps priority over PTY mouse tracking modes
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h"));
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(term.width() - 6, 8));
        QCOMPARE(term.scrollbarState().offset, uint64_t{0});
    }

    [[maybe_unused]] static void testOsc7AndKittyPwdTracking() {
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://arch_laptop/home/ak/projects%20dir"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/home/ak/projects dir"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("kitty-shell-cwd://arch_laptop/home/ak/100%20literal"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/home/ak/100%20literal"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file:///tmp"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/tmp"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("/var/tmp"),
                     QStringLiteral("arch_laptop")),
                 QStringLiteral("/var/tmp"));
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://prod_box/etc/hosts"),
                     QStringLiteral("arch_laptop")),
                 QString());
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://winbox/C:/Users/demo/proj"),
                     QStringLiteral("winbox")),
                 QStringLiteral("C:/Users/demo/proj"));

        TerminalWidget term(QStringLiteral("/"), nullptr, /*startShell=*/false);
        const QString host = QSysInfo::machineHostName();
        QVERIFY(!host.isEmpty());

        term.feedVtBytes(QStringLiteral("\x1b]7;file://%1/tmp\x1b\\").arg(host).toUtf8());
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/tmp"));

        term.feedVtBytes(QStringLiteral("\x1b]7;kitty-shell-cwd://%1/var/tmp\x07").arg(host).toUtf8());
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/var/tmp"));

        term.feedVtBytes(QByteArrayLiteral("\x1b]7;file://untrusted_remote_host/etc\x07"));
        QCOMPARE(term.currentWorkingDirectory(), QStringLiteral("/var/tmp"));
    }

    [[maybe_unused]] static void testCtrlHoverAndCtrlClickLinksAndFiles() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QVERIFY(QDir().mkpath(tmpDir.filePath(QStringLiteral("src"))));
        {
            QFile f1(tmpDir.filePath(QStringLiteral("CMakeLists.txt")));
            QVERIFY(f1.open(QIODevice::WriteOnly));
            f1.write("cmake_minimum_required(VERSION 3.24)\n");
        }
        {
            QFile f2(tmpDir.filePath(QStringLiteral("src/Widget.cpp")));
            QVERIFY(f2.open(QIODevice::WriteOnly));
            f2.write("int widget() { return 0; }\n");
        }

        const QString canonicalRoot = QFileInfo(tmpDir.path()).canonicalFilePath();
        TerminalWidget term(canonicalRoot, nullptr, /*startShell=*/false);
        term.resize(760, 360);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        const int cols = std::max(20, (term.width() - 6 - 12) / cw);
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        const QString host = QSysInfo::machineHostName();
        const QString canonicalWidget = QFileInfo(tmpDir.filePath(QStringLiteral("src/Widget.cpp"))).canonicalFilePath();
        const QString canonicalCmake = QFileInfo(tmpDir.filePath(QStringLiteral("CMakeLists.txt"))).canonicalFilePath();

        // Row 0: OSC 8 link
        // Row 1..2: soft-wrapped https:// URL
        // Row 3: src/Widget.cpp:128:9: error:
        // Row 4: ./CMakeLists.txt:15
        // Row 5: CMakeLists.txt
        // Row 6: origin/develop (non-existent, must not match)
        const int wrapSlugLen = std::max(20, cols - 10);
        const QString longUrl = QStringLiteral("https://example.com/") + QString(wrapSlugLen, QLatin1Char('a'));
        auto toFileUriPath = [](const QString &p) -> QString {
            return p.startsWith(QLatin1Char('/')) ? p : (QLatin1Char('/') + p);
        };
        QByteArray vt;
        vt.append(QStringLiteral("\x1b]7;file://%1%2\x1b\\").arg(host, toFileUriPath(canonicalRoot)).toUtf8());
        vt.append(QStringLiteral("\x1b]8;;file://%1%2#L42\x1b\\Widget\x1b]8;;\x1b\\\r\n")
                      .arg(host, toFileUriPath(canonicalWidget)).toUtf8());
        vt.append(longUrl.toUtf8());
        vt.append("\r\n");
        vt.append("src/Widget.cpp:128:9: error:\r\n");
        vt.append("./CMakeLists.txt:15\r\n");
        vt.append("CMakeLists.txt\r\n");
        vt.append("origin/develop\r\n");
        term.feedVtBytes(vt);

        QList<GhosttyUnionLink::ResolvedLink> openedLinks;
        term.setLinkOpenHandlerForTesting([&](const GhosttyUnionLink::ResolvedLink &lnk) {
            openedLinks.push_back(lnk);
            return true;
        });

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        auto sendMove = [&](const QPoint &pt, Qt::KeyboardModifiers mods) {
            QMouseEvent ev(QEvent::MouseMove, QPointF(pt), QPointF(term.mapToGlobal(pt)),
                           Qt::NoButton, Qt::NoButton, mods);
            QCoreApplication::sendEvent(&term, &ev);
        };

        // 1. Hover OSC 8 on row 0
        sendMove(cellCenter(2, 0), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QVERIFY(term.hoveredLink().isOsc8);
        QVERIFY(term.hoveredLink().isLocalFile);
        QCOMPARE(term.hoveredLink().target, canonicalWidget);
        QCOMPARE(term.hoveredLink().line, 42);
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        // 2. Hover soft-wrapped URL on row 2 (continuation of row 1)
        sendMove(cellCenter(4, 2), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QVERIFY(!term.hoveredLink().isLocalFile);
        QCOMPARE(term.hoveredLink().target, longUrl);
        QCOMPARE(term.hoveredLink().spans.size(), 2);

        // 3. Hover src/Widget.cpp:128:9 on row 3 -> line 128, col 9
        sendMove(cellCenter(4, 3), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalWidget);
        QCOMPARE(term.hoveredLink().line, 128);
        QCOMPARE(term.hoveredLink().column, 9);
        QVERIFY(!term.grab().toImage().isNull());

        // 4. Stationary Ctrl press & release updates hover state
        sendMove(cellCenter(4, 4), Qt::NoModifier);
        QVERIFY(!term.hoveredLink().isValid());
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        QKeyEvent ctrlPress(QEvent::KeyPress, Qt::Key_Control, Qt::NoModifier);
        QCoreApplication::sendEvent(&term, &ctrlPress);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalCmake);
        QCOMPARE(term.hoveredLink().line, 15);
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        QKeyEvent ctrlRelease(QEvent::KeyRelease, Qt::Key_Control, Qt::ControlModifier);
        QCoreApplication::sendEvent(&term, &ctrlRelease);
        QVERIFY(!term.hoveredLink().isValid());
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        // 5. Bare CMakeLists.txt on row 5 resolves in cwd
        sendMove(cellCenter(3, 5), Qt::ControlModifier);
        QVERIFY(term.hoveredLink().isValid());
        QCOMPARE(term.hoveredLink().target, canonicalCmake);

        // 6. Non-existent origin/develop on row 6 must NOT match
        sendMove(cellCenter(3, 6), Qt::ControlModifier);
        QVERIFY(!term.hoveredLink().isValid());

        // 7. Ctrl+Click opens src/Widget.cpp:128:9 (normal mode)
        openedLinks.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(4, 3));
        QCOMPARE(openedLinks.size(), 1);
        QCOMPARE(openedLinks.back().target, canonicalWidget);
        QCOMPARE(openedLinks.back().line, 128);
        QCOMPARE(openedLinks.back().column, 9);

        // 8. Under mouse tracking (?1000h + ?1006h), Ctrl+Click on link still opens link without leaking to PTY,
        //    whereas Ctrl+Click on non-link cell forwards SGR mouse sequence to PTY.
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h"));
        ptyBytes.clear();
        openedLinks.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(4, 3));
        QCOMPARE(openedLinks.size(), 1);
        QVERIFY(ptyBytes.isEmpty());

        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, cellCenter(3, 6));
        QCOMPARE(openedLinks.size(), 1);
        QVERIFY(ptyBytes.contains("\x1b[<"));
    }

    [[maybe_unused]] static void testGhosttySurfaceParityFeatures() {
        // 1. Unfocused split dimming (`unfocused-split-opacity = 0.88`)
        TerminalTabPane pane;
        pane.resize(800, 400);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));

        TerminalWidget *t1 = pane.activeTerminal();
        QVERIFY(t1 != nullptr);
        QVERIFY(!t1->isUnfocusedSplitDimmed());

        pane.splitActive(Qt::Horizontal);
        TerminalWidget *t2 = pane.activeTerminal();
        QVERIFY(t2 != nullptr && t2 != t1);
        QVERIFY(t1->isUnfocusedSplitDimmed());
        QVERIFY(!t2->isUnfocusedSplitDimmed());

        QTest::mouseClick(t1, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        QVERIFY(t2->isUnfocusedSplitDimmed());

        pane.toggleZoom();
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        pane.toggleZoom();
        QVERIFY(!t1->isUnfocusedSplitDimmed());
        QVERIFY(t2->isUnfocusedSplitDimmed());

        // 2. DEC mode 1004 focus events, OSC 22 pointer shapes, OSC 133 click-to-move & prompt jump
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(640, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        term.feedVtBytes(QByteArrayLiteral("\x1b[?1004h"));
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
            QFocusEvent focusOutEv(QEvent::FocusOut, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &focusOutEv);
        }
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[I\x1b[O"));

        ptyBytes.clear();
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1004l"));
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
        }
        QVERIFY(ptyBytes.isEmpty());

        // OSC 22 cursor shapes
        term.feedVtBytes(QByteArrayLiteral("\x1b]22;pointer\x07"));
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);
        term.feedVtBytes(QByteArrayLiteral("\x1b]22;text\x07"));
        QCOMPARE(term.cursor().shape(), Qt::IBeamCursor);

        // OSC 133 click-to-move
        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        term.feedVtBytes(QByteArrayLiteral("\x1b]133;A\x07$ \x1b]133;B\x07" "hello!"));
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(3, 0));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D"));

        // Clicking prompt cells or alt-screen must not send arrow keys
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(0, 0));
        QVERIFY(ptyBytes.isEmpty());

        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b]133;A\x07$ \x1b]133;B\x07" "hello!"));
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, cellCenter(3, 0));
        QVERIFY(ptyBytes.isEmpty());
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049l"));

        // Prompt jump (Ctrl+Shift+Up)
        QByteArray promptLines = QByteArrayLiteral("\r\n\x1b]133;A\x07prompt1\r\n\x1b]133;C\x07");
        for (int i = 0; i < 60; ++i) {
            promptLines.append(QStringLiteral("output %1\r\n").arg(i).toUtf8());
        }
        promptLines.append("\x1b]133;A\x07prompt2 ");
        term.feedVtBytes(promptLines);
        const auto sbBefore = term.scrollbarState();
        QVERIFY(sbBefore.total > sbBefore.len);
        const uint64_t maxOffset = sbBefore.total - sbBefore.len;
        QCOMPARE(sbBefore.offset, maxOffset);
        // Prompt jump (Ctrl+Shift+Up on Linux, Ctrl+Shift+PageUp on Windows, Cmd+Up on macOS)
#if defined(Q_OS_WIN)
        QTest::keyClick(&term, Qt::Key_PageUp, Qt::ControlModifier | Qt::ShiftModifier);
#elif defined(Q_OS_MACOS)
        QTest::keyClick(&term, Qt::Key_Up, Qt::ControlModifier);
#else
        QTest::keyClick(&term, Qt::Key_Up, Qt::ControlModifier | Qt::ShiftModifier);
#endif
        QVERIFY(term.scrollbarState().offset < maxOffset);

        // Shell quoting for drag-and-drop paths
        QCOMPARE(GhosttyUnionLink::shellQuotePaths({QUrl::fromLocalFile(QStringLiteral("/tmp/a b/c'd.txt"))}),
                 QStringLiteral("'/tmp/a b/c'\\''d.txt'"));

#ifndef Q_OS_WIN
        // Live shell integration check: cd updates liveWorkingDirectory() via OSC 7 or /proc/<pid>/cwd
        QTemporaryDir cdTarget;
        QVERIFY(cdTarget.isValid());
        const QString canonicalTarget = QFileInfo(cdTarget.path()).canonicalFilePath();

        MainWindow win;
        win.resize(900, 600);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *mainPane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(mainPane != nullptr);
        TerminalWidget *liveTerm = mainPane->activeTerminal();
        QVERIFY(liveTerm != nullptr);

        QTest::keyClicks(liveTerm, QStringLiteral("cd %1 && echo __ZSH_CD_DONE__")
                                       .arg(GhosttyUnionLink::shellQuoteSingle(cdTarget.path())));
        QTest::keyClick(liveTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(
            liveTerm->plainTextSnapshot().contains(QLatin1String("__ZSH_CD_DONE__")),
            kLiveShellTimeoutMs);
        QTRY_COMPARE_WITH_TIMEOUT(liveTerm->liveWorkingDirectory(), canonicalTarget, kLiveShellTimeoutMs);
#endif
    }

    [[maybe_unused]] static void testLeakedTuiModesSanitizedOnCommandEndAndSoftReset() {
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(760, 260);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        QByteArray ptyBytes;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) {
            ptyBytes.append(b);
        });

        auto pressAndRelease = [&](int qtKey, Qt::KeyboardModifiers mods, const QString &text = {}) -> QByteArray {
            ptyBytes.clear();
            QKeyEvent press(QEvent::KeyPress, qtKey, mods, text);
            QCoreApplication::sendEvent(&term, &press);
            QKeyEvent release(QEvent::KeyRelease, qtKey, mods, text);
            QCoreApplication::sendEvent(&term, &release);
            return ptyBytes;
        };

        // Baseline primary screen scrollback content that must survive sanitization & soft reset
        term.feedVtBytes(QByteArrayLiteral("PRIMARY_SCROLLBACK_MARKER\r\n"));
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));

        // 1. Simulate remote TUI killed mid-session over SSH (alt screen + Kitty flags=15 + modifyOtherKeys=2 + mouse + focus + paste)
        term.feedVtBytes(QByteArrayLiteral(
            "\x1b[?1049h\x1b[>15u\x1b[>4;2m\x1b[?1002h\x1b[?1006h\x1b[?1004h\x1b[?2004h\x1b[?25l"
            "REMOTE_TUI_ALT_SCREEN"));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier),
                 QByteArrayLiteral("\x1b[1;1:1A\x1b[1;1:3A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")),
                 QByteArrayLiteral("\x1b[108;5u\x1b[108;5:3u"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")),
                 QByteArrayLiteral("\x1b[13u\x1b[13;1:3u"));

        // 2. Local zsh returns from dead SSH with OSC 133;D;255 + OSC 133;A + prompt + bracketed paste in ONE read chunk
        term.feedVtBytes(QByteArrayLiteral(
            "\x1b]133;D;255\x07\x1b]133;A;cl=line\x07LOCAL_PROMPT$ \x1b]133;B\x07\x1b[?2004h"));

        const QString snapAfterReturn = term.plainTextSnapshot();
        QVERIFY(snapAfterReturn.contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));
        QVERIFY(snapAfterReturn.contains(QLatin1String("LOCAL_PROMPT$")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArrayLiteral("\r"));

        // Focus events must be disabled after sanitization
        ptyBytes.clear();
        {
            QFocusEvent fin(QEvent::FocusIn, Qt::ActiveWindowFocusReason);
            QCoreApplication::sendEvent(&term, &fin);
        }
        QVERIFY(ptyBytes.isEmpty());

        // Bracketed paste enabled AFTER OSC 133;D in the same chunk must still be active
        ptyBytes.clear();
        term.pasteText(QStringLiteral("hello"));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[200~hello\x1b[201~"));

        // 3. Repeated OSC 133;A prompt redraw (e.g. p10k async refresh) without OSC 133;D must NOT reset active prompt modes
        term.feedVtBytes(QByteArrayLiteral("\x1b]133;A;cl=line\x07LOCAL_PROMPT$ \x1b]133;B\x07"));
        ptyBytes.clear();
        term.pasteText(QStringLiteral("still_bracketed"));
        QCOMPARE(ptyBytes, QByteArrayLiteral("\x1b[200~still_bracketed\x1b[201~"));

        // 4. 7-bit ST-terminated OSC 133;D split right between ESC and '\' across chunks also sanitizes before prompt
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b[>7u\x1b[>4;2m\x1b]133;D;1\x1b"));
        term.feedVtBytes(QByteArrayLiteral("\\\x1b]133;A\x07" "AFTER_ST_PROMPT$ \x1b]133;B\x07"));
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("AFTER_ST_PROMPT$")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));

        // 5. Manual Ctrl+Shift+K soft reset clears leaked modes + unfinished OSC without wiping primary scrollback
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1049h\x1b[>15u\x1b[>4;2m\x1b[?1002h\x1b[?1006h\x1b[?1004h\x1b]2;unterminated"));
        QTest::keyClick(&term, Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(term.plainTextSnapshot().contains(QLatin1String("PRIMARY_SCROLLBACK_MARKER")));
        QCOMPARE(pressAndRelease(Qt::Key_Up, Qt::NoModifier), QByteArrayLiteral("\x1b[A"));
        QCOMPARE(pressAndRelease(Qt::Key_L, kPhysicalCtrlMod, QStringLiteral("\x0c")), QByteArrayLiteral("\x0c"));
        QCOMPARE(pressAndRelease(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r")), QByteArrayLiteral("\r"));
        ptyBytes.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::NoModifier, QPoint(40, 40));
        QVERIFY(!ptyBytes.contains("\x1b[<"));

        // Context menu exposes "Reset Input Modes" alongside "Clear / Reset Terminal"
        QTest::mouseClick(&term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        auto *terminalSubMenu = termMenu->findChild<QMenu *>(QStringLiteral("terminalSubMenu"));
        QVERIFY(terminalSubMenu != nullptr);
        bool hasSoftReset = false;
        for (QAction *act : terminalSubMenu->actions()) {
            if (act->text().contains(QLatin1String("Reset Input Modes"))) {
                hasSoftReset = true;
                break;
            }
        }
        termMenu->close();
        QVERIFY(hasSoftReset);
    }

    [[maybe_unused]] static void testKittyGraphicsVirtualPlaceholdersOsc1337AndInspector() {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        MainWindow win(tmpDir.path());
        win.resize(920, 560);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        auto *pane = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane != nullptr);

        TerminalWidget term(tmpDir.path(), &win, /*startShell=*/false);
        term.setGeometry(20, 60, 820, 380);
        term.show();
        term.raise();
        QVERIFY(QTest::qWaitForWindowExposed(&term));

        const QSize cs = term.cellSize();
        const int cw = cs.width();
        const int ch = cs.height();
        constexpr QPoint pad = TerminalWidget::viewportOffset();
        auto cellCenter = [&](int col, int row) {
            return QPoint(pad.x() + col * cw + cw / 2, pad.y() + row * ch + ch / 2);
        };

        auto encodePngBase64 = [](int w, int h, const QColor &fillCol) -> QByteArray {
            QImage src(w, h, QImage::Format_RGBA8888);
            src.fill(fillCol);
            QByteArray pngBytes;
            QBuffer buf(&pngBytes);
            buf.open(QIODevice::WriteOnly);
            src.save(&buf, "PNG");
            return pngBytes.toBase64();
        };

        // 1. Kitty f=100 PNG virtual placement (U=1) + U+10EEEE placeholder cells (Swarm board layout)
        //    Place two separate 4x2 avatars sharing imageId=7 (placementId=0) at cols 0..3 and cols 24..27
        const QByteArray magentaPngB64 = encodePngBase64(cw * 4, ch * 2, QColor(0xFF, 0x00, 0xCC));
        const QString row0Placeholders = QStringLiteral(
            "\U0010EEEE\u0305\u0305\U0010EEEE\u0305\u030d\U0010EEEE\u0305\u030e\U0010EEEE\u0305\u0310");
        const QString row1Placeholders = QStringLiteral(
            "\U0010EEEE\u030d\u0305\U0010EEEE\u030d\u030d\U0010EEEE\u030d\u030e\U0010EEEE\u030d\u0310");

        QByteArray swarmSeq;
        swarmSeq.append("\x1b_Ga=T,U=1,f=100,i=7,c=4,r=2,q=2;");
        swarmSeq.append(magentaPngB64);
        swarmSeq.append("\x1b\\");
        swarmSeq.append("\x1b[38;2;0;0;7m");
        swarmSeq.append(row0Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  SwarmHeader        \x1b[38;2;0;0;7m");
        swarmSeq.append(row0Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  SecondAvatar\r\n\x1b[38;2;0;0;7m");
        swarmSeq.append(row1Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  Active             \x1b[38;2;0;0;7m");
        swarmSeq.append(row1Placeholders.toUtf8());
        swarmSeq.append("\x1b[0m  Working\r\n");
        term.feedVtBytes(swarmSeq);

        // Two 4x2 virtual blocks -> 4 single-row virtual placement slices
        QCOMPARE(term.visibleImagePlacementCount(), 4);

        const QString swarmPlain = term.plainTextSnapshot();
        QVERIFY(swarmPlain.contains(QLatin1String("SwarmHeader")));
        QVERIFY(swarmPlain.contains(QLatin1String("SecondAvatar")));
        QVERIFY(!swarmPlain.contains(QChar(QChar::highSurrogate(0x10EEEEU))));
        QVERIFY(!swarmPlain.contains(QChar(0x0305)));
        QVERIFY(!swarmPlain.contains(QChar(0x030D)));

        // Placeholder cells must not trigger false-positive regex links
        QVERIFY(!GhosttyUnionLink::resolveAt(
                     nullptr, 80, 24, 0, 0, tmpDir.path())
                     .isValid());

        const QImage grab1 = term.grab().toImage();
        const qreal dpr = grab1.devicePixelRatio();
        auto sampleAt = [&](const QPoint &pt) {
            return grab1.pixelColor(static_cast<int>(std::lround(pt.x() * dpr)),
                                    static_cast<int>(std::lround(pt.y() * dpr)));
        };
        const QColor avatarPx = sampleAt(cellCenter(1, 0));
        QVERIFY2(avatarPx.red() > 200 && avatarPx.blue() > 150 && avatarPx.green() < 45,
                 qPrintable(QStringLiteral("Expected magenta virtual image pixel, got %1").arg(avatarPx.name())));

        // 2. 5-layer z-ordering: BELOW_TEXT (z=-1) keeps foreground text readable above image,
        //    whereas ABOVE_TEXT (z=+5) covers text; deleting images (a=d) clears placements even with DIRTY_FALSE.
        const QByteArray navyPngB64 = encodePngBase64(cw * 6, ch, QColor(0x08, 0x18, 0x48));
        QByteArray belowTextSeq;
        belowTextSeq.append("\x1b[4;1H\x1b[38;2;255;255;255m████████");
        belowTextSeq.append("\x1b[4;1H\x1b_Ga=T,f=100,i=10,c=6,r=1,z=-1,C=1,q=2;");
        belowTextSeq.append(navyPngB64);
        belowTextSeq.append("\x1b\\");
        term.feedVtBytes(belowTextSeq);
        {
            const QImage grabBelow = term.grab().toImage();
            const QColor fgOverImg = grabBelow.pixelColor(
                static_cast<int>(std::lround(cellCenter(1, 3).x() * grabBelow.devicePixelRatio())),
                static_cast<int>(std::lround(cellCenter(1, 3).y() * grabBelow.devicePixelRatio())));
            QVERIFY2(fgOverImg.red() > 230 && fgOverImg.green() > 230 && fgOverImg.blue() > 230,
                     qPrintable(QStringLiteral("BELOW_TEXT image obscured foreground glyph: %1").arg(fgOverImg.name())));
        }

        const QByteArray goldPngB64 = encodePngBase64(cw * 4, ch * 2, QColor(0xFF, 0xD3, 0x00));
        QByteArray layerSeq;
        layerSeq.append("\x1b[6;1H\x1b[38;2;0;0;0m████████"); // solid black block glyphs on row 5 (1-based row 6)
        layerSeq.append("\x1b[6;1H\x1b_Ga=T,f=100,i=11,c=4,r=1,z=5,C=1,q=2;");
        layerSeq.append(goldPngB64);
        layerSeq.append("\x1b\\");
        term.feedVtBytes(layerSeq);
        QCOMPARE(term.visibleImagePlacementCount(), 6);

        const QImage grabAbove = term.grab().toImage();
        const QColor abovePx = grabAbove.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 5).x() * grabAbove.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 5).y() * grabAbove.devicePixelRatio())));
        QVERIFY2(abovePx.red() > 220 && abovePx.green() > 180 && abovePx.blue() < 40,
                 qPrintable(QStringLiteral("ABOVE_TEXT gold image did not cover black block glyph: %1").arg(abovePx.name())));

        // Delete screen placements (d=A) without touching text cells -> removes fixed i=10 & i=11 (6 -> 4),
        // uncovers black block glyph even with RENDER_STATE_DIRTY_FALSE, and keeps virtual U=1 i=7 until d=I,i=7.
        term.feedVtBytes(QByteArrayLiteral("\x1b_Ga=d,d=A,q=2;\x1b\\"));
        QCOMPARE(term.visibleImagePlacementCount(), 4);
        const QImage grabAfterDel = term.grab().toImage();
        const QColor uncoveredPx = grabAfterDel.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 5).x() * grabAfterDel.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 5).y() * grabAfterDel.devicePixelRatio())));
        QVERIFY2(uncoveredPx.red() < 20 && uncoveredPx.green() < 20 && uncoveredPx.blue() < 20,
                 qPrintable(QStringLiteral("Deleted image remained on screen: %1").arg(uncoveredPx.name())));

        term.feedVtBytes(QByteArrayLiteral("\x1b_Ga=d,d=I,i=7,q=2;\x1b\\"));
        QCOMPARE(term.visibleImagePlacementCount(), 0);

        // 3. iTerm2 OSC 1337 ; File=inline=1:<base64> multi-protocol bridge (split across chunks + 7-bit ST, zero PTY replies)
        QByteArray ptyOut;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });

        const QByteArray emeraldPngB64 = encodePngBase64(36, 36, QColor(0x10, 0xD8, 0x76));
        const qsizetype halfB64 = emeraldPngB64.size() / 2;
        QByteArray oscChunk1("\x1b[1;1H\x1b]1337;File=width=4;height=2;preserveAspectRatio=0;inline=1:");
        oscChunk1.append(emeraldPngB64.left(halfB64));
        QByteArray oscChunk2(emeraldPngB64.mid(halfB64));
        oscChunk2.append("\x1b");
        term.feedVtBytes(oscChunk1);
        term.feedVtBytes(oscChunk2);
        term.feedVtBytes(QByteArrayLiteral("\\"));

        QVERIFY(ptyOut.isEmpty());
        QCOMPARE(term.visibleImagePlacementCount(), 1);
        const QImage grabOsc = term.grab().toImage();
        const QColor emeraldPx = grabOsc.pixelColor(
            static_cast<int>(std::lround(cellCenter(1, 0).x() * grabOsc.devicePixelRatio())),
            static_cast<int>(std::lround(cellCenter(1, 0).y() * grabOsc.devicePixelRatio())));
        QVERIFY2(emeraldPx.green() > 180 && emeraldPx.red() < 50,
                 qPrintable(QStringLiteral("OSC 1337 inline image did not render emerald pixel: %1").arg(emeraldPx.name())));

        // 4. Solar Forge interactive image UX: Ctrl+Hover, context menu Copy/Save, and Ctrl+Click Lightbox under mouse tracking
        term.feedVtBytes(QByteArrayLiteral("\x1b[?1000h\x1b[?1006h")); // TUI mouse tracking enabled
        ptyOut.clear();

        const QPoint imgPt = cellCenter(1, 0);
        QMouseEvent ctrlHover(QEvent::MouseMove, QPointF(imgPt), QPointF(term.mapToGlobal(imgPt)),
                              Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
        QCoreApplication::sendEvent(&term, &ctrlHover);
        QVERIFY(term.hasHoveredImage());
        QCOMPARE(term.cursor().shape(), Qt::PointingHandCursor);

        // Shift+RightClick opens Solar Forge context menu with Inspect / Copy / Save Image actions
        QTest::mouseClick(&term, Qt::RightButton, Qt::ShiftModifier, imgPt);
        QMenu *imgMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((imgMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     imgMenu->isVisible(),
                                 2000);
        QAction *copyImgAct = nullptr;
        QAction *inspectImgAct = nullptr;
        for (QAction *act : imgMenu->actions()) {
            if (act->text().contains(QLatin1String("Copy Image"))) {
                copyImgAct = act;
            } else if (act->text().contains(QLatin1String("Inspect Image"))) {
                inspectImgAct = act;
            }
        }
        QVERIFY(copyImgAct != nullptr);
        QVERIFY(inspectImgAct != nullptr);
        copyImgAct->trigger();
        imgMenu->close();

        const QImage clipImg = QApplication::clipboard()->image(QClipboard::Clipboard);
        QCOMPARE(clipImg.size(), QSize(36, 36));
        QVERIFY(clipImg.pixelColor(18, 18).green() > 180);

        const QString savedPath = tmpDir.filePath(QStringLiteral("exported.png"));
        QVERIFY(term.saveKittyImageToFile(0xF0000001U, savedPath));
        QCOMPARE(QImage(savedPath).size(), QSize(36, 36));

        // Ctrl+Click opens Solar Forge Image Lightbox without leaking SGR mouse click to PTY; Escape closes it
        ptyOut.clear();
        QTest::mouseClick(&term, Qt::LeftButton, Qt::ControlModifier, imgPt);
        QVERIFY(ptyOut.isEmpty());

        QWidget *lightbox = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((lightbox = win.findChild<QWidget *>(QStringLiteral("imagePreviewLightbox"))) != nullptr &&
                                     lightbox->isVisible(),
                                 2000);
        auto *zoomInBtn = lightbox->findChild<QPushButton *>(QStringLiteral("lightboxZoomInButton"));
        QVERIFY(zoomInBtn != nullptr);
        QTest::mouseClick(zoomInBtn, Qt::LeftButton);
        QVERIFY(!lightbox->grab().toImage().isNull());

        QTest::keyClick(lightbox, Qt::Key_Escape);
        QTRY_VERIFY_WITH_TIMEOUT(win.findChild<QWidget *>(QStringLiteral("imagePreviewLightbox")) == nullptr, 2000);
    }

    [[maybe_unused]] static void testTerminalThemeSolarForgeAndSwitching() {
        using GhosttyUnionTheme::TerminalThemeId;

        bool ok = false;
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("solar-forge"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("Solar Forge"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("Ollie"), &ok), TerminalThemeId::Ollie);
        QVERIFY(ok);
        QCOMPARE(GhosttyUnionTheme::parseTerminalThemeId(QStringLiteral("unknown-theme"), &ok), TerminalThemeId::SolarForge);
        QVERIFY(!ok);

        // Standalone TerminalWidget defaults to Solar Forge palette
        TerminalWidget term(QString(), nullptr, /*startShell=*/false);
        term.resize(400, 240);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));
        term.feedVtBytes(QByteArrayLiteral("hello\r\n"));

        QCOMPARE(term.terminalTheme(), TerminalThemeId::SolarForge);
        const auto sfColors = term.renderColorsForTesting();
        QCOMPARE(sfColors.background.r, GhosttyUnionTheme::kSolarForgeBackground.r);
        QCOMPARE(sfColors.background.g, GhosttyUnionTheme::kSolarForgeBackground.g);
        QCOMPARE(sfColors.background.b, GhosttyUnionTheme::kSolarForgeBackground.b);
        QCOMPARE(sfColors.foreground.r, GhosttyUnionTheme::kSolarForgeForeground.r);
        QCOMPARE(sfColors.foreground.g, GhosttyUnionTheme::kSolarForgeForeground.g);
        QCOMPARE(sfColors.foreground.b, GhosttyUnionTheme::kSolarForgeForeground.b);
        QVERIFY(sfColors.cursor_has_value);
        QCOMPARE(sfColors.cursor.r, GhosttyUnionTheme::kSolarForgeCursor.r);
        QCOMPARE(sfColors.cursor.g, GhosttyUnionTheme::kSolarForgeCursor.g);
        QCOMPARE(sfColors.cursor.b, GhosttyUnionTheme::kSolarForgeCursor.b);
        QCOMPARE(sfColors.palette[9].r, GhosttyUnionTheme::kSolarForgeAnsi16[9].r);
        QCOMPARE(sfColors.palette[9].g, GhosttyUnionTheme::kSolarForgeAnsi16[9].g);
        QCOMPARE(sfColors.palette[9].b, GhosttyUnionTheme::kSolarForgeAnsi16[9].b);

        // Switching to Ollie updates libghostty-vt colors live
        term.setTerminalTheme(TerminalThemeId::Ollie);
        QCOMPARE(term.terminalTheme(), TerminalThemeId::Ollie);
        const auto ollieColors = term.renderColorsForTesting();
        QCOMPARE(ollieColors.background.r, GhosttyUnionTheme::kOllieBackground.r);
        QCOMPARE(ollieColors.background.g, GhosttyUnionTheme::kOllieBackground.g);
        QCOMPARE(ollieColors.background.b, GhosttyUnionTheme::kOllieBackground.b);
        QCOMPARE(ollieColors.cursor.r, GhosttyUnionTheme::kOllieCursor.r);
        QCOMPARE(ollieColors.cursor.g, GhosttyUnionTheme::kOllieCursor.g);
        QCOMPARE(ollieColors.cursor.b, GhosttyUnionTheme::kOllieCursor.b);

        // Context menu exposes Terminal Theme submenu with Solar Forge & Ollie
        QTest::mouseClick(&term, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));
        QMenu *ctxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((ctxMenu = term.findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     ctxMenu->isVisible(),
                                 2000);
        auto *themeMenu = ctxMenu->findChild<QMenu *>(QStringLiteral("terminalThemeMenu"));
        QVERIFY(themeMenu != nullptr);
        QAction *sfAct = nullptr;
        QAction *ollieAct = nullptr;
        for (QAction *act : themeMenu->actions()) {
            if (act->text() == QLatin1String("Solar Forge")) {
                sfAct = act;
            } else if (act->text() == QLatin1String("Ollie")) {
                ollieAct = act;
            }
        }
        QVERIFY(sfAct != nullptr);
        QVERIFY(ollieAct != nullptr);
        QVERIFY(!sfAct->isChecked());
        QVERIFY(ollieAct->isChecked());

        sfAct->trigger();
        ctxMenu->close();
        QCOMPARE(term.terminalTheme(), TerminalThemeId::SolarForge);

        // MainWindow propagates theme across splits without mutating user settings when persist=false
        MainWindow win(QString(), nullptr, TerminalThemeId::Ollie);
        QCOMPARE(win.terminalTheme(), TerminalThemeId::Ollie);
        auto *pane = win.findChild<TerminalTabPane *>();
        QVERIFY(pane != nullptr);
        QVERIFY(pane->activeTerminal() != nullptr);
        QCOMPARE(pane->activeTerminal()->terminalTheme(), TerminalThemeId::Ollie);

        win.setTerminalTheme(TerminalThemeId::SolarForge, /*persist=*/false);
        QCOMPARE(win.terminalTheme(), TerminalThemeId::SolarForge);
        QCOMPARE(pane->activeTerminal()->terminalTheme(), TerminalThemeId::SolarForge);
    }

};

#include "terminal_widget_smoke_test.moc"

} // namespace

QTEST_MAIN(TerminalWidgetSmokeTest)
