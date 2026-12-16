#include "CommandFilter.h"
#include "CommandTracker.h"
#include "PaneHistory.h"
#include "ShellIntegrationScripts.h"
#include "ShellLauncher.h"
#include "TerminalWidget.h"
#include "WorkspaceRegistry.h"

#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace GhosttyUnionWorkspace;

namespace {

void feedBareCommand(TerminalWidget &term, const QByteArray &cmd, const QByteArray &out = "ok\r\n") {
    term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07" + cmd + "\r\n\x1b]133;C\x07" + out + "\x1b]133;D;0\x07");
}

std::optional<TrackedRowMatch> findAnyTrackedRow(CommandTracker *tracker, int maxRows = 60) {
    if (!tracker) return std::nullopt;
    for (uint16_t r = 0; r < static_cast<uint16_t>(maxRows); ++r) {
        if (auto m = tracker->trackedCommandAtViewportRow(r); m.has_value()) {
            return m;
        }
    }
    return std::nullopt;
}

} // namespace

class CommandTrackerTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testBareOsc133AfterCrLfCapturesInputRowAndTracksReflowAndReset();
    void testBottomRowScrollPushAndScrolledUpViewportTracking();
    void testNonOsc133ShellProducesZeroTrackedRows();
    void testRepeatThreeTimesSuggestsAndRespectsDismissAndAlreadySaved();
    void testEchoOffAltScreenLeadingSpaceSecretsAndSpoofFailClosed();
    void testInsertSavedCommandBracketedPlainAltScreenAndInvalid();
    void testShellIntegrationOptOutAndRestoredCwdDiagnostic();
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

    // Command row must be row 0 (input row), NOT row 1 (post-CRLF output row).
    const auto row0 = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(row0.has_value());
    QCOMPARE(row0->normalizedCommand, QStringLiteral("cargo build --release"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    // Resize triggers reflow; tracked ref still resolves inside viewport.
    term.resize(420, 360);
    QCoreApplication::processEvents();
    const auto afterResize = findAnyTrackedRow(tracker);
    QVERIFY(afterResize.has_value());
    QCOMPARE(afterResize->normalizedCommand, QStringLiteral("cargo build --release"));

    // Full terminal reset (RIS) frees all tracked row refs.
    term.feedVtBytes("\x1b" "c");
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(!findAnyTrackedRow(tracker).has_value());
}

void CommandTrackerTest::testBottomRowScrollPushAndScrolledUpViewportTracking() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 240);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // Fill active screen so the prompt sits on the bottom row and CRLF pushes it upward.
    QByteArray filler;
    for (int i = 0; i < 40; ++i) filler.append("line\r\n");
    term.feedVtBytes(filler);
    feedBareCommand(term, "just check-all", "done\r\n");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto bottomMatch = findAnyTrackedRow(tracker, 40);
    QVERIFY(bottomMatch.has_value());
    QCOMPARE(bottomMatch->normalizedCommand, QStringLiteral("just check-all"));

    // Scrolled-up viewport while new bare OSC 133;C arrives still extracts via active->screen coords.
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

    // Already saved command executes 4 times -> never suggests.
    for (int i = 0; i < 4; ++i) feedBareCommand(term, "git status");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("git status")), 4);
    QCOMPARE(suggestSpy.count(), 0);

    // Trailing whitespace normalizes identically across 3 runs.
    feedBareCommand(term, "pytest -q");
    feedBareCommand(term, "pytest -q  ");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("pytest -q")), 2);
    QCOMPARE(suggestSpy.count(), 0);
    feedBareCommand(term, "pytest -q");
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("pytest -q")), 3);
    QCOMPARE(suggestSpy.count(), 1);
    QCOMPARE(suggestSpy.at(0).at(0).toString(), QStringLiteral("pytest -q"));

    // Dismiss suppresses future triggers for the pane session.
    tracker->dismissSuggestion(QStringLiteral("make lint"));
    for (int i = 0; i < 4; ++i) feedBareCommand(term, "make lint");
    QCOMPARE(suggestSpy.count(), 1);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("make lint")), 4);
}

void CommandTrackerTest::testEchoOffAltScreenLeadingSpaceSecretsAndSpoofFailClosed() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();

    // Echo-off canonical rejects 3 runs completely.
    tracker->setEchoOffOverrideForTesting(true);
    for (int i = 0; i < 3; ++i) feedBareCommand(term, "my-sudo-password");
    QCOMPARE(tracker->trackedRowCount(), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("my-sudo-password")), 0);
    tracker->setEchoOffOverrideForTesting(false);

    // Alternate screen rejects 3 runs completely.
    term.feedVtBytes("\x1b[?1049h");
    for (int i = 0; i < 3; ++i) {
        term.feedVtBytes("\x1b]133;A\x07$ \x1b]133;B\x07vim-cmd\r\n\x1b]133;C\x07ok\r\n");
    }
    term.feedVtBytes("\x1b[?1049l");
    QCOMPARE(tracker->trackedRowCount(), 0);

    // Leading-space private command rejected pre-trim.
    for (int i = 0; i < 3; ++i) feedBareCommand(term, " secret-private-cmd");
    QCOMPARE(tracker->trackedRowCount(), 0);
    QCOMPARE(tracker->repeatCountFor(QStringLiteral("secret-private-cmd")), 0);

    // Inline visible secrets rejected.
    for (int i = 0; i < 3; ++i) {
        feedBareCommand(term, "export API_TOKEN=supersecret123");
        feedBareCommand(term, "curl -u admin:hunter2 https://example.test");
        feedBareCommand(term, "https://user:pass@db.internal");
    }
    QCOMPARE(tracker->trackedRowCount(), 0);

    // Oversized / control-char OSC 133;C payload and raw keystrokes without OSC 133 fail closed.
    const QByteArray huge(kMaxCapturedCommandBytes + 32, 'z');
    term.feedVtBytes("\x1b]133;C;cmdline_url=" + huge + "\x07");
    term.feedVtBytes("\x1b]133;C;cmdline_url=echo%20%1b%5b31m\x07");
    term.feedVtBytes("\x1b]133;C;cmdline_url=echo%0arm%20-rf\x07");
    QByteArray ptyOut;
    term.setPtyOutputSpyForTesting([&](const QByteArray &b) { ptyOut.append(b); });
    QKeyEvent keyA(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
    QKeyEvent keyRet(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
    QCoreApplication::sendEvent(&term, &keyA);
    QCoreApplication::sendEvent(&term, &keyRet);
    QVERIFY(!ptyOut.isEmpty());
    QCOMPARE(tracker->trackedRowCount(), 0);
}

void CommandTrackerTest::testInsertSavedCommandBracketedPlainAltScreenAndInvalid() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);

    // Inactive PTY & no output spy fails closed with zero writes.
    QString reason;
    QVERIFY(!term.insertSavedCommand(QStringLiteral("git status"), &reason));
    QVERIFY(!reason.isEmpty());

    QByteArray captured;
    term.setPtyOutputSpyForTesting([&](const QByteArray &b) { captured.append(b); });

    // Bracketed paste mode 2004 enabled -> framed with 200~..201~ and NO CR/LF.
    term.feedVtBytes("\x1b[?2004h");
    QVERIFY(term.insertSavedCommand(QStringLiteral("cargo run --bin api"), &reason));
    QCOMPARE(captured, QByteArray("\x1b[200~cargo run --bin api\x1b[201~"));
    QVERIFY(!captured.contains('\r') && !captured.contains('\n'));

    // Bracketed paste disabled -> plain bytes, NO CR/LF.
    captured.clear();
    term.feedVtBytes("\x1b[?2004l");
    QVERIFY(term.insertSavedCommand(QStringLiteral("git log --oneline -n 10"), &reason));
    QCOMPARE(captured, QByteArray("git log --oneline -n 10"));

    // Control characters rejected with zero bytes written.
    captured.clear();
    QVERIFY(!term.insertSavedCommand(QStringLiteral("echo hi\nrm -rf /"), &reason));
    QVERIFY(captured.isEmpty());
    QVERIFY(!term.insertSavedCommand(QStringLiteral("echo \x1b[201~bad"), &reason));
    QVERIFY(captured.isEmpty());

    // Alternate screen blocks completely with zero bytes written.
    term.feedVtBytes("\x1b[?1049h");
    QVERIFY(!term.insertSavedCommand(QStringLiteral("git status"), &reason));
    QVERIFY(captured.isEmpty());
    QVERIFY(reason.contains(QStringLiteral("full-screen"), Qt::CaseInsensitive) ||
            reason.contains(QStringLiteral("alternate"), Qt::CaseInsensitive));
}

void CommandTrackerTest::testShellIntegrationOptOutAndRestoredCwdDiagnostic() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    qputenv("GHOSTTY_UNION_HISTORY_DIR", dir.path().toUtf8());

    // 1) Wrapper scripts preserve history isolation, real Ghostty sentinels, and zero DEBUG traps.
    const QByteArray zshScript = GhosttyUnionHistory::zshEnvWrapperScript();
    const QByteArray bashScript = GhosttyUnionHistory::bashRcWrapperScript();
    QVERIFY(zshScript.contains("GHOSTTY_UNION_PANE_HISTFILE"));
    QVERIFY(zshScript.contains("GHOSTTY_UNION_NO_OSC133"));
    QVERIFY(zshScript.contains("GHOSTTY_ZSH_ZDOTDIR"));
    QVERIFY(zshScript.contains("_ghostty_state"));
    QVERIFY(bashScript.contains("GHOSTTY_UNION_PANE_HISTFILE"));
    QVERIFY(bashScript.contains("GHOSTTY_UNION_NO_OSC133"));
    QVERIFY(bashScript.contains("_ghostty_executing"));
    QVERIFY(!bashScript.contains("trap ") || !bashScript.contains("DEBUG"));

    // 2) ShellLauncher suppresses packaged Ghostty Zsh integration when disableOsc133Integration is true.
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

    // 3) resolveRestoredCwdWithDiagnostic: empty savedCwd -> usedFallback == false; missing path -> true.
    const auto emptyRes = GhosttyUnionShell::resolveRestoredCwdWithDiagnostic(
        zshProf, QString(), GhosttyUnionShell::TargetOs::Linux, dir.path());
    QVERIFY(!emptyRes.usedFallback);
    QCOMPARE(emptyRes.path, dir.path());

    const auto missingRes = GhosttyUnionShell::resolveRestoredCwdWithDiagnostic(
        zshProf, dir.filePath(QStringLiteral("deleted-subdir")), GhosttyUnionShell::TargetOs::Linux, dir.path());
    QVERIFY(missingRes.usedFallback);
    QCOMPARE(missingRes.path, dir.path());
    QVERIFY(!missingRes.diagnostic.isEmpty());
}

QTEST_MAIN(CommandTrackerTest)
#include "command_tracker_test.moc"
