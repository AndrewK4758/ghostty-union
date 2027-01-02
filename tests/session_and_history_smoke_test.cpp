#include "MainWindow.h"
#include "PaneHistory.h"
#include "SessionState.h"
#include "ShellProfile.h"
#include "SmokeTestCommon.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"
#include "UpdateChecker.h"

#include <QAbstractButton>
#include <QApplication> // IWYU pragma: keep
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <algorithm>
#include <memory>

namespace {

using GhosttyUnionTest::kLiveShellTimeoutMs;
using GhosttyUnionTest::kPhysicalCtrlMod;
using GhosttyUnionTest::kNewTabShortcutMods;
using GhosttyUnionTest::kCloseTabShortcutMods;

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

class SessionAndHistorySmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        QVERIFY(GhosttyUnionTest::initSmokeTestIsolation(g_shellIsolation));
    }

    [[maybe_unused]] static void cleanupTestCase() {
        GhosttyUnionTest::cleanupSmokeTestIsolation(g_shellIsolation);
    }

    [[maybe_unused]] static void testSessionStateJsonAndSplitTreeRestore() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString dirA = QDir(rootTmp.path()).filePath(QStringLiteral("alpha"));
        const QString dirB = QDir(rootTmp.path()).filePath(QStringLiteral("beta"));
        const QString dirC = QDir(rootTmp.path()).filePath(QStringLiteral("gamma"));
        QVERIFY(QDir().mkpath(dirA));
        QVERIFY(QDir().mkpath(dirB));
        QVERIFY(QDir().mkpath(dirC));

        // Missing directory falls back to home
        const QString missingDir = QDir(rootTmp.path()).filePath(QStringLiteral("does-not-exist"));
        QCOMPARE(resolveRestoredCwd(missingDir), QDir::homePath());
        QCOMPARE(resolveRestoredCwd(dirA), QFileInfo(dirA).absoluteFilePath());

        // Build nested horizontal + vertical split tree across 2 tabs
        SessionSplitNode leafA{SessionSplitNode::Type::Terminal, dirA, false, Qt::Horizontal, {}, {}};
        SessionSplitNode leafB{SessionSplitNode::Type::Terminal, dirB, true, Qt::Horizontal, {}, {}};
        SessionSplitNode leafC{SessionSplitNode::Type::Terminal, dirC, false, Qt::Horizontal, {}, {}};

        SessionSplitNode rightVert;
        rightVert.type = SessionSplitNode::Type::Split;
        rightVert.orientation = Qt::Vertical;
        rightVert.ratios = {0.35, 0.65};
        rightVert.children = {leafB, leafC};

        SessionSplitNode tab0Root;
        tab0Root.type = SessionSplitNode::Type::Split;
        tab0Root.orientation = Qt::Horizontal;
        tab0Root.ratios = {0.4, 0.6};
        tab0Root.children = {leafA, rightVert};

        SessionTabState tab0;
        tab0.customTitle = QStringLiteral("Workspace");
        tab0.zoomed = false;
        tab0.root = tab0Root;

        SessionTabState tab1;
        tab1.customTitle = QStringLiteral("Logs");
        tab1.root = SessionSplitNode{SessionSplitNode::Type::Terminal, dirC, true, Qt::Horizontal, {}, {}};

        SessionWindowState winState;
        winState.activeTabIndex = 0;
        winState.tabs = {tab0, tab1};

        SessionState session;
        session.version = 1;
        session.windows = {winState};

        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        QVERIFY(saveToFile(session, sessionPath));

        const auto loaded = loadFromFile(sessionPath);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->windows.size(), 1);
        QCOMPARE(loaded->windows[0].tabs.size(), 2);
        QCOMPARE(loaded->windows[0].tabs[0].customTitle, QStringLiteral("Workspace"));
        QCOMPARE(loaded->windows[0].tabs[0].terminalCount(), 3);
        QCOMPARE(loaded->windows[0].tabs[0].root.orientation, Qt::Horizontal);
        QCOMPARE(loaded->windows[0].tabs[0].root.children.size(), 2);
        QCOMPARE(loaded->windows[0].tabs[0].root.children[1].orientation, Qt::Vertical);

        // Restore into a real MainWindow and verify tabs, splits, custom titles, active pane, and CWDs
        MainWindow restoredWin(loaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
        restoredWin.resize(1000, 700);
        restoredWin.show();
        QCoreApplication::processEvents();

        auto *tabs = restoredWin.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Workspace"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("Logs"));

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 != nullptr);
        QCOMPARE(pane0->terminalCount(), 3);
        QVERIFY(pane0->activeTerminal() != nullptr);
        QCOMPARE(pane0->activeTerminal()->currentWorkingDirectory(), QFileInfo(dirB).absoluteFilePath());

        // Capture back and verify round-trip topology
        const SessionWindowState recaptured = restoredWin.captureSessionState();
        QCOMPARE(recaptured.tabs.size(), 2);
        QCOMPARE(recaptured.tabs[0].customTitle, QStringLiteral("Workspace"));
        QCOMPARE(recaptured.tabs[0].terminalCount(), 3);
        QCOMPARE(recaptured.tabs[0].root.type, SessionSplitNode::Type::Split);
        QCOMPARE(recaptured.tabs[0].root.orientation, Qt::Horizontal);
        QCOMPARE(recaptured.tabs[0].root.children[1].type, SessionSplitNode::Type::Split);
        QCOMPARE(recaptured.tabs[0].root.children[1].orientation, Qt::Vertical);
        QCOMPARE(recaptured.tabs[1].customTitle, QStringLiteral("Logs"));
    }

    [[maybe_unused]] static void testSessionSaveModalSingleAndMultiWindowArray() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString dir1 = QDir(rootTmp.path()).filePath(QStringLiteral("win1"));
        const QString dir2 = QDir(rootTmp.path()).filePath(QStringLiteral("win2"));
        QVERIFY(QDir().mkpath(dir1));
        QVERIFY(QDir().mkpath(dir2));

        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QByteArray prevEnv = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        auto restoreEnv = qScopeGuard([&prevEnv]() {
            if (prevEnv.isEmpty()) {
                qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            } else {
                qputenv("GHOSTTY_UNION_SESSION_PATH", prevEnv);
            }
            MainWindow::resetMultiWindowSessionSavedFlagForTesting();
        });
        MainWindow::resetMultiWindowSessionSavedFlagForTesting();

        // 1. Single window: Cancel keeps window open and does not create session file
        {
            MainWindow win(dir1, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win.show();
            QCoreApplication::processEvents();

            win.requestCloseWithSessionPrompt();
            auto *modal = win.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal != nullptr);
            QVERIFY(modal->isVisible());

            auto *cancelBtn = modal->findChild<QPushButton *>(QStringLiteral("sessionSaveCancelButton"));
            QVERIFY(cancelBtn != nullptr);
            cancelBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!modal->isVisible());
            QVERIFY(win.isVisible());
            QVERIFY(!QFile::exists(sessionPath));

            // 2. Single window: Save & Close writes 1-window session and closes
            win.requestCloseWithSessionPrompt();
            QVERIFY(modal->isVisible());
            auto *saveBtn = modal->findChild<QPushButton *>(QStringLiteral("sessionSaveConfirmButton"));
            QVERIFY(saveBtn != nullptr);
            QCOMPARE(saveBtn->text(), QStringLiteral("Save && Close"));
            saveBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win.isVisible());
            const auto saved = loadFromFile(sessionPath);
            QVERIFY(saved.has_value());
            QCOMPARE(saved->windows.size(), 1);
            QCOMPARE(saved->windows[0].tabs.size(), 1);
            QCOMPARE(saved->windows[0].tabs[0].root.cwd, QFileInfo(dir1).absoluteFilePath());
        }

        // 3. Multiple open windows: prompt offers Save All (2) and writes a 2-window array
        QVERIFY(clearSessionFile(sessionPath));
        MainWindow::resetMultiWindowSessionSavedFlagForTesting();
        {
            MainWindow win1(dir1, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            MainWindow win2(dir2, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win1.show();
            win2.show();
            QCoreApplication::processEvents();

            QCOMPARE(MainWindow::openWindows().size(), 2);

            win1.requestCloseWithSessionPrompt();
            auto *modal1 = win1.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal1 != nullptr);
            QVERIFY(modal1->isVisible());

            auto *saveAllBtn = modal1->findChild<QPushButton *>(QStringLiteral("sessionSaveConfirmButton"));
            QVERIFY(saveAllBtn != nullptr);
            QCOMPARE(saveAllBtn->text(), QStringLiteral("Save All (2)"));
            saveAllBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win1.isVisible());
            const auto saved = loadFromFile(sessionPath);
            QVERIFY(saved.has_value());
            QCOMPARE(saved->windows.size(), 2);

            // Closing win2 with Don't Save preserves the 2-window array
            win2.requestCloseWithSessionPrompt();
            auto *modal2 = win2.findChild<QWidget *>(QStringLiteral("sessionSaveModal"));
            QVERIFY(modal2 != nullptr);
            QVERIFY(modal2->isVisible());
            auto *skipBtn = modal2->findChild<QPushButton *>(QStringLiteral("sessionSaveSkipButton"));
            QVERIFY(skipBtn != nullptr);
            skipBtn->click();
            QCoreApplication::processEvents();

            QVERIFY(!win2.isVisible());
            const auto afterSkip = loadFromFile(sessionPath);
            QVERIFY(afterSkip.has_value());
            QCOMPARE(afterSkip->windows.size(), 2);
        }
    }

    [[maybe_unused]] static void testPaneHistoryCoreAndCrossPlatformBootstrap() {
        using namespace GhosttyUnionHistory;
        using namespace GhosttyUnionSession;

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString histDir = QDir(tmp.path()).filePath(QStringLiteral("hist-store"));
        const QByteArray prevHistEnv = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHistEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());
        auto restoreHistEnv = qScopeGuard([&]() {
            if (hadHistEnv) {
                qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHistEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            }
        });

        QCOMPARE(QDir::cleanPath(historyDirectory()), QDir::cleanPath(histDir));

        const QString id1 = generatePaneId();
        const QString id2 = generatePaneId();
        QVERIFY(id1 != id2);
        QVERIFY(isValidPaneId(id1));
        QVERIFY(isValidPaneId(QStringLiteral("0123456789abcdef-1234")));
        QVERIFY(!isValidPaneId(QString()));
        QVERIFY(!isValidPaneId(QStringLiteral("short")));
        QVERIFY(!isValidPaneId(QStringLiteral("../escape")));
        QVERIFY(!isValidPaneId(QStringLiteral("abc/12345678")));
        QVERIFY(!isValidPaneId(QStringLiteral("1234567890!abcdef")));
        QVERIFY(!isValidPaneId(QStringLiteral("--------")));

        const QString p1 = ensureHistoryFile(id1);
        QVERIFY(!p1.isEmpty());
        QVERIFY(QFileInfo::exists(p1));
#ifndef Q_OS_WIN
        const QFileDevice::Permissions perms = QFileInfo(p1).permissions();
        QVERIFY(perms.testFlag(QFileDevice::ReadOwner));
        QVERIFY(perms.testFlag(QFileDevice::WriteOwner));
        QVERIFY(!perms.testFlag(QFileDevice::ReadGroup));
        QVERIFY(!perms.testFlag(QFileDevice::ReadOther));
#endif
        {
            QFile f(p1);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QVERIFY(f.write("echo first\n") == 11);
        }
        // Re-ensuring an existing file must never truncate saved history
        QCOMPARE(ensureHistoryFile(id1), p1);
        {
            QFile f(p1);
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), QByteArrayLiteral("echo first\n"));
        }

        // Removing pane history deletes both .history and .history.LOCK
        {
            QFile lockFile(p1 + QStringLiteral(".LOCK"));
            QVERIFY(lockFile.open(QIODevice::WriteOnly));
        }
        QVERIFY(removePaneHistory(id1));
        QVERIFY(!QFileInfo::exists(p1));
        QVERIFY(!QFileInfo::exists(p1 + QStringLiteral(".LOCK")));

        // Wrappers are idempotent and preserve Ghostty/bash semantics without duplication
        const QString zshDir = ensureZshWrapperDir();
        QVERIFY(!zshDir.isEmpty());
        QCOMPARE(ensureZshWrapperDir(), zshDir);
        const QString zshEnvPath = QDir(zshDir).filePath(QStringLiteral(".zshenv"));
        {
            QFile f(zshEnvPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray zData = f.readAll();
            QVERIFY(zData.contains("GHOSTTY_UNION_PANE_HISTFILE"));
            QVERIFY(zData.contains("fc' '-p'"));
            QVERIFY(zData.contains("SHARE_HISTORY"));
        }

        const QString bashRcPath = ensureBashRcFile();
        QVERIFY(!bashRcPath.isEmpty());
        QCOMPARE(ensureBashRcFile(), bashRcPath);
        {
            QFile f(bashRcPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray bData = f.readAll();
            QVERIFY(bData.contains("GHOSTTY_UNION_PANE_HISTFILE"));
            QVERIFY(bData.contains("PROMPT_COMMAND"));
            QVERIFY(!bData.contains("history -r"));
        }

        // Pruning respects keepIds, age threshold, and .shell-init directory
        const QString pKeep = ensureHistoryFile(id1);
        const QString pDrop = ensureHistoryFile(id2);
        QVERIFY(!pKeep.isEmpty() && !pDrop.isEmpty());
        QCOMPARE(pruneHistoryFiles({id1}, /*minAgeSeconds=*/3600), 0);
        QVERIFY(QFileInfo::exists(pDrop));
        QCOMPARE(pruneHistoryFiles({id1}, /*minAgeSeconds=*/0), 1);
        QVERIFY(QFileInfo::exists(pKeep));
        QVERIFY(!QFileInfo::exists(pDrop));
        QVERIFY(QFileInfo::exists(zshEnvPath));
        QVERIFY(QFileInfo::exists(bashRcPath));
        QCOMPARE(removeSpecificPaneHistories({id1, id2}, {id1}), 0);
        QCOMPARE(removeSpecificPaneHistories({id1}, {}), 1);
        QVERIFY(!QFileInfo::exists(pKeep));

        // Cross-platform PowerShell & cmd command-line builder checks
        QVERIFY(isPowerShellExecutable(QStringLiteral("pwsh")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("pwsh.exe")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("C:\\Program Files\\PowerShell\\7\\pwsh.exe")));
        QVERIFY(isPowerShellExecutable(QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe")));
        QVERIFY(!isPowerShellExecutable(QStringLiteral("C:\\Windows\\System32\\cmd.exe")));
        QVERIFY(!isPowerShellExecutable(QStringLiteral("/bin/zsh")));

        const QString psCmd = buildWindowsShellCommandLine(
            QString(), QStringLiteral("C:/Program Files/PowerShell/7/pwsh.exe"), true);
        QVERIFY(psCmd.contains(QLatin1String("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\"")));
        QVERIFY(psCmd.contains(QLatin1String(" -NoExit -Command \"")));
        QVERIFY(psCmd.contains(QLatin1String("Set-PSReadLineOption -HistorySavePath $__gu_h -HistorySaveStyle SaveIncrementally")));

        QCOMPARE(
            buildWindowsShellCommandLine(QString(), QStringLiteral("C:/Windows/System32/cmd.exe"), true),
            QStringLiteral("\"C:\\Windows\\System32\\cmd.exe\""));
        QCOMPARE(
            buildWindowsShellCommandLine(QStringLiteral("pwsh.exe -NoLogo"), QStringLiteral("pwsh.exe"), true),
            QStringLiteral("pwsh.exe -NoLogo"));
        QCOMPARE(
            buildWindowsShellCommandLine(QString(), QStringLiteral("C:/pwsh.exe"), false),
            QStringLiteral("\"C:\\pwsh.exe\""));

        // SessionState paneId round-trip, validation, and cross-tab deduplication
        SessionState s;
        s.version = 1;
        const QString paneIdA = generatePaneId();
        const QString paneIdB = generatePaneId();
        SessionSplitNode leafA{SessionSplitNode::Type::Terminal, tmp.path(), true, Qt::Horizontal, {}, {}, paneIdA};
        SessionSplitNode leafB{SessionSplitNode::Type::Terminal, tmp.path(), false, Qt::Horizontal, {}, {}, paneIdB};
        SessionTabState t0;
        t0.root = SessionSplitNode{SessionSplitNode::Type::Split, QString(), false, Qt::Horizontal, {0.5, 0.5}, {leafA, leafB}, {}};
        SessionWindowState w0;
        w0.tabs = {t0};
        s.windows = {w0};

        const auto parsed = fromJson(toJson(s));
        QVERIFY(parsed.has_value());
        const QSet<QString> ids = collectPaneIds(*parsed);
        QCOMPARE(ids.size(), 2);
        QVERIFY(ids.contains(paneIdA));
        QVERIFY(ids.contains(paneIdB));

        // Duplicate paneId across tabs must be deduplicated cleanly
        QJsonObject dupJson = toJson(s);
        QJsonArray winArr = dupJson.value(QStringLiteral("windows")).toArray();
        QJsonObject winObj = winArr[0].toObject();
        QJsonArray tabsArr = winObj.value(QStringLiteral("tabs")).toArray();
        QJsonObject dupTab;
        dupTab.insert(QStringLiteral("splitTree"), QJsonObject{
            {QStringLiteral("type"), QStringLiteral("terminal")},
            {QStringLiteral("cwd"), tmp.path()},
            {QStringLiteral("paneId"), paneIdA},
        });
        tabsArr.append(dupTab);
        winObj.insert(QStringLiteral("tabs"), tabsArr);
        winArr[0] = winObj;
        dupJson.insert(QStringLiteral("windows"), winArr);
        const auto deduped = fromJson(dupJson);
        QVERIFY(deduped.has_value());
        QCOMPARE(deduped->windows[0].tabs[0].root.children[0].paneId, paneIdA);
        QVERIFY(deduped->windows[0].tabs[1].root.paneId.isEmpty());
    }

    [[maybe_unused]] static void testPerPaneIsolatedShellHistoryLiveAndSessionRestore() {
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QString histDir = QDir(rootTmp.path()).filePath(QStringLiteral("pane-history"));

        const QByteArray prevSess = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        const bool hadSess = qEnvironmentVariableIsSet("GHOSTTY_UNION_SESSION_PATH");
        const QByteArray prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        const QByteArray prevShell = qgetenv("GHOSTTY_UNION_SHELL");
        const bool hadShell = qEnvironmentVariableIsSet("GHOSTTY_UNION_SHELL");

        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());

        auto restoreAllEnv = qScopeGuard([&]() {
            if (hadSess) qputenv("GHOSTTY_UNION_SESSION_PATH", prevSess); else qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist); else qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            if (hadShell) qputenv("GHOSTTY_UNION_SHELL", prevShell); else qunsetenv("GHOSTTY_UNION_SHELL");
        });

#ifndef Q_OS_WIN
        const QString fakeHome = QDir(rootTmp.path()).filePath(QStringLiteral("home"));
        QVERIFY(QDir().mkpath(fakeHome));
        const QByteArray prevHome = qgetenv("HOME");
        const QByteArray prevZdot = qgetenv("ZDOTDIR");
        const bool hadZdot = qEnvironmentVariableIsSet("ZDOTDIR");
        qputenv("HOME", fakeHome.toUtf8());
        qputenv("ZDOTDIR", fakeHome.toUtf8());
        auto restoreHomeEnv = qScopeGuard([&]() {
            qputenv("HOME", prevHome);
            if (hadZdot) qputenv("ZDOTDIR", prevZdot); else qunsetenv("ZDOTDIR");
        });

        const QString globalZshHist = QDir(fakeHome).filePath(QStringLiteral(".zsh_history"));
        const QString globalBashHist = QDir(fakeHome).filePath(QStringLiteral(".bash_history"));
        {
            QFile zHist(globalZshHist);
            QVERIFY(zHist.open(QIODevice::WriteOnly));
            QVERIFY(zHist.write("echo __GLOBAL_ZSH_LEAK__\n") > 0);
            QFile zRc(QDir(fakeHome).filePath(QStringLiteral(".zshrc")));
            QVERIFY(zRc.open(QIODevice::WriteOnly));
            QVERIFY(zRc.write("HISTFILE=\"$HOME/.zsh_history\"\nHISTSIZE=5000\nSAVEHIST=5000\nsetopt SHARE_HISTORY\nPS1=\"ZTEST> \"\n") > 0);

            QFile bHist(globalBashHist);
            QVERIFY(bHist.open(QIODevice::WriteOnly));
            QVERIFY(bHist.write("echo __GLOBAL_BASH_LEAK__\n") > 0);
            QFile bRc(QDir(fakeHome).filePath(QStringLiteral(".bashrc")));
            QVERIFY(bRc.open(QIODevice::WriteOnly));
            QVERIFY(bRc.write("HISTFILE=\"$HOME/.bash_history\"\nHISTSIZE=5000\nPS1=\"BTEST> \"\n") > 0);
        }

        const QStringList candidateShells = {
            QStandardPaths::findExecutable(QStringLiteral("zsh")),
            QStandardPaths::findExecutable(QStringLiteral("bash")),
        };
        int shellsTested = 0;
        for (const QString &shellExe : candidateShells) {
            if (shellExe.isEmpty()) {
                continue;
            }
            ++shellsTested;
            const QString tag = QFileInfo(shellExe).fileName().toUpper();
            qputenv("GHOSTTY_UNION_SHELL", shellExe.toUtf8());
            QVERIFY(clearSessionFile(sessionPath));

            QString paneIdA;
            QString paneIdB;
            QString histPathA;
            QString histPathB;
            const QString cmdA = QStringLiteral("echo __ISO_A_%1__").arg(tag);
            const QString cmdB = QStringLiteral("echo __ISO_B_%1__").arg(tag);

            {
                MainWindow win1(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
                win1.resize(960, 620);
                win1.show();
                QVERIFY(QTest::qWaitForWindowExposed(&win1));
                win1.activateWindow();

                auto *tabs1 = win1.findChild<QTabWidget *>();
                QVERIFY(tabs1 != nullptr);
                auto *pane1 = qobject_cast<TerminalTabPane *>(tabs1->widget(0));
                QVERIFY(pane1 && pane1->activeTerminal());
                TerminalWidget *termA = pane1->activeTerminal();
                QTRY_VERIFY_WITH_TIMEOUT(termA->hasFocus(), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(termA->historyFilePath()), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termA->plainTextSnapshot().contains(QLatin1Char('>')),
                    kLiveShellTimeoutMs);
                QTest::qWait(80);

                // Run a command only in Pane A
                QTest::keyClicks(termA, cmdA);
                QTest::keyClick(termA, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termA->plainTextSnapshot().contains(QStringLiteral("__ISO_A_%1__").arg(tag)),
                    kLiveShellTimeoutMs);
                QTRY_VERIFY2_WITH_TIMEOUT(
                    QFileInfo(termA->historyFilePath()).size() > 0,
                    qPrintable(QStringLiteral("shell=%1 histPath=%2 size=%3 snap=%4")
                                   .arg(shellExe,
                                        termA->historyFilePath(),
                                        QString::number(QFileInfo(termA->historyFilePath()).size()),
                                        termA->plainTextSnapshot())),
                    kLiveShellTimeoutMs);

                // Split into Pane B: Up-Arrow must NOT see Pane A or global history
                pane1->splitActive(Qt::Horizontal);
                TerminalWidget *termB = pane1->activeTerminal();
                QVERIFY(termB && termB != termA);
                QTRY_VERIFY_WITH_TIMEOUT(termB->hasFocus(), 2000);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termB->plainTextSnapshot().contains(QLatin1Char('>')),
                    kLiveShellTimeoutMs);
                QTest::qWait(80);

                QTest::keyClicks(termB, cmdB);
                QTest::keyClick(termB, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    termB->plainTextSnapshot().contains(QStringLiteral("__ISO_B_%1__").arg(tag)),
                    kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(termB->historyFilePath()).size() > 0, kLiveShellTimeoutMs);
                QVERIFY(!termB->plainTextSnapshot().contains(QStringLiteral("__ISO_A_%1__").arg(tag)));
                QVERIFY(!termB->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));

                // Open an unsaved split C, verify file exists, then close C -> its .history must be deleted
                pane1->splitActive(Qt::Vertical);
                TerminalWidget *termC = pane1->activeTerminal();
                QVERIFY(termC && termC != termA && termC != termB);
                const QString histPathC = termC->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathC), 2000);
                QTest::keyClicks(termC, QStringLiteral("exit"));
                QTest::keyClick(termC, Qt::Key_Return);
                QTRY_COMPARE_WITH_TIMEOUT(pane1->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(histPathC), 2000);

                paneIdA = termA->paneId();
                paneIdB = termB->paneId();
                histPathA = termA->historyFilePath();
                histPathB = termB->historyFilePath();

                QVERIFY(win1.saveSessionLayout(false, QString()));
            }

            // After closing saved window, both pane history files remain intact
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(QFileInfo::exists(histPathB));

            const auto reloaded = loadFromFile(sessionPath);
            QVERIFY(reloaded.has_value());
            QCOMPARE(collectPaneIds(*reloaded), QSet<QString>({paneIdA, paneIdB}));

            MainWindow win2(reloaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win2.resize(960, 620);
            win2.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win2));
            win2.activateWindow();

            auto *tabs2 = win2.findChild<QTabWidget *>();
            QVERIFY(tabs2 != nullptr);
            auto *pane2 = qobject_cast<TerminalTabPane *>(tabs2->widget(0));
            QVERIFY(pane2 != nullptr);
            const QList<TerminalWidget *> restoredTerms = pane2->findChildren<TerminalWidget *>();
            QCOMPARE(restoredTerms.size(), 2);

            TerminalWidget *rA = nullptr;
            TerminalWidget *rB = nullptr;
            for (TerminalWidget *t : restoredTerms) {
                if (t->paneId() == paneIdA) rA = t;
                if (t->paneId() == paneIdB) rB = t;
            }
            QVERIFY(rA != nullptr && rB != nullptr);

            QTRY_VERIFY_WITH_TIMEOUT(rA->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QTRY_VERIFY_WITH_TIMEOUT(rB->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QTest::qWait(80);

            // Restored Pane A: pressing Up Arrow recalls cmdA and never cmdB or global history
            QTest::mouseClick(rA, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTRY_VERIFY_WITH_TIMEOUT(rA->hasFocus(), 2000);
            QTest::keyClick(rA, Qt::Key_Up);
            QTRY_VERIFY_WITH_TIMEOUT(rA->plainTextSnapshot().contains(cmdA), kLiveShellTimeoutMs);
            QVERIFY(!rA->plainTextSnapshot().contains(cmdB));
            QVERIFY(!rA->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));

            // Restored Pane B: pressing Up Arrow recalls cmdB and never cmdA or global history
            QTest::mouseClick(rB, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTRY_VERIFY_WITH_TIMEOUT(rB->hasFocus(), 2000);
            QTest::keyClick(rB, Qt::Key_Up);
            QTRY_VERIFY_WITH_TIMEOUT(rB->plainTextSnapshot().contains(cmdB), kLiveShellTimeoutMs);
            QVERIFY(!rB->plainTextSnapshot().contains(cmdA));
            QVERIFY(!rB->plainTextSnapshot().contains(QStringLiteral("__GLOBAL_")));
            QTest::keyClick(rB, Qt::Key_Return);
            QTest::qWait(80);

            // Closing rB then re-saving layout prunes paneIdB's history file while keeping paneIdA
            QTest::keyClicks(rB, QStringLiteral("exit"));
            QTest::keyClick(rB, Qt::Key_Return);
            QTRY_COMPARE_WITH_TIMEOUT(pane2->findChildren<TerminalWidget *>().size(), 1, kLiveShellTimeoutMs);
            QVERIFY(win2.saveSessionLayout(false, QString()));
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(!QFileInfo::exists(histPathB));
        }
        QVERIFY(shellsTested >= 1);

        // Global shell histories must remain completely untouched
        {
            QFile zHist(globalZshHist);
            QVERIFY(zHist.open(QIODevice::ReadOnly));
            QCOMPARE(zHist.readAll(), QByteArrayLiteral("echo __GLOBAL_ZSH_LEAK__\n"));
            QFile bHist(globalBashHist);
            QVERIFY(bHist.open(QIODevice::ReadOnly));
            QCOMPARE(bHist.readAll(), QByteArrayLiteral("echo __GLOBAL_BASH_LEAK__\n"));
        }
#else
        // Windows: verify cmd.exe suppresses orphan .history files, while history-supported PowerShell
        // persists paneId histories across session save/restore and prunes removed splits.
        qputenv("GHOSTTY_UNION_SHELL", "cmd.exe");
        {
            MainWindow winCmd(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            winCmd.resize(900, 600);
            winCmd.show();
            QVERIFY(QTest::qWaitForWindowExposed(&winCmd));
            auto *paneCmd = qobject_cast<TerminalTabPane *>(winCmd.findChild<QTabWidget *>()->widget(0));
            TerminalWidget *cmdTerm = paneCmd ? paneCmd->activeTerminal() : nullptr;
            QVERIFY(cmdTerm != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(cmdTerm->plainTextSnapshot().contains(QLatin1Char('>')), kLiveShellTimeoutMs);
            QVERIFY(!QFileInfo::exists(cmdTerm->historyFilePath()));
            QTest::keyClicks(cmdTerm, QStringLiteral("exit"));
            QTest::keyClick(cmdTerm, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(!winCmd.isVisible(), kLiveShellTimeoutMs);
        }

        auto canExecutePowerShell = [](const QString &exe) -> bool {
            if (exe.isEmpty()) {
                return false;
            }
            QProcess probe;
            probe.start(exe, {QStringLiteral("-NoLogo"), QStringLiteral("-NoProfile"),
                              QStringLiteral("-Command"), QStringLiteral("exit 0")});
            return probe.waitForStarted(3000) &&
                   probe.waitForFinished(5000) &&
                   probe.exitStatus() == QProcess::NormalExit &&
                   probe.exitCode() == 0;
        };
        QString psExe = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
        if (!canExecutePowerShell(psExe)) {
            psExe = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        }
        if (!psExe.isEmpty()) {
            qputenv("GHOSTTY_UNION_SHELL", psExe.toUtf8());
            QString paneIdA;
            QString paneIdB;
            QString histPathA;
            QString histPathB;
            {
                MainWindow win1(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
                win1.resize(900, 600);
                win1.show();
                QVERIFY(QTest::qWaitForWindowExposed(&win1));
                auto *tabs = win1.findChild<QTabWidget *>();
                auto *pane = qobject_cast<TerminalTabPane *>(tabs->widget(0));
                QVERIFY(pane && pane->activeTerminal());
                TerminalWidget *tA = pane->activeTerminal();
                QTRY_VERIFY_WITH_TIMEOUT(!tA->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                pane->splitActive(Qt::Horizontal);
                TerminalWidget *tB = pane->activeTerminal();
                QVERIFY(tB && tB != tA);
                paneIdA = tA->paneId();
                paneIdB = tB->paneId();
                histPathA = tA->historyFilePath();
                histPathB = tB->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathA) && QFileInfo::exists(histPathB), kLiveShellTimeoutMs);

                // Verify PSReadLine uses isolated per-pane HistorySavePath incrementally
                QTRY_VERIFY_WITH_TIMEOUT(!tB->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                QTest::keyClicks(tB, QStringLiteral("$o = Get-PSReadLineOption; Write-Output ((Split-Path -Leaf $o.HistorySavePath) + '|' + $o.HistorySaveStyle)"));
                QTest::keyClick(tB, Qt::Key_Return);
                QTRY_VERIFY_WITH_TIMEOUT(
                    tB->plainTextSnapshot().contains(QStringLiteral("%1.history|SaveIncrementally").arg(paneIdB)),
                    kLiveShellTimeoutMs);

                // Unsaved split C deleted on exit
                pane->splitActive(Qt::Vertical);
                TerminalWidget *tC = pane->activeTerminal();
                const QString histPathC = tC->historyFilePath();
                QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(histPathC), kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!tC->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
                QTest::keyClicks(tC, QStringLiteral("exit"));
                QTest::keyClick(tC, Qt::Key_Return);
                QTRY_COMPARE_WITH_TIMEOUT(pane->findChildren<TerminalWidget *>().size(), 2, kLiveShellTimeoutMs);
                QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(histPathC), 3000);

                QVERIFY(win1.saveSessionLayout(false, QString()));
            }
            QVERIFY(QFileInfo::exists(histPathA) && QFileInfo::exists(histPathB));

            const auto loaded = loadFromFile(sessionPath);
            QVERIFY(loaded.has_value());
            QCOMPARE(collectPaneIds(*loaded), QSet<QString>({paneIdA, paneIdB}));

            MainWindow win2(loaded->windows[0], nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            win2.resize(900, 600);
            win2.show();
            QVERIFY(QTest::qWaitForWindowExposed(&win2));
            auto *pane2 = qobject_cast<TerminalTabPane *>(win2.findChild<QTabWidget *>()->widget(0));
            QCOMPARE(pane2->findChildren<TerminalWidget *>().size(), 2);
            TerminalWidget *rB = nullptr;
            for (TerminalWidget *t : pane2->findChildren<TerminalWidget *>()) {
                if (t->paneId() == paneIdB) rB = t;
            }
            QVERIFY(rB != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(!rB->plainTextSnapshot().trimmed().isEmpty(), kLiveShellTimeoutMs);
            QTest::mouseClick(rB, Qt::LeftButton, Qt::NoModifier, QPoint(24, 24));
            QTest::keyClicks(rB, QStringLiteral("exit"));
            QTest::keyClick(rB, Qt::Key_Return);
            QTRY_COMPARE_WITH_TIMEOUT(pane2->findChildren<TerminalWidget *>().size(), 1, kLiveShellTimeoutMs);
            QVERIFY(win2.saveSessionLayout(false, QString()));
            QVERIFY(QFileInfo::exists(histPathA));
            QVERIFY(!QFileInfo::exists(histPathB));
        }
#endif
    }

    [[maybe_unused]] static void testUpdateCheckerAndPromptModal() {
        QCOMPARE(GhosttyUnionUpdate::currentVersion(), QStringLiteral(GHOSTTY_UNION_VERSION));

        QVERIFY(GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("v1.1.0")));
        QVERIFY(GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("1.2.3-rc.1")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("v1.0.0;rm -rf /")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("../main")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QStringLiteral("-flag")));
        QVERIFY(!GhosttyUnionUpdate::isSafeReleaseTag(QString()));

        QVERIFY(GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.0.0"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.2.0"), QStringLiteral("v1.1.0")));
        QVERIFY(GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0-rc1"), QStringLiteral("v1.1.0")));
        QVERIFY(!GhosttyUnionUpdate::isUpdateAvailable(QStringLiteral("1.1.0"), QStringLiteral("v1.1.0-rc1")));

        const auto validInfo = GhosttyUnionUpdate::parseGitHubLatestReleaseJson(QByteArray(
            "{\"tag_name\":\"v1.2.0\",\"name\":\"Ghostty Union v1.2.0\","
            "\"html_url\":\"https://github.com/AndrewK4758/ghostty-union/releases/tag/v1.2.0\","
            "\"draft\":false,\"prerelease\":false}"));
        QVERIFY(validInfo.valid);
        QCOMPARE(validInfo.tagName, QStringLiteral("v1.2.0"));
        QCOMPARE(validInfo.normalizedVersion, QStringLiteral("1.2.0"));
        QCOMPARE(validInfo.releaseName, QStringLiteral("Ghostty Union v1.2.0"));
        QCOMPARE(validInfo.htmlUrl, QStringLiteral("https://github.com/AndrewK4758/ghostty-union/releases/tag/v1.2.0"));

        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"draft\":true,\"prerelease\":false}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"draft\":false,\"prerelease\":true}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"../bad\",\"draft\":false,\"prerelease\":false}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(
                     QByteArray("{\"tag_name\":\"v1.2.0\",\"html_url\":\"http://example.com/release\"}"))
                     .valid);
        QVERIFY(!GhosttyUnionUpdate::parseGitHubLatestReleaseJson(QByteArray("{not-json")).valid);

        QTemporaryDir stateDir;
        QVERIFY(stateDir.isValid());
        const bool hadStateEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const QByteArray prevStateEnv = qgetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const auto restoreStateEnv = qScopeGuard([&]() {
            if (hadStateEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", prevStateEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
            }
        });
        const QString statePath = stateDir.filePath(QStringLiteral("update-state.json"));
        qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", statePath.toUtf8());

        const qint64 nowSec = 1797000000;
        QVERIFY(GhosttyUnionUpdate::shouldAutoCheck(GhosttyUnionUpdate::UpdateState{}, nowSec));
        QVERIFY(!GhosttyUnionUpdate::shouldAutoCheck(
            GhosttyUnionUpdate::UpdateState{nowSec - 3600, QString()}, nowSec));
        QVERIFY(GhosttyUnionUpdate::shouldAutoCheck(
            GhosttyUnionUpdate::UpdateState{nowSec - 90000, QString()}, nowSec));

        GhosttyUnionUpdate::UpdateState st;
        st.lastCheckEpochSec = nowSec;
        st.skippedVersion = QStringLiteral("v1.0.5");
        QVERIFY(GhosttyUnionUpdate::saveUpdateState(st));
        const auto loadedSt = GhosttyUnionUpdate::loadUpdateState();
        QCOMPARE(loadedSt.lastCheckEpochSec, nowSec);
        QCOMPARE(loadedSt.skippedVersion, QStringLiteral("v1.0.5"));

#if defined(Q_OS_WIN)
        QCOMPARE(GhosttyUnionUpdate::inferInstallPrefix(QStringLiteral("C:/Apps/ghostty-union")),
                 QStringLiteral("C:/Apps/ghostty-union"));
        QVERIFY(!GhosttyUnionUpdate::resolveWindowsPowerShellExecutable().isEmpty());
#else
        QCOMPARE(GhosttyUnionUpdate::inferInstallPrefix(QStringLiteral("/home/ak/.local/bin")),
                 QStringLiteral("/home/ak/.local"));
#endif

        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(
                     QStringLiteral("C:/Users/Jane Doe/AppData/Local/Programs/ghostty-union/")),
                 QStringLiteral("C:\\Users\\Jane Doe\\AppData\\Local\\Programs\\ghostty-union"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("C:/")),
                 QStringLiteral("C:\\"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("//server/share/dir/")),
                 QStringLiteral("\\\\server\\share\\dir"));
        QCOMPARE(GhosttyUnionUpdate::normalizeWindowsPath(QStringLiteral("   ")), QString());

        const QStringList winArgs = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
            QStringLiteral("C:/Users/ak/AppData/Local/Programs/ghostty-union/update.ps1"),
            QStringLiteral(" v1.2.1 "),
            QStringLiteral("C:/Users/ak/AppData/Local/Programs/ghostty-union/"),
            4242,
            /*pauseOnError=*/true);
        QCOMPARE(winArgs,
                 (QStringList{
                     QStringLiteral("-NoProfile"),
                     QStringLiteral("-ExecutionPolicy"),
                     QStringLiteral("Bypass"),
                     QStringLiteral("-File"),
                     QStringLiteral("C:\\Users\\ak\\AppData\\Local\\Programs\\ghostty-union\\update.ps1"),
                     QStringLiteral("-Yes"),
                     QStringLiteral("-Ref"),
                     QStringLiteral("v1.2.1"),
                     QStringLiteral("-InstallDir"),
                     QStringLiteral("C:\\Users\\ak\\AppData\\Local\\Programs\\ghostty-union"),
                     QStringLiteral("-WaitPid"),
                     QStringLiteral("4242"),
                     QStringLiteral("-Relaunch"),
                     QStringLiteral("-PauseOnError"),
                 }));
        const QStringList winArgsNoPause = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
            QStringLiteral("C:/Apps/update.ps1"),
            QStringLiteral("v1.2.1"),
            QStringLiteral("C:/Apps"),
            99,
            /*pauseOnError=*/false);
        QVERIFY(!winArgsNoPause.contains(QStringLiteral("-PauseOnError")));

        QStringList probedOrder;
        const QString selectedPs = GhosttyUnionUpdate::selectWindowsPowerShellExecutable(
            {
                QString(),
                QStringLiteral("C:/Users/ak/AppData/Local/Microsoft/WindowsApps/pwsh.exe"),
                QStringLiteral("c:\\users\\ak\\appdata\\local\\microsoft\\windowsapps\\pwsh.exe"),
                QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"),
            },
            [&probedOrder](const QString &candidate) {
                probedOrder.append(candidate);
                return candidate.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive);
            });
        QCOMPARE(selectedPs,
                 QStringLiteral("C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"));
        QCOMPARE(probedOrder.size(), 2);

        const QString noWorkingPs = GhosttyUnionUpdate::selectWindowsPowerShellExecutable(
            {QStringLiteral("C:\\Broken\\pwsh.exe")},
            [](const QString &) { return false; });
        QVERIFY(noWorkingPs.isEmpty());

        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        GhosttyUnionUpdate::ReleaseInfo promptInfo;
        promptInfo.tagName = QStringLiteral("v9.9.9");
        promptInfo.normalizedVersion = QStringLiteral("9.9.9");
        promptInfo.releaseName = QStringLiteral("Ghostty Union v9.9.9");
        promptInfo.htmlUrl = QStringLiteral("https://github.com/AndrewK4758/ghostty-union/releases/tag/v9.9.9");
        promptInfo.valid = true;

        win.showUpdatePrompt(promptInfo);
        QVERIFY(win.isUpdateModalVisible());
        auto *skipBtn = win.findChild<QPushButton *>(QStringLiteral("updateSkipButton"));
        QVERIFY(skipBtn != nullptr);
        QTest::mouseClick(skipBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
        QCOMPARE(GhosttyUnionUpdate::loadUpdateState().skippedVersion, QStringLiteral("v9.9.9"));

        win.showUpdatePrompt(promptInfo);
        QVERIFY(win.isUpdateModalVisible());
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        QVERIFY(laterBtn != nullptr);
        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
        QCOMPARE(GhosttyUnionUpdate::loadUpdateState().skippedVersion, QStringLiteral("v9.9.9"));
    }

    [[maybe_unused]] static void testCliVersionFlag() {
#if defined(Q_OS_WIN)
        const QString exeName = QStringLiteral("ghostty-union.exe");
#else
        const QString exeName = QStringLiteral("ghostty-union");
#endif
        const QString binPath = QDir(QCoreApplication::applicationDirPath()).filePath(exeName);
        QVERIFY2(QFileInfo::exists(binPath), qPrintable(binPath));

        QProcess proc;
        proc.start(binPath, {QStringLiteral("--version")});
        QVERIFY(proc.waitForFinished(5000));
        QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
        QCOMPARE(proc.exitCode(), 0);
        QCOMPARE(QString::fromUtf8(proc.readAllStandardOutput()).trimmed(),
                 QStringLiteral("ghostty-union " GHOSTTY_UNION_VERSION));
    }

    [[maybe_unused]] static void testEveryLaunchUpdateCheckAndContextMenus() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QByteArray mockJson;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
            while (QTcpSocket *sock = server.nextPendingConnection()) {
                auto buf = std::make_shared<QByteArray>();
                auto replied = std::make_shared<bool>(false);
                QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, buf, replied, &mockJson]() {
                    buf->append(sock->readAll());
                    if (*replied || !buf->contains("\r\n\r\n")) {
                        return;
                    }
                    *replied = true;
                    const QByteArray hdr =
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: application/json\r\n"
                        "Connection: close\r\n"
                        "Content-Length: " +
                        QByteArray::number(mockJson.size()) + "\r\n\r\n";
                    sock->write(hdr + mockJson);
                    sock->flush();
                    sock->disconnectFromHost();
                });
                QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            }
        });

        QTemporaryDir stateDir;
        QVERIFY(stateDir.isValid());
        const bool hadStateEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const QByteArray prevStateEnv = qgetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
        const bool hadApiEnv = qEnvironmentVariableIsSet("GHOSTTY_UNION_UPDATE_API_URL");
        const QByteArray prevApiEnv = qgetenv("GHOSTTY_UNION_UPDATE_API_URL");
        const auto restoreEnvs = qScopeGuard([&]() {
            if (hadStateEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH", prevStateEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_STATE_PATH");
            }
            if (hadApiEnv) {
                qputenv("GHOSTTY_UNION_UPDATE_API_URL", prevApiEnv);
            } else {
                qunsetenv("GHOSTTY_UNION_UPDATE_API_URL");
            }
        });

        qputenv("GHOSTTY_UNION_UPDATE_STATE_PATH",
                stateDir.filePath(QStringLiteral("update-state.json")).toUtf8());
        qputenv("GHOSTTY_UNION_UPDATE_API_URL",
                QStringLiteral("http://127.0.0.1:%1/latest").arg(server.serverPort()).toUtf8());

        // Pre-seed a very recent check (5s ago) and a skipped version (v8.8.8)
        const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
        QVERIFY(GhosttyUnionUpdate::saveUpdateState(
            GhosttyUnionUpdate::UpdateState{nowSec - 5, QStringLiteral("v8.8.8")}));

        GhosttyUnionUpdate::UpdateCheckClient client;
        int availCount = 0;
        QString availTag;
        int upToDateCount = 0;
        QString upToDateTag;
        QObject::connect(&client, &GhosttyUnionUpdate::UpdateCheckClient::updateAvailable,
                         &client, [&](const GhosttyUnionUpdate::ReleaseInfo &info) {
                             ++availCount;
                             availTag = info.tagName;
                         });
        QObject::connect(&client, &GhosttyUnionUpdate::UpdateCheckClient::upToDate,
                         &client, [&](const QString &tag) {
                             ++upToDateCount;
                             upToDateTag = tag;
                         });

        // Every-launch mode (ignoreThrottle=true, ignoreSkipped=false) ignores 24h throttle
        // while honoring skippedVersion (v8.8.8)
        mockJson = QByteArray(
            "{\"tag_name\":\"v8.8.8\",\"name\":\"Ghostty Union v8.8.8\","
            "\"draft\":false,\"prerelease\":false}");
        client.checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/false);
        QTRY_COMPARE_WITH_TIMEOUT(upToDateCount, 1, 3000);
        QCOMPARE(upToDateTag, QStringLiteral("v8.8.8"));
        QCOMPARE(availCount, 0);

        mockJson = QByteArray(
            "{\"tag_name\":\"v9.9.9\",\"name\":\"Ghostty Union v9.9.9\","
            "\"draft\":false,\"prerelease\":false}");
        client.checkForUpdate(/*ignoreThrottle=*/true, /*ignoreSkipped=*/false);
        QTRY_COMPARE_WITH_TIMEOUT(availCount, 1, 3000);
        QCOMPARE(availTag, QStringLiteral("v9.9.9"));

        MainWindow win;
        win.resize(1000, 640);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        auto *tabs = win.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QTabBar *tabBar = tabs->tabBar();
        QVERIFY(tabBar != nullptr);
        const QPoint tabCenter = tabBar->tabRect(0).center();
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tabCenter, tabBar->mapToGlobal(tabCenter));
        QCoreApplication::sendEvent(tabBar, &tabCtxEv);

        QMenu *tabMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((tabMenu = win.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                                     tabMenu->isVisible(),
                                 2000);
        auto *tabHelpMenu = tabMenu->findChild<QMenu *>(QStringLiteral("helpSubMenu"));
        QVERIFY(tabHelpMenu != nullptr);
        bool hasCheckInTabMenu = false;
        for (QAction *act : tabHelpMenu->actions()) {
            if (act->text().contains(QLatin1String("Check for Updates"))) {
                hasCheckInTabMenu = true;
                break;
            }
        }
        QVERIFY(hasCheckInTabMenu);
        tabMenu->close();

        auto *pane0 = qobject_cast<TerminalTabPane *>(tabs->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        TerminalWidget *term0 = pane0->activeTerminal();
        QTest::mouseClick(term0, Qt::RightButton, Qt::NoModifier, QPoint(40, 40));

        QMenu *termMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((termMenu = term0->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                                     termMenu->isVisible(),
                                 2000);
        auto *termHelpMenu = termMenu->findChild<QMenu *>(QStringLiteral("helpSubMenu"));
        QVERIFY(termHelpMenu != nullptr);
        QAction *termCheckAct = nullptr;
        for (QAction *act : termHelpMenu->actions()) {
            if (act->text().contains(QLatin1String("Check for Updates"))) {
                termCheckAct = act;
                break;
            }
        }
        QVERIFY(termCheckAct != nullptr);

        // Manual check from context menu overrides skippedVersion (v8.8.8) and shows Update Available
        mockJson = QByteArray(
            "{\"tag_name\":\"v8.8.8\",\"name\":\"Ghostty Union v8.8.8\","
            "\"draft\":false,\"prerelease\":false}");
        termMenu->close();
        termCheckAct->trigger();

        auto *titleLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptTitle"));
        auto *summaryLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptSummaryText"));
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("updateConfirmButton"));
        QVERIFY(titleLabel && summaryLabel && laterBtn && confirmBtn);

        QTRY_VERIFY_WITH_TIMEOUT(win.isUpdateModalVisible(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Update Available"), 3000);
        QVERIFY(summaryLabel->text().contains(QLatin1String("v8.8.8")));

        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());

        // Manual check when up to date shows "Up to Date" and OK dismisses cleanly
        mockJson = QStringLiteral(
                       "{\"tag_name\":\"v%1\",\"name\":\"Ghostty Union v%1\","
                       "\"draft\":false,\"prerelease\":false}")
                       .arg(QStringLiteral(GHOSTTY_UNION_VERSION))
                       .toUtf8();
        win.checkForUpdatesNow();
        QVERIFY(win.isUpdateModalVisible());
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Up to Date"), 3000);
        QVERIFY(confirmBtn->isVisible());
        QCOMPARE(confirmBtn->text(), QStringLiteral("OK"));
        QTest::mouseClick(confirmBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());

        // Network error during manual check shows "Update Check Failed" and Close dismisses cleanly
        server.close();
        win.checkForUpdatesNow();
        QVERIFY(win.isUpdateModalVisible());
        QTRY_COMPARE_WITH_TIMEOUT(titleLabel->text(), QStringLiteral("Update Check Failed"), 10000);
        QVERIFY(laterBtn->isVisible());
        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
    }

};

#include "session_and_history_smoke_test.moc"

} // namespace

QTEST_MAIN(SessionAndHistorySmokeTest)
