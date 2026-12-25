#include "CommandFilter.h"
#include "CommandTracker.h"
#include "PaneHistory.h"
#include "ShellIntegrationScripts.h"
#include "ShellLauncher.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "WorkspaceRegistry.h"

#include <QtCore>
#include <QtGui>
#include <QtTest/QtTest>

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::StderrCapture;

namespace {

void feedBareCommand(TerminalWidget &term, const QByteArray &cmd, const QByteArray &out = "ok\r\n") {
    term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07" + cmd + "\r\n\x1b]133;C\x07" + out + "\x1b]133;D;0\x07");
}

std::optional<TrackedRowMatch> findAnyTrackedRow(CommandTracker *tracker, int maxRows = 60) {
    if (!tracker) return std::nullopt;
    for (uint16_t r = 0; r < static_cast<uint16_t>(maxRows); ++r) {
        if (auto m = tracker->trackedCommandAtViewportRow(r); m.has_value()) return m;
    }
    return std::nullopt;
}

} // namespace

class CommandTrackerTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }
    void testBareOsc133AfterCrLfCapturesInputRowAndTracksReflowAndReset();
    void testBottomRowScrollPushAndScrolledUpViewportTracking();
    void testNonOsc133ShellProducesZeroTrackedRows();
    void testRepeatThreeTimesSuggestsAndRespectsDismissAndAlreadySaved();
    void testEchoOffAltScreenLeadingSpaceSecretsContinuationAndBounds();
    void testInsertSavedCommandBracketedPlainAltScreenAndInvalid();
    void testShellIntegrationOptOutScriptsAndRestoredCwdDiagnostic();

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

void CommandTrackerTest::testBareOsc133AfterCrLfCapturesInputRowAndTracksReflowAndReset() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);

    feedBareCommand(term, "cargo build --release", "Compiling app\r\n");
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("cargo build --release")), 1);

    const auto row0 = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(row0.has_value());
    QCOMPARE(row0->normalizedCommand, QStringLiteral("cargo build --release"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    term.resize(420, 360);
    QCoreApplication::processEvents();
    const auto afterResize = findAnyTrackedRow(tracker);
    QVERIFY(afterResize.has_value());
    QCOMPARE(afterResize->normalizedCommand, QStringLiteral("cargo build --release"));

    term.feedVtBytes("\x1b" "c");
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(!findAnyTrackedRow(tracker).has_value());
}

void CommandTrackerTest::testBottomRowScrollPushAndScrolledUpViewportTracking() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 240);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    QByteArray filler;
    for (int i = 0; i < 40; ++i) filler.append("line\r\n");
    term.feedVtBytes(filler);
    feedBareCommand(term, "just check-all", "done\r\n");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto bottomMatch = findAnyTrackedRow(tracker, 40);
    QVERIFY(bottomMatch.has_value());
    QCOMPARE(bottomMatch->normalizedCommand, QStringLiteral("just check-all"));

    term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::ScrollPageUp);
    feedBareCommand(term, "git diff --cached", "diff\r\n");
    QCOMPARE(tracker->trackedRowCount(), 2);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("git diff --cached")), 1);
    term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::ScrollPageDown);
    term.executeTerminalAction(GhosttyUnionKeybinds::ActionId::ScrollPageDown);
    bool foundSecond = false;
    for (uint16_t r = 0; r < 40; ++r) {
        if (auto m = tracker->trackedCommandAtViewportRow(r);
            m && m->normalizedCommand == QStringLiteral("git diff --cached")) {
            foundSecond = true;
            break;
        }
    }
    QVERIFY(foundSecond);
}

void CommandTrackerTest::testNonOsc133ShellProducesZeroTrackedRows() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 240);
    term.feedVtBytes("$ ls -la\r\ntotal 0\r\n$ pwd\r\n/tmp\r\n");
    QCOMPARE(term.commandTracker()->trackedRowCount(), 0);
    QVERIFY(!findAnyTrackedRow(term.commandTracker()).has_value());
}

void CommandTrackerTest::testRepeatThreeTimesSuggestsAndRespectsDismissAndAlreadySaved() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    SavedCommand existing;
    existing.command = QStringLiteral("git status");
    QVERIFY(reg.upsertCommand(existing));

    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();
    QSignalSpy suggestSpy(&term, &TerminalWidget::commandSuggestionRequested);

    for (int i = 0; i < 4; ++i) feedBareCommand(term, "git status");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("git status")), 4);
    QCOMPARE(suggestSpy.count(), 0);

    feedBareCommand(term, "pytest -q");
    feedBareCommand(term, "pytest -q  ");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("pytest -q")), 2);
    QCOMPARE(suggestSpy.count(), 0);
    feedBareCommand(term, "pytest -q");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("pytest -q")), 3);
    QCOMPARE(suggestSpy.count(), 1);
    QCOMPARE(suggestSpy.at(0).at(0).toString(), QStringLiteral("pytest -q"));

    tracker->dismissSuggestion(QStringLiteral("make lint"));
    for (int i = 0; i < 4; ++i) feedBareCommand(term, "make lint");
    QCOMPARE(suggestSpy.count(), 1);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("make lint")), 4);
}

void CommandTrackerTest::testEchoOffAltScreenLeadingSpaceSecretsContinuationAndBounds() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();

    QString captureLog;
    {
        StderrCapture cap;
        tracker->setEchoOffOverrideForTesting(true);
        for (int i = 0; i < 3; ++i) feedBareCommand(term, "my-sudo-password");
        tracker->setEchoOffOverrideForTesting(false);

        term.feedVtBytes("\x1b[?1049h");
        for (int i = 0; i < 3; ++i) term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07vim-cmd\r\n\x1b]133;C\x07ok\r\n");
        term.feedVtBytes("\x1b[?1049l");

        for (int i = 0; i < 3; ++i) {
            feedBareCommand(term, " secret-private-cmd");
            feedBareCommand(term, "export API_TOKEN=SuperSecret123");
            feedBareCommand(term, "curl -u admin:mysecret https://example.test");
            feedBareCommand(term, "gh auth login --with-token ghp_1234567890abcdef");
            feedBareCommand(term, "export OPENAI=sk-test9876543210");
        }

        // Secondary PS2 continuation prompt (after 1-line or 2-line PS1) must fail closed.
        term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07 SECRET=foo \\\r\n"
                         "\x1b]133;P;k=s\x07> \x1b]133;B\x07" "echo safe\r\n"
                         "\x1b]133;C\x07ok\r\n\x1b]133;D;0\x07");
        term.feedVtBytes("\x1b]133;A\x07user@host\r\n\x1b]133;P;k=s\x07$ \x1b]133;B\x07 SECRET=bar \\\r\n"
                         "\x1b]133;P;k=s\x07> \x1b]133;B\x07" "echo leak\r\n"
                         "\x1b]133;C\x07ok\r\n\x1b]133;D;0\x07");

        const QByteArray huge(kMaxCapturedCommandBytes + 32, 'z');
        term.feedVtBytes("\x1b]133;C;cmdline_url=" + huge + "\x07\x1b]133;D;0\x07");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%20%1b%5b31m\x07\x1b]133;D;0\x07");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%0arm%20-rf\x07\x1b]133;D;0\x07");
        captureLog = cap.take();
    }
    QCOMPARE(tracker->trackedRowCount(), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("my-sudo-password")), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("secret-private-cmd")), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("echo safe")), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("echo leak")), 0);
    QVERIFY(captureLog.contains(QStringLiteral("event_name=workspace.capture.decision")));
    QVERIFY(captureLog.contains(QStringLiteral("branch_taken=rejected_control_or_size")));
    for (const char *secret : {"ghp_", "SuperSecret", "mysecret", "sk-test", "my-sudo-password", "SECRET=foo", "SECRET=bar"}) {
        QVERIFY2(!captureLog.contains(QLatin1String(secret)), secret);
    }

    // Two-line PS1 emitting pre-input OSC 133;P;k=s before OSC 133;B must still capture cleanly.
    term.feedVtBytes("\x1b]133;A\x07user@host\r\n\x1b]133;P;k=s\x07$ \x1b]133;B\x07" "echo two-line-ps1\r\n"
                     "\x1b]133;C\x07ok\r\n\x1b]133;D;0\x07");
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("echo two-line-ps1")), 1);
    tracker->clearTrackedRows();

    QByteArray ptyOut;
    term.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });
    QKeyEvent keyA(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
    QKeyEvent keyRet(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    QCoreApplication::sendEvent(&term, &keyA);
    QCoreApplication::sendEvent(&term, &keyRet);
    QVERIFY(!ptyOut.isEmpty());
    QCOMPARE(tracker->trackedRowCount(), 0);

    // Bounded repeat-count map against untrusted VT flooding (600 unique commands <= 512 entries).
    for (int i = 0; i < 600; ++i) {
        term.feedVtBytes("\x1b]133;C;cmdline_url=cmd_" + QByteArray::number(i) + "\x07\x1b]133;D;0\x07");
    }
    QVERIFY(tracker->repeatEntryCount() <= CommandTracker::kMaxRepeatEntries);
    QCOMPARE(tracker->repeatEntryCount(), CommandTracker::kMaxRepeatEntries);
}

void CommandTrackerTest::testInsertSavedCommandBracketedPlainAltScreenAndInvalid() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);

    QString reason;
    QString blockLog;
    {
        StderrCapture cap;
        QVERIFY(!term.insertSavedCommand(QStringLiteral("git status"), &reason));
        QVERIFY(!reason.isEmpty());
        blockLog = cap.take();
    }
    QVERIFY(blockLog.contains(QStringLiteral("event_name=workspace.command.insert_blocked")));

    QByteArray captured;
    term.setPtyOutputSpyForTesting([&](const QByteArray &b) { captured.append(b); });

    term.feedVtBytes("\x1b[?2004h");
    QVERIFY(term.insertSavedCommand(QStringLiteral("cargo run --bin api"), &reason));
    QCOMPARE(captured, QByteArray("\x1b[200~cargo run --bin api\x1b[201~"));
    QVERIFY(!captured.contains('\r') && !captured.contains('\n'));

    captured.clear();
    term.feedVtBytes("\x1b[?2004l");
    QVERIFY(term.insertSavedCommand(QStringLiteral("git log --oneline -n 10"), &reason));
    QCOMPARE(captured, QByteArray("git log --oneline -n 10"));

    captured.clear();
    QVERIFY(!term.insertSavedCommand(QStringLiteral("echo hi\nrm -rf /"), &reason));
    QVERIFY(captured.isEmpty());
    QVERIFY(!term.insertSavedCommand(QStringLiteral("echo \x1b[201~bad"), &reason));
    QVERIFY(captured.isEmpty());

    term.feedVtBytes("\x1b[?1049h");
    {
        StderrCapture cap;
        QVERIFY(!term.insertSavedCommand(QStringLiteral("git status"), &reason));
        blockLog = cap.take();
    }
    QVERIFY(captured.isEmpty());
    QVERIFY(blockLog.contains(QStringLiteral("event_name=workspace.command.insert_blocked")));
    QVERIFY(reason.contains(QStringLiteral("full-screen"), Qt::CaseInsensitive) ||
            reason.contains(QStringLiteral("alternate"), Qt::CaseInsensitive));
}

void CommandTrackerTest::testShellIntegrationOptOutScriptsAndRestoredCwdDiagnostic() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const bool hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
    const QByteArray prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
    const auto restoreHist = qScopeGuard([&]() {
        if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist);
        else qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
    });
    qputenv("GHOSTTY_UNION_HISTORY_DIR", dir.path().toUtf8());

    const QByteArray zshScript = GhosttyUnionHistory::zshEnvWrapperScript();
    const QByteArray bashScript = GhosttyUnionHistory::bashRcWrapperScript();
    QVERIFY(zshScript.contains("GHOSTTY_UNION_PANE_HISTFILE") && zshScript.contains("GHOSTTY_UNION_NO_OSC133"));
    QVERIFY(zshScript.contains("GHOSTTY_ZSH_ZDOTDIR") && zshScript.contains("_ghostty_state"));
    QVERIFY(zshScript.contains("PS1=\"${PS1}\"$'%{\\e]133;B\\a%}'"));
    QVERIFY(bashScript.contains("GHOSTTY_UNION_PANE_HISTFILE") && bashScript.contains("GHOSTTY_UNION_NO_OSC133"));
    QVERIFY(bashScript.contains("_ghostty_executing") && bashScript.contains("local _gu_rc=$?"));
    QVERIFY(!bashScript.contains("trap ") || !bashScript.contains("DEBUG"));

#ifndef Q_OS_WIN
    if (const QString zshExe = QStandardPaths::findExecutable(QStringLiteral("zsh")); !zshExe.isEmpty()) {
        const QString zshEnvPath = dir.filePath(QStringLiteral("check.zshenv"));
        QFile f(zshEnvPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(zshScript), zshScript.size());
        f.close();

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("HOME"), dir.path());
        env.insert(QStringLiteral("ZDOTDIR"), dir.path());
        env.remove(QStringLiteral("GHOSTTY_UNION_NO_OSC133"));
        env.remove(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"));
        env.remove(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR"));
        env.remove(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR"));
        env.remove(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"));
        proc.setProcessEnvironment(env);
        proc.start(zshExe, {QStringLiteral("-i"), QStringLiteral("-f"), QStringLiteral("-c"),
                            QStringLiteral("source \"$1\"; PS1='$ '; _ghostty_union_osc133_precmd >/dev/null; print -r -- \"$PS1\""),
                            QStringLiteral("--"), zshEnvPath});
        QVERIFY(proc.waitForFinished(5000));
        const QByteArray out = proc.readAllStandardOutput();
        QVERIFY2(out.contains(QByteArray("\x1b]133;B\x07")), out.toHex().constData());
        QVERIFY(!out.contains("\\e]133;B\\a"));
    }
    if (const QString bashExe = QStandardPaths::findExecutable(QStringLiteral("bash")); !bashExe.isEmpty()) {
        const QString bashRcPath = dir.filePath(QStringLiteral("check.bashrc"));
        QFile f(bashRcPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(bashScript), bashScript.size());
        f.close();

        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("HOME"), dir.path());
        env.insert(QStringLiteral("GHOSTTY_RESOURCES_DIR"), dir.filePath(QStringLiteral("no-ghostty")));
        env.insert(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), dir.filePath(QStringLiteral("bash.hist")));
        env.remove(QStringLiteral("GHOSTTY_UNION_NO_OSC133"));
        env.remove(QStringLiteral("BASH_ENV"));
        proc.setProcessEnvironment(env);
        proc.start(bashExe, {QStringLiteral("--norc"), QStringLiteral("--noprofile"), QStringLiteral("-c"),
                             QStringLiteral("unset _ghostty_executing; source \"$1\"; "
                                            "if (( BASH_VERSINFO[0] < 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] < 4) )); then echo SKIP_OLD_BASH; exit 0; fi; "
                                            "_ghostty_union_bash_osc133_prompt >/dev/null; "
                                            "(exit 42); _ghostty_union_bash_hist_sync; _ghostty_union_bash_osc133_prompt"),
                             QStringLiteral("--"), bashRcPath});
        QVERIFY(proc.waitForFinished(5000));
        const QByteArray out = proc.readAllStandardOutput();
        if (!out.contains("SKIP_OLD_BASH")) {
            QVERIFY2(out.contains(QByteArray("\x1b]133;D;42\x07")), out.toHex().constData());
        }
    }
#endif

    GhosttyUnionShell::ShellProfile zshProf;
    zshProf.id = QStringLiteral("builtin:zsh");
    zshProf.displayName = QStringLiteral("Zsh");
    zshProf.program = QStringLiteral("/bin/zsh");
    zshProf.kind = GhosttyUnionShell::ShellKind::PosixZsh;

    GhosttyUnionShell::ShellLaunchRequest req;
    req.profile = zshProf;
    req.targetOs = GhosttyUnionShell::TargetOs::Linux;
    req.enablePaneHistory = true;
    req.paneHistoryPath = dir.filePath(QStringLiteral("p1.history"));
    req.zshWrapperDir = dir.filePath(QStringLiteral("zsh-wrap"));
    req.ghosttyZshEnvPath = QStringLiteral("/usr/share/ghostty/shell-integration/zsh/.zshenv");
    req.ghosttyZshDir = QStringLiteral("/usr/share/ghostty/shell-integration/zsh");
    req.origZdotDir = dir.filePath(QStringLiteral("custom-zdotdir"));
    req.disableOsc133Integration = true;

    const auto wrapPlan = GhosttyUnionShell::compileLaunchPlan(req);
    QVERIFY(wrapPlan.valid);
    QCOMPARE(wrapPlan.envSet.value(QStringLiteral("GHOSTTY_UNION_NO_OSC133")), QStringLiteral("1"));
    QVERIFY(!wrapPlan.envSet.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
    QVERIFY(wrapPlan.envUnset.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
    QCOMPARE(wrapPlan.envSet.value(QStringLiteral("GHOSTTY_UNION_ORIG_ZDOTDIR")), req.origZdotDir);

    req.enablePaneHistory = false;
    const auto nonePlan = GhosttyUnionShell::compileLaunchPlan(req);
    QVERIFY(nonePlan.valid);
    QCOMPARE(nonePlan.envSet.value(QStringLiteral("ZDOTDIR")), req.origZdotDir);
    QVERIFY(nonePlan.envUnset.contains(QStringLiteral("GHOSTTY_ZSH_ZDOTDIR")));

    const auto emptyRes = GhosttyUnionShell::resolveRestoredCwdWithDiagnostic(
        zshProf, QString(), GhosttyUnionShell::currentTargetOs(), dir.path());
    QVERIFY(!emptyRes.usedFallback && emptyRes.path == dir.path());
    const auto missingRes = GhosttyUnionShell::resolveRestoredCwdWithDiagnostic(
        zshProf, dir.filePath(QStringLiteral("deleted-subdir")), GhosttyUnionShell::currentTargetOs(), dir.path());
    QVERIFY(missingRes.usedFallback && missingRes.path == dir.path() && !missingRes.diagnostic.isEmpty());
}

QTEST_MAIN(CommandTrackerTest)
#include "command_tracker_test.moc"
