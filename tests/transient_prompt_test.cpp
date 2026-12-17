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

void resetPane(TerminalWidget &term, bool full = false) {
    if (full) term.commandTracker()->resetSessionTracking();
    else term.commandTracker()->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
}

void resizeCols(TerminalWidget &term, int cols) {
    const int cw = std::max(1, term.cellSize().width());
    term.resize(term.activeViewportOffset().x() + term.activeRightPad() + cols * cw, 360);
    QCoreApplication::processEvents();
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
    resetPane(term);
    term.feedVtBytes("\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007cargo test"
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

    // Bare OSC 133;C: fresh 133;A+133;B on collapsed row captures; missing fresh 133;B fails closed as Empty.
    resetPane(term);
    term.feedVtBytes("\x1b]133;A\007ctx\r\n$ \x1b]133;B\007git diff"
                     "\r\x1b[A\x1b[J\x1b]133;A\007> \x1b]133;B\007git diff\r\n\x1b]133;C\007diff\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("git diff"));

    resetPane(term);
    const QString bareCollapseLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007 echo private-note"
                         "\r\r\x1b[A\x1b[A\x1b[J>  echo private-note\r\n\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(bareCollapseLog.contains(qs("branch_taken=rejected_empty")) && !bareCollapseLog.contains(qs("private-note")));

    resetPane(term);
    const QString emptyLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007untagged"
                         "\r\x1b[A\x1b[A\x1b[J\x1b]133;P;k=i\007> untagged\r\n\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(emptyLog.contains(qs("branch_taken=rejected_empty")));
}

void TransientPromptTest::testSoftWrappedTransientPromptAnchorsFirstVisibleRow() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    resizeCols(term, 71);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    const QByteArray longCmd = "echo " + QByteArray(75, 'a');
    const QByteArray encodedCmd = "echo%20" + QByteArray(75, 'a');

    // 2-line (long & short input) and 3-line transient prompts with soft-wrapped collapsed commands anchor on row 0.
    for (const QByteArray &trace : {
             QByteArray("\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007") + longCmd + "\r\x1b[A\x1b[A\x1b[J> " + longCmd + "\r\n\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007",
             QByteArray("\x1b]133;A\007~/repo main\r\n> \x1b]133;B\007short\r\x1b[A\x1b[J> ") + longCmd + "\r\n\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007",
             QByteArray("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007short\r\r\x1b[A\x1b[A\x1b[J> ") + longCmd + "\r\n\x1b]133;C;cmdline_url=" + encodedCmd + "\007ok\r\n\x1b]133;D;0\007"}) {
        resetPane(term);
        term.feedVtBytes(trace);
        QCOMPARE(tracker->trackedRowCount(), 1);
        QVERIFY(tracker->trackedCommandAtViewportRow(0).has_value());
        QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, QString::fromLatin1(longCmd));
        QVERIFY(!tracker->trackedCommandAtViewportRow(1).has_value() && !tracker->trackedCommandAtViewportRow(2).has_value());
    }

    // Packaged Zsh Prompt #1: zle-line-init emits 133;P;k=i + 133;B at (2, 1) on 2-line prompt;
    // wrapped 85-col collapsed command must walk up wrap continuations and anchor on row 0 (NOT row 1).
    resetPane(term);
    resizeCols(term, 80);
    const QByteArray wrapCmd = "echo " + QByteArray(80, 'w');
    const QByteArray wrapCmdUrl = "echo%20" + QByteArray(80, 'w');
    term.feedVtBytes("\x1b]133;A\007~/repo main\r\n$ \x1b]133;P;k=i\007\x1b]133;B\007short"
                     "\r\x1b[A\x1b[J> " + wrapCmd + "\r\n"
                     "\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    QVERIFY(tracker->trackedCommandAtViewportRow(0).has_value() && !tracker->trackedCommandAtViewportRow(1).has_value());
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, QString::fromLatin1(wrapCmd));

    // 3->2 (short + 85-col soft-wrapped) and 2->2 transient collapses anchor on visible command row 1 (NOT header row 0).
    for (const auto &c : QList<std::pair<QByteArray, QString>>{
             {"\x1b]133;A\007line1\r\nline2\r\n> \x1b]133;B\007echo yyyyy\r\x1b[2A\x1b[Jshort1\r\n> echo yyyyy\r\n\x1b]133;C;cmdline_url=echo%20yyyyy\007ok\r\n\x1b]133;D;0\007", qs("echo yyyyy")},
             {"\x1b]133;A\007line1\r\nline2\r\n> \x1b]133;B\007short\r\x1b[2A\x1b[Jshort1\r\n> " + wrapCmd + "\r\n\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007", QString::fromLatin1(wrapCmd)},
             {"\x1b]133;A\007~/long/dir\r\nuser@host$ \x1b]133;B\007echo two_to_two\r\x1b[A\x1b[J~/dir\r\n> echo two_to_two\r\n\x1b]133;C;cmdline_url=echo%20two_to_two\007ok\r\n\x1b]133;D;0\007", qs("echo two_to_two")}}) {
        resetPane(term, true);
        term.feedVtBytes(c.first);
        QCOMPARE(tracker->trackedRowCount(), 1);
        QVERIFY(!tracker->trackedCommandAtViewportRow(0).has_value() && tracker->trackedCommandAtViewportRow(1).has_value() && !tracker->trackedCommandAtViewportRow(2).has_value());
        QCOMPARE(tracker->trackedCommandAtViewportRow(1)->normalizedCommand, c.second);
    }

    // Normal non-transient soft-wrapped single-line prompt (90-char prompt on 71-col pane):
    // bare 133;C, cmdline_url, and mid-prompt narrow resize all preserve normal capture with zero reanchor_applied.
    resizeCols(term, 71);
    const QByteArray deepPrompt = "user@host:/" + QByteArray(78, 'p') + "$ ";
    for (const QByteArray &cSeq : {QByteArray("\x1b]133;C\007"), QByteArray("\x1b]133;C;cmdline_url=git%20status\007")}) {
        resetPane(term);
        const QString log = captureStderr([&]() {
            term.feedVtBytes("\x1b]133;A\007" + deepPrompt + "\x1b]133;B\007git status\r\n" + cSeq + "clean\r\n\x1b]133;D;0\007");
        });
        QCOMPARE(tracker->trackedRowCount(), 1);
        QVERIFY(tracker->trackedCommandAtViewportRow(1).has_value() && !tracker->trackedCommandAtViewportRow(0).has_value());
        QCOMPARE(tracker->trackedCommandAtViewportRow(1)->normalizedCommand, qs("git status"));
        QVERIFY(!log.contains(qs("workspace.capture.reanchor_applied")));
    }

    resetPane(term);
    resizeCols(term, 100);
    term.feedVtBytes("\x1b]133;A\007" + deepPrompt + "\x1b]133;B\007git diff");
    resizeCols(term, 60);
    const QString reflowLog = captureStderr([&]() { term.feedVtBytes("\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007"); });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git diff"));
    QVERIFY(!reflowLog.contains(qs("workspace.capture.reanchor_applied")));

    // Wide CJK glyph at right margin across 20->19 col SIGWINCH reflow preserves prompt fingerprint cleanly.
    resetPane(term);
    resizeCols(term, 20);
    term.feedVtBytes("\x1b]133;A\007123456789012345678\xE4\xB8\xAD $ \x1b]133;B\007echo cjk_ok");
    resizeCols(term, 19);
    const QString cjkLog = captureStderr([&]() { term.feedVtBytes("\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007"); });
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("echo cjk_ok"));
    QVERIFY(!cjkLog.contains(qs("workspace.capture.reanchor_applied")));

    // 1-line wrapped transient prompt & 2-line incremental prefix-skip transient redraw:
    // cmdline_url anchors row 0; bare 133;C leading-space secret fails closed with zero rows.
    resizeCols(term, 80);
    const QByteArray wrap1LinePrompt = "user@host:/" + QByteArray(84, 'd') + "$ ";
    const QByteArray secretWrapCmd = " export API_KEY=" + QByteArray(70, 'p') + "_SECRET_9999";
    for (const QByteArray &urlTrace : {
             QByteArray("\x1b]133;A\007") + wrap1LinePrompt + "\x1b]133;B\007short\r\x1b[A\x1b[J> " + wrapCmd + "\r\n\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007",
             QByteArray("\x1b]133;A\007prefix-prompt  extra\r\n$ \x1b]133;B\007short\x1b[A\r\x1b[15C\x1b[J > ") + wrapCmd + "\r\n\x1b]133;C;cmdline_url=" + wrapCmdUrl + "\007ok\r\n\x1b]133;D;0\007"}) {
        resetPane(term, true);
        term.feedVtBytes(urlTrace);
        QCOMPARE(tracker->trackedRowCount(), 1);
        QVERIFY(tracker->trackedCommandAtViewportRow(0).has_value() && !tracker->trackedCommandAtViewportRow(1).has_value());
        QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, QString::fromLatin1(wrapCmd));
    }
    for (const QByteArray &bareTrace : {
             QByteArray("\x1b]133;A\007") + wrap1LinePrompt + "\x1b]133;B\007" + secretWrapCmd + "\r\x1b[2A\x1b[J> " + secretWrapCmd + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
             QByteArray("\x1b]133;A\007prefix-prompt  extra\r\n$ \x1b]133;B\007") + secretWrapCmd + "\x1b[2A\r\x1b[15C\x1b[J > " + secretWrapCmd + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007"}) {
        resetPane(term, true);
        const QString sLog = captureStderr([&]() { term.feedVtBytes(bareTrace); });
        QCOMPARE(tracker->trackedRowCount(), 0);
        QVERIFY(tracker->lastTrackedCommand().isEmpty() && sLog.contains(qs("branch_taken=rejected_empty")) && !sLog.contains(qs("SECRET_9999")));
    }
}

void TransientPromptTest::testUnwrappedMultilineBareOsc133AndPowerShellSecretRejection() {
    TerminalWidget term(QDir::tempPath(), nullptr, /*startShell=*/false);
    term.resize(640, 360);
    CommandTracker *tracker = term.commandTracker();
    QVERIFY(tracker != nullptr);

    // Unwrapped multiline bare OSC 133;C (normal & blank-first-line) must fail closed as ControlChars.
    for (const QByteArray &body : {QByteArray("echo hello\r\nrm -rf /tmp/demo"), QByteArray("\r\necho second_line")}) {
        resetPane(term, true);
        const QString mLog = captureStderr([&]() {
            term.feedVtBytes("\x1b]133;A\007$ \x1b]133;B\007" + body + "\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
        });
        QCOMPARE(tracker->trackedRowCount(), 0);
        QVERIFY(mLog.contains(qs("branch_taken=rejected_control_or_size")));
    }

    // Transient collapses (2-line pasted, leftward shrink, add_newline, empty-PS1, PS0-after-WINCH,
    // newline-terminated -> empty, whitespace-shrink, and space-only prompt) all fail closed on bare 133;C.
    const QList<QByteArray> collapseBareCases = {
        "\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007 export API_KEY=supersecret\r\n  echo secret_live_widget_leak"
        "\r\x1b[2A\x1b[J>  export API_KEY=supersecret\r\n  echo secret_live_widget_leak\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007echo first_line\r\necho second_line"
        "\r\x1b[2A\x1b[J> echo first_line\r\necho second_line\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007user@host:/very/long/dir$ \x1b]133;B\007 export API_KEY=supersecret_tail_leak"
        "\r\x1b[J>  export API_KEY=supersecret_tail_leak\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007\r\nuser@host:/very/long/dir$ \x1b]133;B\007 export API_KEY=supersecret_prod_token_999"
        "\r\x1b[J> export API_KEY=supersecret_prod_token_999\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007header-row-untouched\r\nuser@host:/very/long/dir$ \x1b]133;B\007 export API_KEY=supersecret_tail_leak"
        "\r\x1b[J> export API_KEY=supersecret_tail_leak\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007\r\necho secret_line2"
        "\r\x1b[2A\x1b[J\r\necho secret_line2\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007~/dir\r\nuser@host:/very/long/dir$ \x1b]133;B\007x\r\x1b[Kuser@host:/very/long/dir$ \x1b]133;B\007 export API_KEY=supersecret_after_winch_999"
        "\r\x1b[J> export API_KEY=supersecret_after_winch_999\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007user@host ~/repo\r\n\x1b]133;B\007 export API_KEY=supersecret\r\x1b[A\x1b[J\r\nexport API_KEY=supersecret\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007user@host $ \x1b]133;B\007 my_private_cmd\r\x1b[Juser@host$  my_private_cmd\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
        "\x1b]133;A\007    \x1b]133;B\007 secret_cmd\r\x1b[J    secret_cmd\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007",
    };
    for (const QByteArray &trace : collapseBareCases) {
        resetPane(term, true);
        const QString cLog = captureStderr([&]() { term.feedVtBytes(trace); });
        QCOMPARE(tracker->trackedRowCount(), 0);
        QVERIFY(tracker->lastTrackedCommand().isEmpty());
        QVERIFY(cLog.contains(qs("branch_taken=rejected_empty")) && !cLog.contains(qs("prod_token_999")));
    }

    // Normal 2-line prompt (1-line accepted, 2-line rejected as ControlChars) & non-regression cases.
    resetPane(term, true);
    term.feedVtBytes("\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007git status\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedRowCount(), 1);
    QCOMPARE(tracker->lastTrackedCommand(), qs("git status"));

    resetPane(term, true);
    const QString norm2Log = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007echo line1\r\necho line2\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(norm2Log.contains(qs("branch_taken=rejected_control_or_size")));

    // Non-regression: Bash 2-line Ctrl+R, Bash 2-line wrapped line 2 redraw, and 2-line line-1 right-side status clear.
    resizeCols(term, 71);
    const QByteArray wrapLine2 = "user@host:/" + QByteArray(78, 'p') + "$ ";
    for (const auto &okCase : QList<std::pair<QByteArray, QString>>{
             {"\x1b]133;A\007~/dir\r\n$ \x1b]133;B\007x\r\x1b[K$ \x1b]133;B\007echo ok\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007", qs("echo ok")},
             {"\x1b]133;A\007~/dir\r\n" + wrapLine2 + "\x1b]133;B\007x\r\x1b[A\x1b[J" + wrapLine2 + "\x1b]133;B\007echo bash_2line_wrap_winch\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007", qs("echo bash_2line_wrap_winch")},
             {"\x1b]133;A\007~/repo   git:main\r\n$ \x1b]133;B\007echo line1_rprompt_cleared\r\n\x1b[2A\x1b[9G\x1b[K\x1b[2B\r\x1b]133;C\007ok\r\n\x1b]133;D;0\007", qs("echo line1_rprompt_cleared")}}) {
        resetPane(term, true);
        const QString okLog = captureStderr([&]() { term.feedVtBytes(okCase.first); });
        QCOMPARE(tracker->trackedRowCount(), 1);
        QCOMPARE(tracker->lastTrackedCommand(), okCase.second);
        QVERIFY(!okLog.contains(qs("workspace.capture.reanchor_applied")));
    }

    // Explicit %20 sentinel on degenerate PROMPT=$'\n' -> '' fails closed as LeadingWhitespace.
    resetPane(term, true);
    const QString sentinelLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007\r\n\x1b]133;B\007echo secret_tail\r\n\x1b]133;C;cmdline_url=%20\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(tracker->lastTrackedCommand().isEmpty() && sentinelLog.contains(qs("branch_taken=rejected_leading_space")));

    // PowerShell bare 133;C secret variable assignments fail closed in CommandFilter.
    resetPane(term, true);
    for (const QByteArray &secretCmd : {QByteArray("$env:API_KEY = 'supersecret123'"),
                                        QByteArray("$env:TOKEN=secret"),
                                        QByteArray("$password = 'supersecret123'")}) {
        const QString psSecLog = captureStderr([&]() {
            term.feedVtBytes("\x1b]133;A\007PS> \x1b]133;B\007" + secretCmd + "\r\n\x1b]133;C\007\x1b]133;D;0\007");
        });
        QVERIFY(psSecLog.contains(qs("branch_taken=rejected_sensitive")) && !psSecLog.contains(qs("supersecret123")));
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
