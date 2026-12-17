#include "CommandFilter.h"
#include "CommandTracker.h"
#include "PaneHistory.h"
#include "ShellIntegrationScripts.h"
#include "ShellLauncher.h"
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

QString decodePsUtf16LeB64(const QString &b64) {
    const QByteArray raw = QByteArray::fromBase64(b64.toLatin1());
    if (raw.size() % 2 != 0) return {};
    QString out;
    out.reserve(raw.size() / 2);
    for (qsizetype i = 0; i < raw.size(); i += 2) {
        out.append(QChar(static_cast<char16_t>(static_cast<unsigned char>(raw[i]) |
                                               (static_cast<unsigned char>(raw[i + 1]) << 8))));
    }
    return out;
}

bool isPureBase64(const QString &s) {
    if (s.isEmpty()) return false;
    for (const QChar c : s) {
        const ushort u = c.unicode();
        if (!((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') ||
              u == '+' || u == '/' || u == '=')) return false;
    }
    return true;
}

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
    void testTransientCollapseAnchorAndBareScraping();
    void testDuplicateOutputStartDedupAndLastTrackedLifecycle();
    void testLiveZshSingleOsc133CoordinationGuardsAndOptOut();
    void testCrossOsGhosttyResourcesAndOsc133OptOutPrecedence();
    void testCrossOsPowerShellEncodedInitGuardsDiagnosticsAndPassiveShells();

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

void TransientPromptTest::testTransientCollapseAnchorAndBareScraping() {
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

    // Bare OSC 133;C after collapse: tagged re-emitted 133;B, collapsed input-state, and untagged fail-closed.
    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007ctx\r\n$ \x1b]133;B\007git diff"
                     "\r\x1b[A\x1b[J\x1b]133;A\007> \x1b]133;B\007git diff\r\n\x1b]133;C\007diff\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("git diff"));

    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007git log"
                     "\r\x1b[A\x1b[A\x1b[Jgit log\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
    QCOMPARE(tracker->trackedCommandAtViewportRow(0)->normalizedCommand, qs("git log"));

    tracker->clearTrackedRows();
    term.feedVtBytes("\x1b[2J\x1b[H");
    const QString emptyLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007top\r\nmid\r\n$ \x1b]133;B\007untagged"
                         "\r\x1b[A\x1b[A\x1b[J\x1b]133;P;k=i\007> untagged\r\n\x1b]133;C\007out\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(tracker->trackedRowCount(), 0);
    QVERIFY(emptyLog.contains(qs("branch_taken=rejected_empty")));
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

void TransientPromptTest::testLiveZshSingleOsc133CoordinationGuardsAndOptOut() {
#ifdef Q_OS_WIN
    QSKIP("Live Zsh integration runs on POSIX hosts.");
#else
    const QString zshExe = QStandardPaths::findExecutable(qs("zsh"));
    if (zshExe.isEmpty()) QSKIP("zsh executable not installed.");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString zshenvPath = dir.filePath(qs(".zshenv"));
    QFile f(zshenvPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray script = GhosttyUnionHistory::zshEnvWrapperScript();
    QCOMPARE(f.write(script), script.size());
    f.close();

    auto runZsh = [&](const QString &code, const QMap<QString, QString> &extraEnv = {}) -> QByteArray {
        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(qs("HOME"), dir.path()); env.insert(qs("ZDOTDIR"), dir.path());
        for (const char *k : {"GHOSTTY_UNION_NO_OSC133", "GHOSTTY_UNION_GHOSTTY_ZSHENV",
                              "GHOSTTY_UNION_ORIG_ZDOTDIR", "GHOSTTY_ZSH_ZDOTDIR", "GHOSTTY_UNION_PANE_HISTFILE"}) env.remove(QLatin1String(k));
        for (auto it = extraEnv.constBegin(); it != extraEnv.constEnd(); ++it) env.insert(it.key(), it.value());
        proc.setProcessEnvironment(env);
        proc.start(zshExe, {qs("-i"), qs("-f"), qs("-c"), code, qs("--"), zshenvPath});
        return proc.waitForFinished(5000) ? proc.readAllStandardOutput() : QByteArray{};
    };

    const QByteArray coordOut = runZsh(qs(
        "setopt ksh_arrays; source \"$1\"; "
        "GHOSTTY_SHELL_FEATURES='cursor,title'; _ghostty_state=0; _ghostty_fd=1; "
        "_ghostty_saved_ps1='$ '; _ghostty_saved_ps2='> '; _ghostty_marked_ps1='MARKED'; PS1='MARKED'; "
        "_ghostty_preexec() { print -r -- 'OLD_PREEXEC'; }; "
        "_ghostty_deferred_init() { preexec_functions+=(_ghostty_preexec); precmd_functions=(${precmd_functions:#_ghostty_deferred_init}); unfunction _ghostty_deferred_init; }; "
        "precmd_functions=(_ghostty_union_osc133_precmd _ghostty_deferred_init); "
        "_ghostty_union_osc133_precmd; _ghostty_deferred_init; _ghostty_union_osc133_precmd; "
        "for fn in \"${preexec_functions[@]}\"; do \"$fn\" \"git commit -m 'a;b=c 100% café'\"; done; "
        "print -r -- \"|STATE=$_ghostty_state|PS1=$PS1|HASOLD=${preexec_functions[(Ie)_ghostty_preexec]}|\""
    ));
    QVERIFY(!coordOut.contains("OLD_PREEXEC") && coordOut.count("\x1b]133;C") == 1);
    QVERIFY(coordOut.contains("\x1b]133;C;cmdline_url=git%20commit%20-m%20%27a%3Bb%3Dc%20100%25%20caf%C3%A9%27\x07"));
    QVERIFY(coordOut.contains("\x1b]2;git commit -m 'a;b=c 100% caf") && coordOut.contains("\x1b[0 q") && coordOut.contains("|STATE=1|PS1=$ |HASOLD=0|"));

    const QByteArray standaloneOut = runZsh(qs(
        "source \"$1\"; PS1='$ '; _ghostty_union_osc133_precmd >/dev/null; "
        "print -rn -- \"PS1=$PS1|\"; _ghostty_union_osc133_preexec 'cargo build --release'"));
    QVERIFY(standaloneOut.contains("\x1b]133;B\x07") && standaloneOut.count("\x1b]133;C") == 1);
    QVERIFY(standaloneOut.contains("\x1b]133;C;cmdline_url=cargo%20build%20--release\x07"));

    const QByteArray guardOut = runZsh(qs(
        "source \"$1\"; _ghostty_union_emit_133c ' private-cmd'; "
        "_ghostty_union_emit_133c $'line1\\nline2'; _ghostty_union_emit_133c $'esc\\e[31m'; "
        "long=$(printf 'a%.0s' {1..4100}); _ghostty_union_emit_133c \"$long\""));
    QCOMPARE(guardOut.count("\x1b]133;C\x07"), 4);
    QVERIFY(!guardOut.contains("cmdline_url"));

    const QString origZdot = dir.filePath(qs("orig-zdot"));
    QVERIFY(QDir().mkpath(origZdot));
    const QByteArray optOut = runZsh(
        qs("source \"$1\"; print -r -- \"Z=$ZDOTDIR|PC=${#precmd_functions}|PE=${#preexec_functions}\""),
        {{qs("GHOSTTY_UNION_NO_OSC133"), qs("1")}, {qs("GHOSTTY_UNION_ORIG_ZDOTDIR"), origZdot}});
    QVERIFY(optOut.contains(("Z=" + origZdot + "|PC=0|PE=0").toUtf8()));
#endif
}

void TransientPromptTest::testCrossOsGhosttyResourcesAndOsc133OptOutPrecedence() {
    ShellLaunchRequest req;
    req.profile = makeProfile(qs("zsh"), qs("/bin/zsh"), ShellKind::PosixZsh);
    req.targetOs = TargetOs::MacOS; req.hasGhosttyResources = true;
    const auto macPlan = compileLaunchPlan(req);
    QVERIFY(macPlan.valid);
    QCOMPARE(macPlan.envSet.value(qs("GHOSTTY_RESOURCES_DIR")), qs("/Applications/Ghostty.app/Contents/Resources/ghostty"));
    QCOMPARE(macPlan.envSet.value(qs("GHOSTTY_BIN_DIR")), qs("/Applications/Ghostty.app/Contents/MacOS"));

    req.targetOs = TargetOs::Linux;
    const auto linPlan = compileLaunchPlan(req);
    QCOMPARE(linPlan.envSet.value(qs("GHOSTTY_RESOURCES_DIR")), qs("/usr/share/ghostty"));
    QCOMPARE(linPlan.envSet.value(qs("GHOSTTY_BIN_DIR")), qs("/usr/bin"));
    req.hasGhosttyResources = false;
    const auto noRes = compileLaunchPlan(req);
    QVERIFY(noRes.valid && !noRes.envSet.contains(qs("GHOSTTY_RESOURCES_DIR")) && !noRes.envSet.contains(qs("GHOSTTY_BIN_DIR")));

    for (const TargetOs os : {TargetOs::Linux, TargetOs::MacOS, TargetOs::Windows}) {
        ShellLaunchRequest psReq;
        psReq.profile = makeProfile(qs("pwsh"), os == TargetOs::Windows ? qs("pwsh.exe") : qs("/usr/bin/pwsh"), ShellKind::PowerShell);
        psReq.targetOs = os; psReq.disableOsc133Integration = true;
        const auto hostOff = compileLaunchPlan(psReq);
        QCOMPARE(hostOff.envSet.value(qs("GHOSTTY_UNION_NO_OSC133")), qs("1"));
        QVERIFY(!hostOff.win32CommandLine.contains(qs("-EncodedCommand")) && !hostOff.posixArgv.contains(qs("-EncodedCommand")));

        const QString key = (os == TargetOs::Windows) ? qs("ghostty_union_no_osc133") : qs("GHOSTTY_UNION_NO_OSC133");
        psReq.disableOsc133Integration = false; psReq.profile.env.insert(key, qs("1"));
        const auto profOff = compileLaunchPlan(psReq);
        QCOMPARE(profOff.envSet.value(qs("GHOSTTY_UNION_NO_OSC133")), qs("1"));
        QVERIFY(!profOff.win32CommandLine.contains(qs("-EncodedCommand")) && !profOff.posixArgv.contains(qs("-EncodedCommand")));

        psReq.disableOsc133Integration = true; psReq.profile.env.clear(); psReq.profile.env.insert(key, qs("0"));
        const auto profOn = compileLaunchPlan(psReq);
        QVERIFY(profOn.envSet.value(qs("GHOSTTY_UNION_NO_OSC133")) != qs("1"));
        QVERIFY(os == TargetOs::Windows ? profOn.win32CommandLine.contains(qs("-EncodedCommand"))
                                        : profOn.posixArgv.contains(qs("-EncodedCommand")));
    }
}

void TransientPromptTest::testCrossOsPowerShellEncodedInitGuardsDiagnosticsAndPassiveShells() {
    for (const TargetOs os : {TargetOs::Windows, TargetOs::Linux, TargetOs::MacOS}) {
        ShellLaunchRequest req;
        req.profile = makeProfile(qs("pwsh"), os == TargetOs::Windows ? qs("C:/Program Files/PowerShell/7/pwsh.exe") : qs("/usr/bin/pwsh"), ShellKind::PowerShell);
        req.targetOs = os; req.enablePaneHistory = true;
        req.paneHistoryPath = os == TargetOs::Windows ? qs("C:/Users/dev/p1.history") : qs("/tmp/p1.history");
        const auto plan = compileLaunchPlan(req);
        QVERIFY(plan.valid && plan.historyMode == HistoryMode::PowerShellPsReadLine);
        QString encoded;
        if (os == TargetOs::Windows) {
            const qsizetype idx = plan.win32CommandLine.indexOf(qs("-NoExit -EncodedCommand "));
            QVERIFY(idx > 0);
            encoded = plan.win32CommandLine.mid(idx + 24).trimmed();
        } else {
            const qsizetype idx = plan.posixArgv.indexOf(qs("-EncodedCommand"));
            QVERIFY(idx > 1 && plan.posixArgv.at(idx - 1) == qs("-NoExit") && idx + 1 < plan.posixArgv.size());
            encoded = plan.posixArgv.at(idx + 1);
        }
        QVERIFY(isPureBase64(encoded));
        const QString decoded = decodePsUtf16LeB64(encoded);
        QVERIFY(decoded.contains(qs("HistorySavePath")) && decoded.contains(qs("$function:prompt")) &&
                decoded.contains(qs("PSConsoleHostReadLine")) && decoded.contains(qs("Write-Host -NoNewline")));
    }

    ShellLaunchRequest noHistReq;
    noHistReq.profile = makeProfile(qs("pwsh"), qs("/usr/bin/pwsh"), ShellKind::PowerShell);
    noHistReq.targetOs = TargetOs::Linux;
    const auto noHistPlan = compileLaunchPlan(noHistReq);
    const qsizetype encIdx = noHistPlan.posixArgv.indexOf(qs("-EncodedCommand"));
    QVERIFY(encIdx > 0 && encIdx + 1 < noHistPlan.posixArgv.size());
    const QString oscOnly = decodePsUtf16LeB64(noHistPlan.posixArgv.at(encIdx + 1));
    QVERIFY(!oscOnly.contains(qs("HistorySavePath")) && oscOnly.contains(qs("Import-Module PSReadLine")) &&
            oscOnly.contains(qs("if ($function:PSConsoleHostReadLine)")) && oscOnly.contains(qs("EscapeDataString")));
    QVERIFY(!oscOnly.contains(qs("AddToHistoryHandler")) && !oscOnly.contains(qs("[scriptblock]::Create")) &&
            !oscOnly.contains(qs("GHOSTTY_UNION_PS_INIT")) && !oscOnly.contains(qs("ReadLine()")));

    for (const QStringList &badArgs : {QStringList{qs("-File"), qs("init.ps1")}, QStringList{qs("-Command"), qs("echo hi")}}) {
        ShellLaunchRequest cReq = noHistReq;
        cReq.enablePaneHistory = true; cReq.paneHistoryPath = qs("/tmp/p.history"); cReq.profile.args = badArgs;
        const auto cPlan = compileLaunchPlan(cReq);
        QCOMPARE(cPlan.historyMode, HistoryMode::None);
        QVERIFY(!cPlan.posixArgv.contains(qs("-NoExit")) && !cPlan.posixArgv.contains(qs("-EncodedCommand")) && cPlan.posixArgv.contains(badArgs.first()));
        QVERIFY(cPlan.diagnosticMessage.contains(qs("event_name=shell.history.skipped_unsupported")) &&
                cPlan.diagnosticMessage.contains(qs("event_name=shell.launch.osc133_skipped reason=conflicting_args")));
    }

    ShellLaunchRequest optOutHist = noHistReq;
    optOutHist.enablePaneHistory = true; optOutHist.paneHistoryPath = qs("/tmp/p.history"); optOutHist.disableOsc133Integration = true;
    const auto optOutPlan = compileLaunchPlan(optOutHist);
    QCOMPARE(optOutPlan.historyMode, HistoryMode::PowerShellPsReadLine);
    QVERIFY(optOutPlan.diagnosticMessage.contains(qs("event_name=shell.launch.osc133_skipped reason=opt_out")));

#ifndef Q_OS_WIN
    QTemporaryDir shimDir;
    QVERIFY(shimDir.isValid());
    const QString shimPath = shimDir.filePath(qs("fake-pwsh"));
    QFile shim(shimPath);
    QVERIFY(shim.open(QIODevice::WriteOnly | QIODevice::Truncate));
    shim.write("#!/bin/sh\nexit 0\n"); shim.close();
    QVERIFY(shim.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    ShellProfile psShim = makeProfile(qs("ps-shim"), shimPath, ShellKind::PowerShell);
    psShim.env.insert(qs("GHOSTTY_UNION_NO_OSC133"), qs("1"));
    const QString spawnLog = captureStderr([&]() {
        TerminalWidget term(shimDir.path(), nullptr, /*startShell=*/false, {}, psShim);
        QVERIFY(term.switchShellProfile(psShim));
    });
    QVERIFY(spawnLog.contains(qs("seam_type=BOUNDARY_FAULT")) && spawnLog.contains(qs("event_name=shell.launch.osc133_skipped reason=opt_out")));
    QDirIterator ps1It(m_iso.historyPath(), {qs("*.ps1")}, QDir::Files, QDirIterator::Subdirectories);
    QVERIFY(!ps1It.hasNext());
#endif

    for (const auto kind : {ShellKind::PosixBash, ShellKind::WindowsCmd, ShellKind::WindowsWsl}) {
        ShellLaunchRequest pReq;
        pReq.profile = makeProfile(qs("win-shell"), qs("shell.exe"), kind);
        pReq.targetOs = TargetOs::Windows; pReq.enablePaneHistory = true; pReq.paneHistoryPath = qs("C:/Users/dev/p.history");
        const auto p = compileLaunchPlan(pReq);
        QCOMPARE(p.historyMode, HistoryMode::None);
        QVERIFY(!p.win32CommandLine.contains(qs("--rcfile")) && !p.win32CommandLine.contains(qs("-EncodedCommand")) && !p.win32CommandLine.contains(qs("-Command")));
    }
    QVERIFY(GhosttyUnionHistory::buildWindowsShellCommandLine({}, qs("C:/Windows/System32/WindowsPowerShell/v1.0/powershell.exe"), true)
                .contains(qs("-NoExit -Command")));
}

QTEST_MAIN(TransientPromptTest)
#include "transient_prompt_test.moc"
