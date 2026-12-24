#include "AppConfig.h"
#include "AppConfigWatcher.h"
#include "ConfigBannerWidget.h"
#include "MainWindow.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSaveFile>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#ifdef Q_OS_WIN
#include <QThread>
#endif
#include <QtTest/QtTest>
#include <cmath>
#include <ghostty/vt.h>

using namespace GhosttyUnionConfig;
using GhosttyUnionShell::TargetOs;
using ThemeId = GhosttyUnionTheme::TerminalThemeId;

namespace {

class ScopedEnvVar final {
public:
    ScopedEnvVar(const char *name, const QString &value, bool unset = false)
        : m_name(name), m_hadOriginal(qEnvironmentVariableIsSet(name)), m_original(qgetenv(name)) {
        if (unset) qunsetenv(name);
        else qputenv(name, value.toUtf8());
    }
    ~ScopedEnvVar() {
        if (m_hadOriginal) qputenv(m_name.constData(), m_original);
        else qunsetenv(m_name.constData());
    }
private:
    QByteArray m_name;
    bool m_hadOriginal = false;
    QByteArray m_original;
};

bool writeFileBytes(const QString &path, const QByteArray &data) {
    QFile f(path);
    bool opened = f.open(QIODevice::WriteOnly | QIODevice::Truncate);
#ifdef Q_OS_WIN
    for (int attempt = 1; !opened && attempt <= 5; ++attempt) {
        QThread::msleep(static_cast<unsigned long>(10 * attempt));
        opened = f.open(QIODevice::WriteOnly | QIODevice::Truncate);
    }
#endif
    return opened && f.write(data) == data.size() && f.flush();
}

bool atomicWriteFile(const QString &path, const QByteArray &data) {
#ifdef Q_OS_WIN
    constexpr int kMaxAttempts = 8;
#else
    constexpr int kMaxAttempts = 1;
#endif
    for (int attempt = 1; attempt <= kMaxAttempts; ++attempt) {
        QSaveFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (f.write(data) != data.size()) {
                f.cancelWriting();
                return false;
            }
            if (f.commit()) {
                return true;
            }
        }
#ifdef Q_OS_WIN
        if (attempt < kMaxAttempts) {
            QThread::msleep(static_cast<unsigned long>(15 * attempt));
        }
#endif
    }
    return false;
}

bool hasDiag(const QList<ConfigDiagnostic> &diags, const QString &code, DiagnosticSeverity sev) {
    for (const auto &d : diags) { if (d.code == code && d.severity == sev) return true; }
    return false;
}

#if defined(Q_OS_MACOS)
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::MetaModifier;
#else
constexpr Qt::KeyboardModifier kLogicalCtrlMod = Qt::ControlModifier;
#endif

void sendKey(QWidget *target, int key, Qt::KeyboardModifiers mods) {
    QKeyEvent ov(QEvent::ShortcutOverride, key, mods); QCoreApplication::sendEvent(target, &ov);
    QKeyEvent press(QEvent::KeyPress, key, mods); QCoreApplication::sendEvent(target, &press);
}

void sendMouse(QWidget *w, QEvent::Type type, const QPointF &pos,
               Qt::MouseButton btn, Qt::MouseButtons btns, Qt::KeyboardModifiers mods) {
    QMouseEvent ev(type, pos, QPointF(w->mapToGlobal(pos.toPoint())), btn, btns, mods);
    QCoreApplication::sendEvent(w, &ev);
}

GhosttyUnionShell::ShellProfile makeTestProfile() {
    GhosttyUnionShell::ShellProfile p;
#ifdef Q_OS_WIN
    p.id = p.displayName = QStringLiteral("cmd");
    p.program = QStandardPaths::findExecutable(QStringLiteral("cmd.exe"));
    if (p.program.isEmpty()) {
        p.program = QStringLiteral("cmd.exe");
    }
    p.kind = GhosttyUnionShell::ShellKind::WindowsCmd;
#else
    p.id = p.displayName = QStringLiteral("sh");
    p.program = QStringLiteral("/bin/sh");
    p.kind = GhosttyUnionShell::ShellKind::PosixSh;
#endif
    return p;
}

TerminalWidget *activeTerm(MainWindow &win) {
    auto *tabs = win.findChild<QTabWidget *>();
    auto *pane = tabs ? qobject_cast<TerminalTabPane *>(tabs->currentWidget()) : nullptr;
    return pane ? pane->activeTerminal() : nullptr;
}

MainWindow *findOtherWindow(const QList<MainWindow *> &known) {
    for (MainWindow *mw : MainWindow::openWindows()) { if (!known.contains(mw)) return mw; }
    return nullptr;
}

QByteArray encodePngBase64(int w, int h, const QColor &fillCol) {
    QImage src(w, h, QImage::Format_RGBA8888);
    src.fill(fillCol);
    QByteArray pngBytes;
    QBuffer buf(&pngBytes);
    buf.open(QIODevice::WriteOnly);
    src.save(&buf, "PNG");
    return pngBytes.toBase64();
}

} // namespace

class ConfigReloadTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QVERIFY(m_iso.activate());
        qRegisterMetaType<GhosttyUnionConfig::ConfigLoadResult>("GhosttyUnionConfig::ConfigLoadResult");
    }

    void cleanupTestCase() { m_iso.restore(); }

    void testNewWindowThemeReloadAndCliOverride() {
        const QString cfgPath = m_tempDir.filePath(QStringLiteral("newwin-theme.toml"));
        const QByteArray commonTail =
            "[telemetry]\nvisible = false\n[window]\nconfirm_window_close_session = false\n"
            "[keybinds]\npreset = \"default\"\nnew_window = \"Ctrl+Shift+N\"\n";
        const QByteArray solarToml = "[theme]\nname = \"solar-forge\"\n" + commonTail;
        const QByteArray ollieToml = "[theme]\nname = \"ollie\"\n" + commonTail;
        QVERIFY(writeFileBytes(cfgPath, solarToml));

        // 1. Without CLI --theme, NewWindow does not pin a CLI theme override on the spawned window.
        {
            CliConfigOverrides cli; cli.configPath = cfgPath;
            const ConfigLoadResult loaded = loadAppConfig(cli, nullptr, GhosttyUnionShell::currentTargetOs(), {}, {});
            QVERIFY(!loaded.fatalError);
            MainWindow win1(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(),
                            loaded.config, cli, loaded.diagnostics);
            win1.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win1));
            QCOMPARE(win1.terminalTheme(), ThemeId::SolarForge);

            TerminalWidget *term1 = activeTerm(win1);
            QVERIFY(term1 != nullptr);
            term1->setFocus();
            sendKey(term1, Qt::Key_N, kLogicalCtrlMod | Qt::ShiftModifier);
            MainWindow *win2 = findOtherWindow({&win1});
            QVERIFY(win2 != nullptr);
            QCOMPARE(win2->terminalTheme(), ThemeId::SolarForge);

            QVERIFY(writeFileBytes(cfgPath, ollieToml));
            win2->reloadConfig();
            QCOMPARE(win1.terminalTheme(), ThemeId::Ollie);
            QCOMPARE(win2->terminalTheme(), ThemeId::Ollie);

            // Session-local UI theme change carries visually into NewWindow without poisoning reload.
            win1.setTerminalTheme(ThemeId::SolarForge, /*persist=*/false);
            term1->setFocus();
            sendKey(term1, Qt::Key_N, kLogicalCtrlMod | Qt::ShiftModifier);
            MainWindow *win3 = findOtherWindow({&win1, win2});
            QVERIFY(win3 != nullptr);
            QCOMPARE(win3->terminalTheme(), ThemeId::SolarForge);
            win3->reloadConfig();
            QCOMPARE(win1.terminalTheme(), ThemeId::Ollie);
            QCOMPARE(win2->terminalTheme(), ThemeId::Ollie);
            QCOMPARE(win3->terminalTheme(), ThemeId::Ollie);
            win3->close(); win2->close(); win1.close();
            QCoreApplication::processEvents();
        }
        QCoreApplication::processEvents();

        // 2. With explicit CLI --theme ollie, NewWindow preserves Ollie across reloads.
        {
            QVERIFY(writeFileBytes(cfgPath, solarToml));
            CliConfigOverrides cliPinned; cliPinned.configPath = cfgPath; cliPinned.themeOverride = ThemeId::Ollie;
            const ConfigLoadResult pinned = loadAppConfig(cliPinned, nullptr, GhosttyUnionShell::currentTargetOs(), {}, {});
            QVERIFY(!pinned.fatalError);
            MainWindow cliWin1(m_tempDir.path(), nullptr, cliPinned.themeOverride, makeTestProfile(),
                               pinned.config, cliPinned, pinned.diagnostics);
            cliWin1.show();
            QVERIFY(QTest::qWaitForWindowExposed(&cliWin1));
            TerminalWidget *cliTerm1 = activeTerm(cliWin1);
            QVERIFY(cliTerm1 != nullptr);
            cliTerm1->setFocus();
            sendKey(cliTerm1, Qt::Key_N, kLogicalCtrlMod | Qt::ShiftModifier);
            MainWindow *cliWin2 = findOtherWindow({&cliWin1});
            QVERIFY(cliWin2 != nullptr);
            QCOMPARE(cliWin2->terminalTheme(), ThemeId::Ollie);
            cliWin2->reloadConfig();
            QCOMPARE(cliWin1.terminalTheme(), ThemeId::Ollie);
            QCOMPARE(cliWin2->terminalTheme(), ThemeId::Ollie);
            cliWin2->close(); cliWin1.close();
            QCoreApplication::processEvents();
        }
    }

    void testWatcherFaultRecoveryDefaultDeleteAndFatalManualCancel() {
        // 1. Oversized write -> sibling write suppressed -> restoring exact prior H1 bytes recovers.
        const QString watchDir = m_tempDir.filePath(QStringLiteral("watcher-fault"));
        QVERIFY(QDir().mkpath(watchDir));
        const QString cfgPath = QDir(watchDir).filePath(QStringLiteral("config.toml"));
        const QByteArray h1Bytes = "[config]\nauto_reload = true\n[font]\nsize = 12.0\n";
        QVERIFY(writeFileBytes(cfgPath, h1Bytes));

        CliConfigOverrides cli;
        cli.configPath = cfgPath;
        const ConfigLoadResult initRes = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!initRes.fatalError);
        AppConfigWatcher watcher(cli);
        QSignalSpy spy(&watcher, &AppConfigWatcher::autoReloadTriggered);
        watcher.configure(cfgPath, true, initRes.contentSha256, initRes.config);
        QVERIFY(watcher.isActive());

        QVERIFY(writeFileBytes(cfgPath, QByteArray(kMaxConfigFileBytes + 128, '#')));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 1500);
        const auto oversizeRes = spy.at(0).at(0).value<ConfigLoadResult>();
        QVERIFY(oversizeRes.fatalError);
        QVERIFY(hasDiag(oversizeRes.diagnostics, QStringLiteral("config.file.oversized"), DiagnosticSeverity::Error));
        QCOMPARE(oversizeRes.config->font.size, 12.0);

        QVERIFY(writeFileBytes(QDir(watchDir).filePath(QStringLiteral("session.json")), R"({"windows":[]})"));
        QTest::qWait(400);
        QCOMPARE(spy.count(), 1);

        QVERIFY(atomicWriteFile(cfgPath, h1Bytes));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 1500);
        const auto recoveredRes = spy.at(1).at(0).value<ConfigLoadResult>();
        QVERIFY(!recoveredRes.fatalError);
        QVERIFY(recoveredRes.diagnostics.isEmpty());
        QCOMPARE(recoveredRes.config->font.size, 12.0);

        // 2. Deleting optional default config reloads defaults with zero config.file.missing warnings.
        const QString optDir = m_tempDir.filePath(QStringLiteral("watcher-optional"));
        QVERIFY(QDir().mkpath(optDir));
        const QString optPath = QDir(optDir).filePath(QStringLiteral("config.toml"));
        QVERIFY(writeFileBytes(optPath, "[config]\nauto_reload = true\n[font]\nsize = 15.0\n"));
        const ScopedEnvVar cfgEnv("GHOSTTY_UNION_CONFIG_PATH", optPath);

        const CliConfigOverrides emptyCli;
        const ConfigLoadResult optInit = loadAppConfig(emptyCli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!optInit.fatalError);
        AppConfigWatcher optWatcher(emptyCli);
        QSignalSpy optSpy(&optWatcher, &AppConfigWatcher::autoReloadTriggered);
        optWatcher.configure(optPath, true, optInit.contentSha256, optInit.config);
        QVERIFY(QFile::remove(optPath));
        QTRY_COMPARE_WITH_TIMEOUT(optSpy.count(), 1, 1500);
        const auto deletedRes = optSpy.at(0).at(0).value<ConfigLoadResult>();
        QVERIFY(!deletedRes.fatalError && !deletedRes.fileExisted);
        QVERIFY(!hasDiag(deletedRes.diagnostics, QStringLiteral("config.file.missing"), DiagnosticSeverity::Warning));
        QCOMPARE(deletedRes.config->font.size, 10.5);

        QVERIFY(writeFileBytes(QDir(optDir).filePath(QStringLiteral("update-state.json")), "{}"));
        QTest::qWait(400);
        QCOMPARE(optSpy.count(), 1);

        // 3. Manual fatal reload cancels armed debounce timer and allows exact prior-byte recovery.
        const QString manDir = m_tempDir.filePath(QStringLiteral("watcher-manual-fatal"));
        QVERIFY(QDir().mkpath(manDir));
        const QString manPath = QDir(manDir).filePath(QStringLiteral("config.toml"));
        const QByteArray manGood =
            "[config]\nauto_reload = true\n[telemetry]\nvisible = false\n"
            "[window]\nconfirm_window_close_session = false\n[font]\nsize = 11.5\n";
        QVERIFY(writeFileBytes(manPath, manGood));

        CliConfigOverrides manCli;
        manCli.configPath = manPath;
        const ConfigLoadResult manInit = loadAppConfig(manCli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!manInit.fatalError);
        AppConfigWatcher manWatcher(manCli);
        QSignalSpy manSpy(&manWatcher, &AppConfigWatcher::autoReloadTriggered);
        manWatcher.configure(manPath, true, manInit.contentSha256, manInit.config);

        MainWindow manWin(m_tempDir.path(), nullptr, std::nullopt, makeTestProfile(),
                          manInit.config, manCli, manInit.diagnostics, &manWatcher);
        manWin.show();
        QVERIFY(QTest::qWaitForWindowExposed(&manWin));
        QVERIFY(writeFileBytes(manPath, QByteArray(kMaxConfigFileBytes + 64, '#')));
        QCoreApplication::processEvents();
        manWin.reloadConfig();
        QVERIFY(manWin.configBanner()->isVisible());
        QCOMPARE(manWin.configBanner()->highestSeverity(), DiagnosticSeverity::Error);
        QCOMPARE(manWatcher.reloadEpoch(), uint64_t{1});
        QTest::qWait(400);
        QCOMPARE(manSpy.count(), 0);

        QVERIFY(atomicWriteFile(manPath, manGood));
        QTRY_COMPARE_WITH_TIMEOUT(manSpy.count(), 1, 1500);
        QVERIFY(!manSpy.at(0).at(0).value<ConfigLoadResult>().fatalError);
        manWin.close();
        QCoreApplication::processEvents();
    }

    void testCustomPaddingKittyImageRenderHitboxAndDragSelection() {
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults(TargetOs::Linux));
        cfg->terminal.paddingX = 32;
        cfg->terminal.paddingY = 24;

        TerminalWidget term(m_tempDir.path(), nullptr, /*startShell=*/false, {}, makeTestProfile(), cfg);
        term.resize(640, 360);
        term.show();
        QVERIFY(QTest::qWaitForWindowExposed(&term));
        QCOMPARE(term.activeViewportOffset(), QPoint(32, 24));

        const int cw = term.cellSize().width();
        const int ch = term.cellSize().height();
        const QByteArray magentaB64 = encodePngBase64(cw * 2, ch, QColor(0xFF, 0x00, 0xCC));
        term.feedVtBytes("\x1b[?25l\x1b[1;1H\x1b_Ga=T,f=100,i=42,c=2,r=1,C=1,q=2;" + magentaB64 + "\x1b\\");
        QCOMPARE(term.visibleImagePlacementCount(), 1);

        const QPointF cell00(32.0 + cw * 0.5, 24.0 + ch * 0.5);
        const QImage grab = term.grab().toImage();
        const qreal dpr = grab.devicePixelRatio();
        const QColor px = grab.pixelColor(static_cast<int>(std::lround(cell00.x() * dpr)),
                                          static_cast<int>(std::lround(cell00.y() * dpr)));
        QVERIFY2(px.red() > 200 && px.blue() > 150 && px.green() < 45,
                 qPrintable(QStringLiteral("Expected magenta image pixel at padded cell (0,0), got %1").arg(px.name())));

        sendMouse(&term, QEvent::MouseMove, cell00, Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
        QVERIFY(term.hasHoveredImage());
        sendMouse(&term, QEvent::MouseMove, QPointF(6.0 + cw * 0.5, 4.0 + ch * 0.5),
                  Qt::NoButton, Qt::NoButton, Qt::ControlModifier);
        QVERIFY(!term.hasHoveredImage());

        // Drag selection under custom padding_x=32 aligns accurately with cell boundaries.
        term.feedVtBytes("\x1b[2;1H0123456789");
        const QPointF startPos(32.0 + 1.0 * cw + 1.0, 24.0 + 1.0 * ch + ch * 0.5);
        const QPointF endPos(32.0 + 4.0 * cw + cw * 0.8, 24.0 + 1.0 * ch + ch * 0.5);
        sendMouse(&term, QEvent::MouseButtonPress, startPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        sendMouse(&term, QEvent::MouseMove, endPos, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        sendMouse(&term, QEvent::MouseButtonRelease, endPos, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        term.copySelection();
        QCOMPARE(QApplication::clipboard()->text(QClipboard::Clipboard), QStringLiteral("1234"));
    }

    void testScrollbackHighWaterMarkAndAltScreenCursorBlink() {
        auto cfg = std::make_shared<AppConfig>(*AppConfig::defaults(TargetOs::Linux));
        cfg->terminal.scrollbackMaxLines = 50000;
        cfg->terminal.cursorBlink = true;
        cfg->terminal.cursorStyle = CursorStyle::Block;
        TerminalWidget term(m_tempDir.path(), nullptr, /*startShell=*/false, {}, makeTestProfile(), cfg);
        term.resize(800, 480);

        // 1. Lower-then-raise below applied high-water mark preserves full retained scrollback.
        QByteArray bulkLines;
        bulkLines.reserve(5000 * 16);
        for (int i = 0; i < 5000; ++i) bulkLines.append("sb-line-" + QByteArray::number(i) + "\r\n");
        term.feedVtBytes(bulkLines);
        QVERIFY(term.scrollbarState().total >= 5000);

        auto lowCfg = std::make_shared<AppConfig>(*cfg);
        lowCfg->terminal.scrollbackMaxLines = 10;
        lowCfg->terminal.scrollbackMaxBytes = 4096;
        lowCfg->terminal.kittyImageStorageLimitMb = 16;
        term.applyConfig(lowCfg, false);
        QVERIFY(term.scrollbarState().total >= 5000);

        auto midCfg = std::make_shared<AppConfig>(*lowCfg);
        midCfg->terminal.scrollbackMaxLines = 20;
        midCfg->terminal.scrollbackMaxBytes = 8192;
        midCfg->terminal.kittyImageStorageLimitMb = 32;
        term.applyConfig(midCfg, false);
        QVERIFY(term.scrollbarState().total >= 5000);

        // 2. Alt-screen steady cursor with cursor_blink=true survives unrelated font-size reload.
        term.feedVtBytes("\x1b[?1049h\x1b[2 q\x1b[?12l");
        QCOMPARE(term.renderCursorForTesting().blinking, false);
        auto fontCfg = std::make_shared<AppConfig>(*midCfg);
        fontCfg->font.size = 13.0;
        term.applyConfig(fontCfg, false);
        QCOMPARE(term.renderCursorForTesting().blinking, false);
        term.feedVtBytes("\x1b[?1049l");

        // 3. Alt-screen blinking cursor with cursor_blink=false survives cursor_style reload.
        auto steadyBarCfg = std::make_shared<AppConfig>(*fontCfg);
        steadyBarCfg->terminal.cursorStyle = CursorStyle::Bar;
        steadyBarCfg->terminal.cursorBlink = false;
        term.applyConfig(steadyBarCfg, false);
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BAR);
        QCOMPARE(term.renderCursorForTesting().blinking, false);

        term.feedVtBytes("\x1b[?1049h\x1b[1 q");
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BLOCK);
        QCOMPARE(term.renderCursorForTesting().blinking, true);
        auto underlineCfg = std::make_shared<AppConfig>(*steadyBarCfg);
        underlineCfg->terminal.cursorStyle = CursorStyle::Underline;
        term.applyConfig(underlineCfg, false);
        QCOMPARE(term.renderCursorForTesting().visual_style, GHOSTTY_CURSOR_STYLE_BLOCK);
        QCOMPARE(term.renderCursorForTesting().blinking, true);
        term.feedVtBytes("\x1b[?1049l");
    }

private:
    QTemporaryDir m_tempDir;
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

QTEST_MAIN(ConfigReloadTest)
#include "config_reload_test.moc"
