#include "AppConfig.h"
#include "ConfigBannerWidget.h"
#include "MainWindow.h"
#include "StatsBarWidget.h"
#include "TerminalLinkLauncher.h"
#include "TerminalTabPane.h"
#include "TerminalVtConfig.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "UpdateChecker.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>
#include <ghostty/vt.h>

using namespace GhosttyUnionConfig;
using GhosttyUnionShell::TargetOs;

namespace {

static_assert(TerminalWidget::viewportOffset() == QPoint(6, 4));
#if defined(Q_OS_MACOS)
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::ControlModifier;
#endif

bool writeFile(const QString &path, const QByteArray &data) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size() && f.flush();
}

void sendKey(QWidget *target, int key, Qt::KeyboardModifiers mods, const QString &text = {}) {
    QKeyEvent ov(QEvent::ShortcutOverride, key, mods, text);
    QCoreApplication::sendEvent(target, &ov);
    QKeyEvent press(QEvent::KeyPress, key, mods, text);
    QCoreApplication::sendEvent(target, &press);
}

GhosttyUnionShell::ShellProfile makeTestProfile() {
    GhosttyUnionShell::ShellProfile p;
    p.id = QStringLiteral("sh");
    p.displayName = QStringLiteral("sh");
    p.program = QStringLiteral("/bin/sh");
    p.kind = GhosttyUnionShell::ShellKind::PosixSh;
    return p;
}

} // namespace

class ConfigUiTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QVERIFY(m_iso.activate());
    }

    void cleanupTestCase() { m_iso.restore(); }

    void testUnifiedDispatchModalLightboxAndPtyUnbind() {
        const QString cfgPath = m_tempDir.filePath(QStringLiteral("dispatch.toml"));
        QVERIFY(writeFile(cfgPath,
            "[telemetry]\nvisible = false\n"
            "[window]\nconfirm_tab_close = false\nconfirm_window_close_session = false\n"
            "[keybinds]\npreset = \"default\"\nnew_tab = \"Ctrl+Alt+N\"\n"
            "select_tab_1 = []\nword_erase = \"unbind\"\n"));

        CliConfigOverrides cli;
        cli.configPath = cfgPath;
        const ConfigLoadResult loaded = loadAppConfig(cli, nullptr, GhosttyUnionShell::currentTargetOs(), {}, {});
        QVERIFY(!loaded.fatalError);

        MainWindow win(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(),
                       loaded.config, cli, loaded.diagnostics);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 1);

        auto *newTabBtn = win.findChild<QToolButton *>(QStringLiteral("newTabButton"));
        QVERIFY(newTabBtn != nullptr);
        QVERIFY(newTabBtn->toolTip().contains(QLatin1String("(Ctrl+Alt+N)")));

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        TerminalWidget *term0 = pane0->activeTerminal();
        term0->setFocus();

        // Bound Ctrl+Alt+N creates a second tab.
        sendKey(term0, Qt::Key_N, kLogicalCtrlMod | Qt::AltModifier);
        QCOMPARE(tabs->count(), 2);

        // Unbound Alt+1 and Ctrl+Backspace pass cleanly to the PTY spy without switching tabs or emitting 0x17.
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs->currentWidget());
        QVERIFY(pane1 && pane1->activeTerminal());
        TerminalWidget *term1 = pane1->activeTerminal();
        term1->setFocus();
        QByteArray captured;
        term1->setPtyOutputSpyForTesting([&](const QByteArray &b) { captured.append(b); });

        sendKey(term1, Qt::Key_1, Qt::AltModifier);
        QCOMPARE(tabs->currentIndex(), 1);
        QVERIFY(!captured.isEmpty());

        captured.clear();
        sendKey(term1, Qt::Key_Backspace, kLogicalCtrlMod);
        QVERIFY(!captured.isEmpty());
        QVERIFY(captured != QByteArray("\x17", 1));
        term1->setPtyOutputSpyForTesting(nullptr);

        // Modal rename overlay QLineEdit receives keystrokes without triggering new_tab.
        sendKey(term1, Qt::Key_A, kLogicalCtrlMod | Qt::ShiftModifier);
        auto *renameEdit = win.findChild<QLineEdit *>();
        QVERIFY(renameEdit != nullptr && renameEdit->isVisible());
        sendKey(renameEdit, Qt::Key_N, kLogicalCtrlMod | Qt::AltModifier);
        QCOMPARE(tabs->count(), 2);
        sendKey(renameEdit, Qt::Key_Escape, Qt::NoModifier);

        // Visible imagePreviewLightbox yields without triggering new_tab.
        QWidget lightbox(&win);
        lightbox.setObjectName(QStringLiteral("imagePreviewLightbox"));
        lightbox.show();
        sendKey(&lightbox, Qt::Key_N, kLogicalCtrlMod | Qt::AltModifier);
        QCOMPARE(tabs->count(), 2);
        lightbox.hide();

        // Unbinding new_tab omits parenthesized shortcut from tooltip on reload.
        QVERIFY(writeFile(cfgPath,
            "[telemetry]\nvisible = false\n[keybinds]\npreset = \"default\"\nnew_tab = []\n"));
        win.reloadConfig();
        QVERIFY(!newTabBtn->toolTip().contains(QLatin1Char('(')));
    }

    void testMultiWindowLiveReloadBannerAndPinnedNotice() {
        const QString cfgPath = m_tempDir.filePath(QStringLiteral("multiwin.toml"));
        QVERIFY(writeFile(cfgPath,
            "[theme]\nname = \"ollie\"\n"
            "[font]\nsize = 11.5\n"
            "[telemetry]\nvisible = true\npublic_ip = false\n"
            "[window]\nconfirm_window_close_session = false\n"));

        CliConfigOverrides cli;
        cli.configPath = cfgPath;
        const ConfigLoadResult loaded = loadAppConfig(cli, nullptr, GhosttyUnionShell::currentTargetOs(), {}, {});
        QVERIFY(!loaded.fatalError);

        MainWindow win1(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(), loaded.config, cli);
        MainWindow win2(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(), loaded.config, cli);
        win1.show();
        win2.show();
        QCOMPARE(win1.terminalTheme(), GhosttyUnionTheme::TerminalThemeId::Ollie);
        QCOMPARE(win2.terminalTheme(), GhosttyUnionTheme::TerminalThemeId::Ollie);

        auto *tabs1 = win1.findChild<QTabWidget *>();
        auto *pane1 = qobject_cast<TerminalTabPane *>(tabs1->widget(0));
        TerminalWidget *term1 = pane1->activeTerminal();
        QVERIFY(term1 != nullptr);
        term1->zoomIn();
        term1->zoomIn();
        QCOMPARE(term1->effectiveFontPointSizeForTesting(), 13.5);

        // Reload updates theme, colors, padding, telemetry across both windows while preserving +2 zoom delta.
        const QByteArray v2Bytes =
            "[theme]\nname = \"solar-forge\"\n"
            "[colors]\ncursor = \"#00FFAA\"\ncursor_text = \"#111111\"\n"
            "[font]\nsize = 11.5\n"
            "[terminal]\npadding_x = 10\npadding_y = 6\n"
            "[telemetry]\nvisible = false\npublic_ip = false\n"
            "[window]\nconfirm_window_close_session = false\n";
        QVERIFY(writeFile(cfgPath, v2Bytes));
        win1.reloadConfig();

        QCOMPARE(win1.terminalTheme(), GhosttyUnionTheme::TerminalThemeId::SolarForge);
        QCOMPARE(win2.terminalTheme(), GhosttyUnionTheme::TerminalThemeId::SolarForge);
        QCOMPARE(term1->effectiveFontPointSizeForTesting(), 13.5);
        QCOMPARE(term1->activeViewportOffset(), QPoint(10, 6));
        QCOMPARE(term1->activeRightPad(), 12);
        QVERIFY(!win1.statsBar()->isVisible());
        QVERIFY(!win2.statsBar()->isVisible());
        QVERIFY(!win1.configBanner()->isVisible());

        // Pinned UI theme click leaves config.toml bytes untouched and shows dismissible info notice.
        win1.setTerminalTheme(GhosttyUnionTheme::TerminalThemeId::Ollie, true);
        QVERIFY(win1.configBanner()->isVisible());
        QCOMPARE(win1.configBanner()->highestSeverity(), DiagnosticSeverity::Info);
        QFile checkFile(cfgPath);
        QVERIFY(checkFile.open(QIODevice::ReadOnly));
        QCOMPARE(checkFile.readAll(), v2Bytes);

        // Syntax error keeps last-known-good config, shows Error banner, Dismiss hides, clean reload auto-clears.
        QVERIFY(writeFile(cfgPath, "[font]\nsize = [broken\n"));
        win1.reloadConfig();
        QCOMPARE(win1.activeConfig()->font.size, 11.5);
        QVERIFY(win1.configBanner()->isVisible());
        QCOMPARE(win1.configBanner()->highestSeverity(), DiagnosticSeverity::Error);
        auto *dismissBtn = win1.configBanner()->findChild<QPushButton *>(QStringLiteral("configBannerDismissButton"));
        QVERIFY(dismissBtn != nullptr);
        QCOMPARE(dismissBtn->focusPolicy(), Qt::NoFocus);
        dismissBtn->click();
        QVERIFY(!win1.configBanner()->isVisible());

        QVERIFY(writeFile(cfgPath, v2Bytes));
        win1.reloadConfig();
        QVERIFY(!win1.configBanner()->isVisible());
    }

    void testVtClipboardLimitsCursorStyleAndScrollbackDeferral() {
        // Empirical probe of libghostty-vt DEFAULT_CURSOR_STYLE behavior (does it mutate live visual_style without CSI 0 q?).
        GhosttyTerminal rawTerm = nullptr;
        GhosttyRenderState rawRs = nullptr;
        QCOMPARE(ghostty_terminal_new(nullptr, &rawTerm, 80, 24), GHOSTTY_SUCCESS);
        QCOMPARE(ghostty_render_state_new(nullptr, &rawRs), GHOSTTY_SUCCESS);
        const GhosttyCursorStyle barStyle = GHOSTTY_CURSOR_STYLE_BAR;
        QCOMPARE(ghostty_terminal_set(rawTerm, GHOSTTY_TERMINAL_OPT_DEFAULT_CURSOR_STYLE, &barStyle), GHOSTTY_SUCCESS);
        QCOMPARE(ghostty_render_state_update(rawRs, rawTerm), GHOSTTY_SUCCESS);
        GhosttyRenderStateCursor curBefore = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
        QCOMPARE(ghostty_render_state_get(rawRs, GHOSTTY_RENDER_STATE_DATA_CURSOR, &curBefore), GHOSTTY_SUCCESS);
        qInfo("Empirical libghostty-vt DEFAULT_CURSOR_STYLE without CSI 0 q -> visual_style=%d (bar=%d, block=%d)",
              static_cast<int>(curBefore.visual_style),
              static_cast<int>(GHOSTTY_CURSOR_STYLE_BAR),
              static_cast<int>(GHOSTTY_CURSOR_STYLE_BLOCK));
        ghostty_render_state_free(rawRs);
        ghostty_terminal_free(rawTerm);

        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults(TargetOs::Linux));
        cfg->terminal.clipboardWrite = ClipboardPolicy::Allow;
        cfg->terminal.clipboardWriteMaxBytes = 64;
        cfg->terminal.clipboardRead = ClipboardPolicy::Deny;
        TerminalWidget term(m_tempDir.path(), nullptr, /*startShell=*/false, {}, makeTestProfile(), cfg);
        term.resize(800, 480);

        // 1. Live cursor_style + cursor_blink reload updates primary screen, leaving alt screen untouched.
        auto barCfg = std::make_shared<AppConfig>(*cfg);
        barCfg->terminal.cursorStyle = CursorStyle::Bar;
        barCfg->terminal.cursorBlink = false;
        term.applyConfig(barCfg, false);
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BAR);
        QCOMPARE(term.renderCursorForTesting().blinking, false);

        term.feedVtBytes("\x1b[?1049h\x1b[1 q"); // Enter alt screen with blinking block cursor
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BLOCK);
        auto underCfg = std::make_shared<AppConfig>(*barCfg);
        underCfg->terminal.cursorStyle = CursorStyle::Underline;
        term.applyConfig(underCfg, false);
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BLOCK);
        term.feedVtBytes("\x1b[?1049l");

        // 2. Lowered scrollback limits on live reload defer to newly spawned panes (existing scrollback intact).
        QByteArray manyLines;
        for (int i = 0; i < 120; ++i) {
            manyLines.append("scrollback-line-" + QByteArray::number(i) + "\r\n");
        }
        term.feedVtBytes(manyLines);
        const uint64_t totalBefore = term.scrollbarState().total;
        QVERIFY(totalBefore > 24);
        auto lowScrollCfg = std::make_shared<AppConfig>(*underCfg);
        lowScrollCfg->terminal.scrollbackMaxLines = 0;
        lowScrollCfg->terminal.scrollbackMaxBytes = 0;
        term.applyConfig(lowScrollCfg, false);
        QCOMPARE(term.scrollbarState().total, totalBefore);

        // 3. OSC 52 oversize write denied; small write succeeds; clipboard_read deny vs allow; DA1 bit gated.
        QClipboard *cb = QApplication::clipboard();
        cb->setText(QStringLiteral("sentinel"), QClipboard::Clipboard);
        const QByteArray bigOsc52 = "\x1b]52;c;" + QByteArray(128, 'A').toBase64() + "\x07";
        term.feedVtBytes(bigOsc52);
        QCOMPARE(cb->text(QClipboard::Clipboard), QStringLiteral("sentinel"));

        const QByteArray smallOsc52 = "\x1b]52;c;" + QByteArray("hello").toBase64() + "\x07";
        term.feedVtBytes(smallOsc52);
        QCOMPARE(cb->text(QClipboard::Clipboard), QStringLiteral("hello"));

        QByteArray ptyOut;
        term.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });
        term.feedVtBytes("\x1b]52;c;?\x07");
        QVERIFY(ptyOut.isEmpty());

        auto allowReadCfg = std::make_shared<AppConfig>(*lowScrollCfg);
        allowReadCfg->terminal.clipboardRead = ClipboardPolicy::Allow;
        term.applyConfig(allowReadCfg, false);
        term.feedVtBytes("\x1b]52;c;?\x07");
        QVERIFY(ptyOut.contains("aGVsbG8="));

        ptyOut.clear();
        term.feedVtBytes("\x1b[c");
        QVERIFY(ptyOut.contains(";52"));

        auto denyAllClip = std::make_shared<AppConfig>(*allowReadCfg);
        denyAllClip->terminal.clipboardWrite = ClipboardPolicy::Deny;
        denyAllClip->terminal.clipboardRead = ClipboardPolicy::Deny;
        term.applyConfig(denyAllClip, false);
        ptyOut.clear();
        term.feedVtBytes("\x1b[c");
        QVERIFY(!ptyOut.contains(";52"));
    }

    void testLinksLauncherTelemetryZeroPollUpdatesAndSessionCompat() {
        const QString fileWithSpaces = m_tempDir.filePath(QStringLiteral("dir name/hello;world.txt"));
        QVERIFY(QDir().mkpath(QFileInfo(fileWithSpaces).absolutePath()));
        QVERIFY(writeFile(fileWithSpaces, "line1\n"));

        LinksConfig lcfg;
#ifdef Q_OS_WIN
        lcfg.editor = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
        if (lcfg.editor.isEmpty()) {
            lcfg.editor = QStringLiteral("cmd.exe");
        }
#else
        lcfg.editor = QStringLiteral("/bin/sh");
#endif
        lcfg.args = {QStringLiteral("{file}")};
        lcfg.argsWithLine = {QStringLiteral("--goto"), QStringLiteral("{file}:{line}")};
        lcfg.argsWithLineColumn = {QStringLiteral("--goto"), QStringLiteral("{file}:{line}:{column}")};

        const QString expectedFileArg = QDir::toNativeSeparators(QFileInfo(fileWithSpaces).absoluteFilePath());
        const auto invCol = GhosttyUnionLink::buildLinkEditorInvocation(fileWithSpaces, 42, 7, lcfg);
        QVERIFY(invCol.valid);
        QCOMPARE(invCol.args, QStringList({QStringLiteral("--goto"),
                                           expectedFileArg + QStringLiteral(":42:7")}));

        const auto invNoLine = GhosttyUnionLink::buildLinkEditorInvocation(fileWithSpaces, 0, 0, lcfg);
        QVERIFY(invNoLine.valid);
        QCOMPARE(invNoLine.args, QStringList({expectedFileArg}));

        LinksConfig badLinks = lcfg;
        badLinks.editor = QStringLiteral("code\n--evil");
        QVERIFY(!GhosttyUnionLink::buildLinkEditorInvocation(fileWithSpaces, 1, 1, badLinks).valid);
        QVERIFY(!GhosttyUnionLink::openLocalFile(fileWithSpaces, 1, 1, badLinks));

        // Windows unassociated-file fallback resolves native backslash paths for notepad.exe
        // while staying inert on POSIX targets and failing closed on control characters.
        const auto winFallback = GhosttyUnionLink::buildOsFallbackInvocation(
            QStringLiteral("C:/Users/alice/AppData/Local/ghostty-union/ghostty-union/config.toml"),
            TargetOs::Windows,
            QStringLiteral("C:\\Windows\\System32\\notepad.exe"));
        QVERIFY(winFallback.valid);
        QVERIFY(winFallback.useBuiltInFallback);
        QCOMPARE(winFallback.program, QStringLiteral("C:\\Windows\\System32\\notepad.exe"));
        QCOMPARE(winFallback.args,
                 QStringList({QStringLiteral("C:\\Users\\alice\\AppData\\Local\\ghostty-union\\ghostty-union\\config.toml")}));

        const auto uncFallback = GhosttyUnionLink::buildOsFallbackInvocation(
            QStringLiteral("//server/share/config.toml"),
            TargetOs::Windows,
            QStringLiteral("C:\\Windows\\System32\\notepad.exe"));
        QVERIFY(uncFallback.valid);
        QCOMPARE(uncFallback.args, QStringList({QStringLiteral("\\\\server\\share\\config.toml")}));

        const auto badFallback = GhosttyUnionLink::buildOsFallbackInvocation(
            QStringLiteral("C:/Users/alice/config.toml\n--evil"),
            TargetOs::Windows,
            QStringLiteral("C:\\Windows\\System32\\notepad.exe"));
        QVERIFY(!badFallback.valid);
        QCOMPARE(badFallback.errorReason, QStringLiteral("control_chars"));

        QVERIFY(!GhosttyUnionLink::buildOsFallbackInvocation(
                     fileWithSpaces, TargetOs::Linux, QStringLiteral("/usr/bin/true")).valid);
        QVERIFY(!GhosttyUnionLink::buildOsFallbackInvocation(
                     fileWithSpaces, TargetOs::MacOS, QStringLiteral("/usr/bin/true")).valid);

        // StatsBarWidget disabled telemetry / public_ip issues zero HTTP requests.
        StatsBarWidget bar(nullptr, /*startSensorsImmediately=*/false);
        TelemetryConfig tcfg;
        tcfg.visible = false;
        tcfg.publicIp = false;
        tcfg.publicIpIntervalSec = 60;
        bar.applyTelemetryConfig(tcfg);
        bar.setSensorsEnabled(true);
        QCOMPARE(bar.publicIpPollIntervalMs(), 60000);
        QCOMPARE(bar.publicIpRequestCountForTesting(), 0);

        tcfg.visible = true;
        tcfg.publicIp = false;
        bar.applyTelemetryConfig(tcfg);
        bar.setSensorsEnabled(true);
        QCOMPARE(bar.publicIpRequestCountForTesting(), 0);

        // Update throttle helper respects explicit minIntervalSec.
        GhosttyUnionUpdate::UpdateState st;
        st.lastCheckEpochSec = 10000;
        QVERIFY(!GhosttyUnionUpdate::shouldAutoCheck(st, 10000 + 3600, 12 * 3600));
        QVERIFY(GhosttyUnionUpdate::shouldAutoCheck(st, 10000 + 13 * 3600, 12 * 3600));

        // Backward-compatible v1 session.json geometry takes precedence over [window].width/height.
        auto winCfg = std::make_shared<AppConfig>(*AppConfig::defaults(TargetOs::Linux));
        winCfg->telemetry.visible = false;
        winCfg->window.width = 1400;
        winCfg->window.height = 900;
        winCfg->window.confirmWindowCloseSession = false;
        MainWindow sourceWin(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(), winCfg);
        sourceWin.resize(720, 520);
        const auto savedWinState = sourceWin.captureSessionState();
        QVERIFY(savedWinState.isValid());
        MainWindow restoredWin(savedWinState, nullptr, std::nullopt, winCfg);
        QCOMPARE(restoredWin.size(), QSize(720, 520));

        // Open Config surfaces an actionable banner error instead of failing silently when launch fails.
        const QString openFailPath = m_tempDir.filePath(QStringLiteral("open-fail/config.toml"));
        CliConfigOverrides failCli;
        failCli.configPath = openFailPath;
        auto openFailCfg = std::make_shared<AppConfig>(*AppConfig::defaults(TargetOs::Linux));
        openFailCfg->telemetry.visible = false;
        openFailCfg->links.editor = QStringLiteral("bad\neditor");
        MainWindow openFailWin(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(), openFailCfg, failCli);
        openFailWin.openConfigFile();
        QVERIFY(QFileInfo::exists(openFailPath));
        QVERIFY(openFailWin.configBanner() != nullptr);
        QVERIFY(!openFailWin.configBanner()->isHidden());
        QVERIFY(openFailWin.configBanner()->summaryText().contains(QStringLiteral("Unable to open config")));
        QVERIFY(openFailWin.configBanner()->summaryText().contains(QDir::toNativeSeparators(openFailPath)));
    }

private:
    QTemporaryDir m_tempDir;
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(ConfigUiTest)
#include "config_ui_test.moc"
