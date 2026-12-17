#include "CommandFilter.h"
#include "CommandTracker.h"
#include "ShellProfile.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "WorkspaceRegistry.h"

#include <QtCore>
#include <QtTest/QtTest>

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::captureStderr;

namespace {

inline QString qs(const char *s) { return QString::fromUtf8(s); }

} // namespace

class TransientPromptTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }

    void testIsolationEnvironmentActive();
    void testPowerlevel10kTwoRowCollapseReanchorsAndLogsSeam();
    void testStarshipOneRowPreCrlfMissingPendingAndNormalPrompt();
    void testBareOsc133AfterCollapseTaggedVsUntagged();
    void testDuplicateOutputStartDedupAndRejectLockout();
    void testLastTrackedCommandEvictionRollbackAndReset();

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

void TransientPromptTest::testIsolationEnvironmentActive() {
    QVERIFY(QStandardPaths::isTestModeEnabled());
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").startsWith(m_iso.rootPath()));
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_WORKSPACES_PATH").startsWith(m_iso.rootPath()));
    QVERIFY(!qEnvironmentVariableIsSet("GHOSTTY_UNION_NO_OSC133"));
#ifndef Q_OS_WIN
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(m_iso.homePath()));
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(m_iso.homePath()));
#endif
}

void TransientPromptTest::testPowerlevel10kTwoRowCollapseReanchorsAndLogsSeam() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    const QString log = captureStderr([&]() {
        // 3-line Powerlevel10k prompt: OSC 133;B lands on row 2, collapses upward 2 rows to row 0,
        // redraws "git status -sb", advances to col 0 of blank row 1, emits 133;C;cmdline_url.
        term.feedVtBytes(
            "\x1b]133;A\x07top-info\r\n"
            "mid-info\r\n"
            "$ \x1b]133;B\x07git status -sb"
            "\r\r\x1b[A\x1b[A\x1b[J"
            "> git status -sb\r\n"
            "\x1b]133;C;cmdline_url=git%20status%20-sb\x07"
            "## main\r\n"
            "\x1b]133;D;0\x07");
    });

    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto row0 = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(row0.has_value());
    QCOMPARE(row0->normalizedCommand, qs("git status -sb"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());
    QVERIFY(!tracker->trackedCommandAtViewportRow(2).has_value());
    QCOMPARE(tracker->repeatCountFor(qs("git status -sb")), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git status -sb"));
    QVERIFY(log.contains(qs("seam_type=UNSOUND_CONDITION")));
    QVERIFY(log.contains(qs("event_name=workspace.capture.reanchor_applied")));
    QVERIFY(!log.contains(qs("git status")));
}

void TransientPromptTest::testStarshipOneRowPreCrlfMissingPendingAndNormalPrompt() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // 1. Starship 2-line prompt collapsing upward 1 row onto row 0, landing on blank row 1 at col 0.
    term.feedVtBytes(
        "\x1b]133;A\x07~/repo main\r\n"
        "> \x1b]133;B\x07" "cargo test"
        "\r\x1b[A\x1b[J"
        "> cargo test\r\n"
        "\x1b]133;C;cmdline_url=cargo%20test\x07"
        "ok\r\n"
        "\x1b]133;D;0\x07");
    const auto r0 = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0.has_value());
    QCOMPARE(r0->normalizedCommand, qs("cargo test"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    // 2. Transient collapse emitting 133;C BEFORE CRLF (curX > 0) anchors at current collapsed row.
    // Current cursor is at row 2 after "ok\r\n".
    term.feedVtBytes(
        "\x1b]133;A\x07line0\r\n"
        "line1\r\n"
        "> \x1b]133;B\x07ls -la"
        "\r\x1b[A\x1b[A\x1b[J"
        "> ls -la"
        "\x1b]133;C;cmdline_url=ls%20-la\x07"
        "\r\ntotal 0\r\n"
        "\x1b]133;D;0\x07");
    const auto r2 = tracker->trackedCommandAtViewportRow(2);
    QVERIFY(r2.has_value());
    QCOMPARE(r2->normalizedCommand, qs("ls -la"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(3).has_value());
    QVERIFY(!tracker->trackedCommandAtViewportRow(4).has_value());

    // 3. Missing pendingRef (no OSC 133;B) + CRLF onto blank row 5 at col 0 -> anchors at row 4.
    term.feedVtBytes(
        "> echo no-b\r\n"
        "\x1b]133;C;cmdline_url=echo%20no-b\x07"
        "no-b\r\n"
        "\x1b]133;D;0\x07");
    const auto r4 = tracker->trackedCommandAtViewportRow(4);
    QVERIFY(r4.has_value());
    QCOMPARE(r4->normalizedCommand, qs("echo no-b"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(5).has_value());

    // 4. Normal non-transient prompt keeps pendingRef on original input row (row 6).
    term.feedVtBytes(
        "\x1b]133;A\x07$ \x1b]133;B\x07pwd\r\n"
        "\x1b]133;C\x07/tmp\r\n"
        "\x1b]133;D;0\x07");
    const auto r6 = tracker->trackedCommandAtViewportRow(6);
    QVERIFY(r6.has_value());
    QCOMPARE(r6->normalizedCommand, qs("pwd"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(7).has_value());
}

void TransientPromptTest::testBareOsc133AfterCollapseTaggedVsUntagged() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // 1. Tagged collapse with re-emitted 133;B on collapsed row scrapes and anchors row 0.
    term.feedVtBytes(
        "\x1b]133;A\007ctx\r\n"
        "$ \x1b]133;B\007git diff"
        "\r\x1b[A\x1b[J"
        "\x1b]133;A\007> \x1b]133;B\007git diff\r\n"
        "\x1b]133;C\007diff\r\n"
        "\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto row0 = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(row0.has_value());
    QCOMPARE(row0->normalizedCommand, qs("git diff"));

    // 2. Upward collapse keeping semantic INPUT state on collapsed row (pendingRef still on row 2)
    // triggers collapsedUpward bare scrape on row 0 and anchors row 0.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    term.feedVtBytes(
        "\x1b]133;A\007top\r\n"
        "mid\r\n"
        "$ \x1b]133;B\007git log"
        "\r\x1b[A\x1b[A\x1b[J"
        "git log\r\n"
        "\x1b]133;C\007ok\r\n"
        "\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto collapsedBare = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(collapsedBare.has_value());
    QCOMPARE(collapsedBare->normalizedCommand, qs("git log"));

    // 3. Untagged collapse: collapses upward without emitting 133;B on collapsed row -> Empty.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString log = captureStderr([&]() {
        term.feedVtBytes(
            "\x1b]133;A\007top\r\n"
            "mid\r\n"
            "$ \x1b]133;B\007untagged-cmd"
            "\r\x1b[A\x1b[A\x1b[J"
            "\x1b]133;P;k=i\007> untagged-cmd\r\n"
            "\x1b]133;C\007out\r\n"
            "\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(log.contains(qs("branch_taken=rejected_empty")));
}

void TransientPromptTest::testDuplicateOutputStartDedupAndRejectLockout() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);
    QSignalSpy suggestSpy(&term, &TerminalWidget::commandSuggestionRequested);

    // Consecutive duplicate OUTPUT_START in one cycle records 1 row, count=1, logs rejected_duplicate.
    const QString dupLog = captureStderr([&]() {
        term.feedVtBytes(
            "\x1b]133;A\x07$ \x1b]133;B\x07pytest -q\r\n"
            "\x1b]133;C;cmdline_url=pytest%20-q\x07"
            "\x1b]133;C\x07"
            "1 passed\r\n"
            "\x1b]133;D;0\x07");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->repeatCountFor(qs("pytest -q")), 1);
    QVERIFY(dupLog.contains(qs("seam_type=RULE_DIVERGENCE")));
    QVERIFY(dupLog.contains(qs("event_name=workspace.capture.decision")));
    QVERIFY(dupLog.contains(qs("branch_taken=rejected_duplicate")));
    QVERIFY(!dupLog.contains(qs("pytest")));

    // Rejected secret first OUTPUT_START locks out trailing duplicate bare 133;C too.
    const QString secretLog = captureStderr([&]() {
        term.feedVtBytes(
            "\x1b]133;A\x07$ \x1b]133;B\x07" "echo ok\r\n"
            "\x1b]133;C;cmdline_url=export%20API_KEY%3Dsupersecret123\x07"
            "\x1b]133;C\x07"
            "\x1b]133;D;0\x07");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->repeatCountFor(qs("echo ok")), 0);
    QVERIFY(secretLog.contains(qs("branch_taken=rejected_sensitive")));
    QVERIFY(secretLog.contains(qs("branch_taken=rejected_duplicate")));
    QVERIFY(!secretLog.contains(qs("supersecret123")));

    // Running same safe command across 3 cycles with duplicate 133;C in each triggers 3x suggest once on 3rd.
    for (int i = 0; i < 2; ++i) {
        term.feedVtBytes(
            "\x1b]133;A\x07$ \x1b]133;B\x07pytest -q\r\n"
            "\x1b]133;C;cmdline_url=pytest%20-q\x07"
            "\x1b]133;C\x07"
            "ok\r\n"
            "\x1b]133;D;0\x07");
    }
    QCOMPARE(tracker->repeatCountFor(qs("pytest -q")), 3);
    QCOMPARE(suggestSpy.count(), 1);
    QCOMPARE(suggestSpy.at(0).at(0).toString(), qs("pytest -q"));

    // Isolated malformed cmdline_url cycles each report rejected_control_or_size (never masked as duplicate).
    const QByteArray huge(kMaxCapturedCommandBytes + 64, 'x');
    const int beforeRows = tracker->trackedRowCount();
    const QString poisonLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;C;cmdline_url=" + huge + "\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%20%1b%5b31m\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%0arm\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%09tab\007\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), beforeRows);
    QCOMPARE(poisonLog.count(qs("branch_taken=rejected_control_or_size")), 3);
    QVERIFY(!poisonLog.contains(qs("branch_taken=rejected_duplicate")));
    const auto oversized = filterCapturedCommand(QString(kMaxCommandLength + 1, QLatin1Char('y')), true, false);
    QVERIFY(!oversized.accepted);
    QCOMPARE(oversized.reason, CaptureRejectReason::Oversized);
    QCOMPARE(QLatin1String(captureRejectReasonToken(oversized.reason)),
             QLatin1String("rejected_control_or_size"));
}

void TransientPromptTest::testLastTrackedCommandEvictionRollbackAndReset() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);
    QVERIFY(tracker->lastTrackedCommand().isEmpty());

    for (int i = 1; i <= 260; ++i) {
        const QByteArray cmd = "cmd-" + QByteArray::number(i);
        term.feedVtBytes("\x1b]133;C;cmdline_url=" + cmd + "\x07\x1b]133;D;0\x07");
    }
    QVERIFY(tracker->trackedRowCount() <= CommandTracker::kMaxTrackedCommandRows);
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));

    // Failed transactional shell switch rolls back and preserves lastTrackedCommand.
    GhosttyUnionShell::ShellProfile badProfile;
    badProfile.id = qs("missing-shell");
    badProfile.displayName = qs("Missing");
    badProfile.program = qs("/nonexistent/ghostty-union-missing-shell-binary");
    badProfile.kind = GhosttyUnionShell::ShellKind::PosixSh;
    QVERIFY(!term.switchShellProfile(badProfile));
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));

    // clearTrackedRows preserves lastTrackedCommand; resetSessionTracking clears it.
    tracker->clearTrackedRows();
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));
    tracker->resetSessionTracking();
    QVERIFY(tracker->lastTrackedCommand().isEmpty());
}

QTEST_MAIN(TransientPromptTest)
#include "transient_prompt_test.moc"
