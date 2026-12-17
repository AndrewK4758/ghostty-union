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
using namespace GhosttyUnionShell;
using GhosttyUnionTest::captureStderr;

namespace {

inline QString qs(const char *s) { return QString::fromUtf8(s); }

ShellProfile makeProfile(const QString &id, const QString &program, ShellKind kind) {
    ShellProfile p; p.id = id; p.displayName = id; p.program = program; p.kind = kind; return p;
}

} // namespace

class TransientPromptTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }
    void testIsolationEnvironmentActive();
    void testTransientCollapseAnchorAndBareScrapingFailClosed();
    void testSoftWrappedTransientPromptAnchorsFirstVisibleRow();
    void testUnwrappedMultilineBareOsc133AndPowerShellSecretRejection();
    void testDuplicateOutputStartDedupAndLastTrackedLifecycle();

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

void TransientPromptTest::testTransientCollapseAnchorAndBareScrapingFailClosed() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // Powerlevel10k 3-line prompt collapsing upward 2 rows to row 0 + reanchor seam log.
    const QString log = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top-info\r\nmid-info\r\n$ \x1b]133;B\007git status -sb"
                         "\r\r\x1b[A\x1b[A\x1b[J> git status -sb\r\n"
                         "\x1b]133;C;cmdline_url=git%20status%20-sb\007## main\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("git status -sb"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value() && !tracker->trackedCommandAtViewportRow(2).has_value());
    QCOMPARE(tracker->repeatCountFor(qs("git status -sb")), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git status -sb"));
    QVERIFY(log.contains(qs("seam_type=UNSOUND_CONDITION")) && log.contains(qs("event_name=workspace.capture.reanchor_applied")) && !log.contains(qs("git status")));

    // Starship 1-row collapse, pre-CRLF collapse, missing pendingRef, and normal prompt.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007cargo test"
                     "\r\x1b[A\x1b[J> cargo test\r\n\x1b]133;C;cmdline_url=cargo%20test\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("cargo test"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    term.feedVtBytes("\x1b]133;A\007l0\r\nl1\r\n> \x1b]133;B\007ls -la"
                     "\r\x1b[A\x1b[A\x1b[J> ls -la\x1b]133;C;cmdline_url=ls%20-la\007\r\ntotal 0\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(2)->normalizedCommand, qs("ls -la"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(3).has_value() && !tracker->trackedCommandAtViewportRow(4).has_value());

    term.feedVtBytes("> echo no-b\r\n\x1b]133;C;cmdline_url=echo%20no-b\007no-b\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(4)->normalizedCommand, qs("echo no-b"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(5).has_value());

    term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007pwd\r\n\x1b]133;C\007/tmp\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(6)->normalizedCommand, qs("pwd"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(7).has_value());

    // Bare OSC 133;C with fresh 133;A + 133;B on the collapsed row still captures accurately.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007ctx\r\n$ \x1b]133;B\007git diff"
                     "\r\x1b[A\x1b[J\x1b]133;A\007> \x1b]133;B\007git diff\r\n\x1b]133;C\007diff\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("git diff"));

    // Bare OSC 133;C after upward collapse WITHOUT fresh 133;B (even with leading-space command) fails closed as Empty.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString bareCollapseLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007 echo private-note"
                         "\r\r\x1b[A\x1b[A\x1b[J>  echo private-note\r\n\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(bareCollapseLog.contains(qs("branch_taken=rejected_empty")));
    QVERIFY(!bareCollapseLog.contains(qs("private-note")));

    // Untagged collapse redrawing with 133;P;k=i and no 133;B also fails closed as Empty.
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString emptyLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007untagged"
                         "\r\x1b[A\x1b[A\x1b[J\x1b]133;P;k=i\007> untagged\r\n\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(emptyLog.contains(qs("branch_taken=rejected_empty")));
}

void TransientPromptTest::testSoftWrappedTransientPromptAnchorsFirstVisibleRow() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    // Size terminal to ~71 columns so an 80-char command wraps onto row 1.
    const int cw = std::max(1, term.cellSize().width());
    const int padX = term.activeViewportOffset().x();
    term.resize(padX + term.activeRightPad() + 71 * cw, 360);
    QCoreApplication::processEvents();
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    const QByteArray longCmd = "echo " + QByteArray(75, 'a');
    const QByteArray encodedCmd = "echo%20" + QByteArray(75, 'a');

    // 2-line transient prompt collapsing onto row 0 with soft-wrapped command spanning rows 0..1.
    term.feedVtBytes("\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007" + longCmd +
                     "\r\x1b[A\x1b[A\x1b[J> " + longCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto r0TwoLine = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0TwoLine.has_value());
    QCOMPARE(r0TwoLine->normalizedCommand, QString::fromLatin1(longCmd));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());
    QVERIFY(!tracker->trackedCommandAtViewportRow(2).has_value());

    // 2-line transient prompt where pendingRef is on row 1 and collapsed wrapped command lands on rows 0..1 -> cursor row 2.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007short"
                     "\r\x1b[A\x1b[J> " + longCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto r0TwoLineWrap = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0TwoLineWrap.has_value());
    QCOMPARE(r0TwoLineWrap->normalizedCommand, QString::fromLatin1(longCmd));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    // 3-line transient prompt collapsing onto row 0 with soft-wrapped command spanning rows 0..1 -> blank row 2.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007short"
                     "\r\r\x1b[A\x1b[A\x1b[J> " + longCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto r0ThreeLine = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0ThreeLine.has_value());
    QCOMPARE(r0ThreeLine->normalizedCommand, QString::fromLatin1(longCmd));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());
    QVERIFY(!tracker->trackedCommandAtViewportRow(2).has_value());

    // Normal non-transient soft-wrapped single-line prompt (90-char prompt on 71-col pane) must NOT be
    // treated as a transient collapse: bare 133;C captures on row 1, cmdline_url anchors on row 1, zero reanchor_applied.
    const QByteArray deepPrompt = "user@host:/" + QByteArray(78, 'p') + "$ ";
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString bareWrapLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007" + deepPrompt + "\x1b]133;B\007git status\r\n"
                         "\x1b]133;C\007clean\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto bareWrapRow1 = tracker->trackedCommandAtViewportRow(1);
    QVERIFY(bareWrapRow1.has_value());
    QCOMPARE(bareWrapRow1->normalizedCommand, qs("git status"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(0).has_value());
    QVERIFY(!bareWrapLog.contains(qs("workspace.capture.reanchor_applied")));

    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString urlWrapLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007" + deepPrompt + "\x1b]133;B\007git status\r\n"
                         "\x1b]133;C;cmdline_url=git%20status\007clean\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto urlWrapRow1 = tracker->trackedCommandAtViewportRow(1);
    QVERIFY(urlWrapRow1.has_value());
    QCOMPARE(urlWrapRow1->normalizedCommand, qs("git status"));
    QVERIFY(!tracker->trackedCommandAtViewportRow(0).has_value());
    QVERIFY(!urlWrapLog.contains(qs("workspace.capture.reanchor_applied")));

    // Mid-prompt narrow resize causing a normal prompt to reflow onto a wrap-continuation row before bare 133;C.
    tracker->clearTrackedRows();
    term.resize(padX + term.activeRightPad() + 100 * cw, 360);
    QCoreApplication::processEvents();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007" + deepPrompt + "\x1b]133;B\007git diff");
    term.resize(padX + term.activeRightPad() + 60 * cw, 360);
    QCoreApplication::processEvents();
    const QString reflowLog = captureStderr([&]() {
        term.feedVtBytes("\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git diff"));
    QVERIFY(!reflowLog.contains(qs("workspace.capture.reanchor_applied")));

    // 1-line wrapped transient prompt (97-col prompt on 80-col pane collapsing to row 0 with wrapped cmd):
    // cmdline_url anchors on row 0; bare 133;C with leading-space secret fails closed with zero rows.
    term.resize(padX + term.activeRightPad() + 80 * cw, 360);
    QCoreApplication::processEvents();
    const QByteArray wrap1LinePrompt = "user@host:/" + QByteArray(84, 'd') + "$ ";
    const QByteArray wrapCmd = "echo " + QByteArray(80, 'w');
    const QByteArray wrapCmdUrl = "echo%20" + QByteArray(80, 'w');
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007" + wrap1LinePrompt + "\x1b]133;B\007short"
                     "\r\x1b[A\x1b[J> " + wrapCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto r0OneLineWrap = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0OneLineWrap.has_value());
    QCOMPARE(r0OneLineWrap->normalizedCommand, QString::fromLatin1(wrapCmd));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    // 97-col prompt + 98-col secretWrapCmd spans rows 0..2, so collapsing back to row 0 moves up 2 rows.
    const QByteArray secretWrapCmd = " export API_KEY=" + QByteArray(70, 'p') + "_SECRET_9999";
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString bareWrap1Log = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007" + wrap1LinePrompt + "\x1b]133;B\007" + secretWrapCmd +
                         "\r\x1b[2A\x1b[J> " + secretWrapCmd + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(tracker->lastTrackedCommand().isEmpty());
    QVERIFY(bareWrap1Log.contains(qs("branch_taken=rejected_empty")) && !bareWrap1Log.contains(qs("SECRET_9999")));

    // 2-line incremental prefix-skip transient redraw leaving (0,0) as SEMANTIC_PROMPT:
    // cmdline_url anchors on row 0; bare 133;C leading-space secret fails closed with zero rows.
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007prefix-prompt  extra\r\n$ \x1b]133;B\007short"
                     "\x1b[A\r\x1b[15C\x1b[J > " + wrapCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    const auto r0PrefixSkip = tracker->trackedCommandAtViewportRow(0);
    QVERIFY(r0PrefixSkip.has_value());
    QCOMPARE(r0PrefixSkip->normalizedCommand, QString::fromLatin1(wrapCmd));
    QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value());

    // 2-line prompt + 98-col secretWrapCmd spans rows 0..2, so incremental collapse to row 0 moves up 2 rows.
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString barePrefixSkipLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007prefix-prompt  extra\r\n$ \x1b]133;B\007" + secretWrapCmd +
                         "\x1b[2A\r\x1b[15C\x1b[J > " + secretWrapCmd + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(tracker->lastTrackedCommand().isEmpty());
    QVERIFY(barePrefixSkipLog.contains(qs("branch_taken=rejected_empty")) && !barePrefixSkipLog.contains(qs("SECRET_9999")));
}

void TransientPromptTest::testUnwrappedMultilineBareOsc133AndPowerShellSecretRejection() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // Unwrapped multiline bare OSC 133;C (hard CRLF without PS2) must fail closed as ControlChars.
    const QString multiLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007echo hello\r\nrm -rf /tmp/demo\r\n"
                         "\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(multiLog.contains(qs("branch_taken=rejected_control_or_size")));

    // Normal 1-line prompt + blank first line multiline bare 133;C fails closed as ControlChars.
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString blankFirstLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007\r\necho second_line\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(blankFirstLog.contains(qs("branch_taken=rejected_control_or_size")));

    // 2-line transient prompt + 2-line pasted/Esc+Enter command (secret & benign) with bare 133;C fail closed.
    for (const QByteArray &pair : {QByteArray(" export API_KEY=supersecret\r\n  echo secret_live_widget_leak"),
                                   QByteArray("echo first_line\r\necho second_line")}) {
        tracker->resetSessionTracking();
        term.feedVtBytes("\x1b[2J\x1b[H");
        const QString log2 = captureStderr([&]() {
            term.feedVtBytes("\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007" + pair +
                             "\r\x1b[2A\x1b[J> " + pair + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
        });
        QCOMPARE(tracker->trackedRowCount(), 0);
        QVERIFY(tracker->lastTrackedCommand().isEmpty());
        QVERIFY(log2.contains(qs("branch_taken=rejected_empty")) && !log2.contains(qs("secret_live_widget_leak")));
    }

    // 1-line unwrapped leftward transient prompt + secret bare 133;C fails closed (zero tail leak).
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString leftLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007user@host:/very/long/dir$ \x1b]133;B\007 export API_KEY=supersecret_tail_leak"
                         "\r\x1b[J>  export API_KEY=supersecret_tail_leak\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(tracker->lastTrackedCommand().isEmpty() && leftLog.contains(qs("branch_taken=rejected_empty")));

    // Normal 2-line prompt (no collapse): 1-line command accepted; 2-line pasted command rejected as ControlChars.
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007git status\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git status"));
    tracker->resetSessionTracking();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString norm2Log = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007echo line1\r\necho line2\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(norm2Log.contains(qs("branch_taken=rejected_control_or_size")));

    // PowerShell bare 133;C secret variable assignments fail closed in CommandFilter.
    for (const QByteArray &secretCmd : {QByteArray("$env:API_KEY = 'supersecret123'"),
                                        QByteArray("$env:TOKEN=secret"),
                                        QByteArray("$password = 'supersecret123'")}) {
        const QString psSecLog = captureStderr([&]() {
            term.feedVtBytes("\x1b]133;A\007PS> \x1b]133;B\007" + secretCmd + "\r\n\x1b]133;C\007\x1b]133;D;0\007");
        });
        QVERIFY(psSecLog.contains(qs("branch_taken=rejected_sensitive")));
        QVERIFY(!psSecLog.contains(qs("supersecret123")));
    }
    QCOMPARE(tracker->trackedRowCount(), 0);
}

void TransientPromptTest::testDuplicateOutputStartDedupAndLastTrackedLifecycle() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    WorkspaceRegistry reg(dir.filePath(qs("workspaces.json")));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    term.setWorkspaceRegistry(&reg);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker && tracker->lastTrackedCommand().isEmpty());
    QSignalSpy suggestSpy(&term, &TerminalWidget::commandSuggestionRequested);

    const QString dupLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007pytest -q\r\n"
                         "\x1b]133;C;cmdline_url=pytest%20-q\007\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->repeatCountFor(qs("pytest -q")), 1);
    QVERIFY(dupLog.contains(qs("seam_type=RULE_DIVERGENCE")) && dupLog.contains(qs("branch_taken=rejected_duplicate")) && !dupLog.contains(qs("pytest")));

    const QString secretLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007echo ok\r\n"
                         "\x1b]133;C;cmdline_url=export%20API_KEY%3Dsupersecret123\007\x1b]133;C\007\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->repeatCountFor(qs("echo ok")), 0);
    QVERIFY(secretLog.contains(qs("branch_taken=rejected_sensitive")) && secretLog.contains(qs("branch_taken=rejected_duplicate")) && !secretLog.contains(qs("supersecret123")));

    for (int i = 0; i < 2; ++i) {
        term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007pytest -q\r\n"
                         "\x1b]133;C;cmdline_url=pytest%20-q\007\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    }
    QCOMPARE(tracker->repeatCountFor(qs("pytest -q")), 3);
    QCOMPARE(suggestSpy.count(), 1);

    const int beforeRows = tracker->trackedRowCount();
    const QString poisonLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;C;cmdline_url=" + QByteArray(kMaxCapturedCommandBytes + 64, 'x') + "\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%20%1b%5b31m\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%0arm\007\x1b]133;D;0\007");
        term.feedVtBytes("\x1b]133;C;cmdline_url=echo%09tab\007\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), beforeRows);
    QCOMPARE(poisonLog.count(qs("branch_taken=rejected_control_or_size")), 3);
    QVERIFY(!poisonLog.contains(qs("branch_taken=rejected_duplicate")));
    QCOMPARE(filterCapturedCommand(QString(kMaxCommandLength + 1, QLatin1Char('y')), true, false).reason,
             CaptureRejectReason::Oversized);

    for (int i = 1; i <= 260; ++i) {
        term.feedVtBytes("\x1b]133;C;cmdline_url=cmd-" + QByteArray::number(i) + "\007\x1b]133;D;0\007");
    }
    QVERIFY(tracker->trackedRowCount() <= CommandTracker::kMaxTrackedCommandRows);
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));
    QVERIFY(!term.switchShellProfile(makeProfile(qs("bad"), qs("/nonexistent/ghostty-union-missing-shell"), ShellKind::PosixSh)));
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));
    tracker->clearTrackedRows();
    QCOMPARE(tracker->lastTrackedCommand(), qs("cmd-260"));
    tracker->resetSessionTracking();
    QVERIFY(tracker->lastTrackedCommand().isEmpty());
}

QTEST_MAIN(TransientPromptTest)
#include "transient_prompt_test.moc"
