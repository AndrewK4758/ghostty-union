#include "CommandTracker.h"
#include "PaneHistory.h"
#include "ShellIntegrationScripts.h"
#include "ShellLauncher.h"
#include "ShellProfile.h"
#include "TerminalWidget.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"

#include <QtCore>
#include <QtTest/QtTest>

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

class ShellIntegrationTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_iso.activate()); }
    void cleanupTestCase() { m_iso.restore(); }
    void testIsolationEnvironmentActive();
    void testLiveZshPromptOneHandoffSecretFilterAndOptOut();
    void testCrossOsGhosttyResourcesAndOsc133OptOutPrecedence();
    void testCrossOsPowerShellEncodedInitGuardsConflictArgsAndPassiveShells();

private:
    GhosttyUnionTest::ShellTestIsolation m_iso;
};

void ShellIntegrationTest::testIsolationEnvironmentActive() {
    QVERIFY(QStandardPaths::isTestModeEnabled());
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").startsWith(m_iso.rootPath()));
    QVERIFY(qEnvironmentVariable("GHOSTTY_UNION_WORKSPACES_PATH").startsWith(m_iso.rootPath()));
    QVERIFY(!qEnvironmentVariableIsSet("GHOSTTY_UNION_NO_OSC133"));
#ifndef Q_OS_WIN
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(m_iso.homePath()));
    QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(m_iso.homePath()));
#endif
}

void ShellIntegrationTest::testLiveZshPromptOneHandoffSecretFilterAndOptOut() {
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

    // Prompt #1 real snapshot loop: _ghostty_union_osc133_precmd runs BEFORE _ghostty_deferred_init once;
    // Command #1 must immediately emit single 133;C;cmdline_url via _ghostty_union_preexec.
    const QByteArray coordOut = runZsh(qs(
        "setopt ksh_arrays; source \"$1\"; "
        "GHOSTTY_SHELL_FEATURES='cursor,title'; _ghostty_state=0; _ghostty_fd=1; "
        "_ghostty_saved_ps1='$ '; _ghostty_saved_ps2='> '; _ghostty_marked_ps1='MARKED'; PS1='MARKED'; "
        "_ghostty_preexec() { print -r -- 'OLD_PREEXEC'; }; "
        "_ghostty_deferred_init() { preexec_functions+=(_ghostty_preexec); precmd_functions=(${precmd_functions:#_ghostty_deferred_init}); builtin unfunction _ghostty_deferred_init; }; "
        "precmd_functions=(_ghostty_union_osc133_precmd _ghostty_deferred_init); "
        "snap=(\"${precmd_functions[@]}\"); for fn in \"${snap[@]}\"; do \"$fn\"; done; "
        "for fn in \"${preexec_functions[@]}\"; do \"$fn\" $'git commit -m \\'a;b=c 100% caf\\xc3\\xa9\\''; done; "
        "print -r -- \"|STATE=$_ghostty_state|PS1=$PS1|HASOLD=${preexec_functions[(Ie)_ghostty_preexec]}|\""
    ));
    QVERIFY(!coordOut.contains("OLD_PREEXEC") && coordOut.count("\x1b]133;C") == 1);
    QVERIFY2(coordOut.contains("\x1b]133;C;cmdline_url=git%20commit%20-m%20%27a%3Bb%3Dc%20100%25%20caf%C3%A9%27\x07"),
             QByteArray("coordOut=" + coordOut + " hex=" + coordOut.toHex()).constData());
    QVERIFY(coordOut.contains("\x1b]2;git commit -m 'a;b=c 100% caf") && coordOut.contains("\x1b[0 q") && coordOut.contains("|STATE=1|PS1=$ |HASOLD=0|"));

    // Standalone Zsh (no Ghostty): PS1 receives leading 133;P;k=i and trailing 133;B, preexec emits cmdline_url.
    const QByteArray standaloneOut = runZsh(qs(
        "source \"$1\"; PS1='$ '; _ghostty_union_osc133_precmd >/dev/null; _ghostty_union_osc133_precmd >/dev/null; "
        "print -rn -- \"PS1=$PS1|\"; _ghostty_union_osc133_preexec 'cargo build --release'"));
    QCOMPARE(standaloneOut.count("\x1b]133;P;k=i\x07"), 1);
    QCOMPARE(standaloneOut.count("\x1b]133;B\x07"), 1);
    QCOMPARE(standaloneOut.count("\x1b]133;C"), 1);
    QVERIFY(standaloneOut.contains("\x1b]133;C;cmdline_url=cargo%20build%20--release\x07"));

    // Live fallback Zsh & Bash wrapped-prompt redraw (Ctrl+L) must preserve row-1 anchoring with zero reanchor_applied.
    const QByteArray zshScript = GhosttyUnionHistory::zshEnvWrapperScript();
    const QByteArray bashScript = GhosttyUnionHistory::bashRcWrapperScript();
    QVERIFY(zshScript.contains("133;P;k=i") && bashScript.contains("133;P;k=i") && !bashScript.contains("133;P;k=s"));

    const QByteArray zshWrapPs1 = runZsh(qs(
        "source \"$1\"; PS1=\"user@host:/$(printf 'p%.0s' {1..78})\\$ \"; "
        "_ghostty_union_osc133_precmd >/dev/null; print -rn -- \"${(%)PS1}\""));
    QVERIFY(zshWrapPs1.contains("\x1b]133;P;k=i\x07") && zshWrapPs1.contains("\x1b]133;B\x07"));
    TerminalWidget term(dir.path(), nullptr, /*startShell=*/false);
    const int cw = std::max(1, term.cellSize().width());
    term.resize(term.activeViewportOffset().x() + term.activeRightPad() + 71 * cw, 360);
    QCoreApplication::processEvents();
    const QString zshRedrawLog = captureStderr([&]() {
        term.feedVtBytes("\x1b]133;A\007" + zshWrapPs1 + "x" "\x1b[2J\x1b[H" + zshWrapPs1 +
                         "git status\r\n\x1b]133;C;cmdline_url=git%20status\007ok\r\n\x1b]133;D;0\007");
    });
    QCOMPARE(term.commandTracker()->trackedRowCount(), 1);
    QVERIFY(term.commandTracker()->trackedCommandAtViewportRow(1).has_value());
    QVERIFY(!zshRedrawLog.contains(qs("workspace.capture.reanchor_applied")));

    if (const QString bashExe = QStandardPaths::findExecutable(qs("bash")); !bashExe.isEmpty()) {
        const QString bashRcPath = dir.filePath(qs("check.bashrc"));
        QFile bf(bashRcPath);
        QVERIFY(bf.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(bf.write(bashScript), bashScript.size());
        bf.close();
        QProcess bproc;
        QProcessEnvironment benv = QProcessEnvironment::systemEnvironment();
        benv.insert(qs("HOME"), dir.path());
        benv.insert(qs("GHOSTTY_RESOURCES_DIR"), dir.filePath(qs("no-ghostty")));
        benv.remove(qs("GHOSTTY_UNION_NO_OSC133")); benv.remove(qs("BASH_ENV"));
        bproc.setProcessEnvironment(benv);
        bproc.start(bashExe, {qs("--norc"), qs("--noprofile"), qs("-c"),
                              qs("unset _ghostty_executing; source \"$1\"; "
                                 "if (( BASH_VERSINFO[0] < 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] < 4) )); then printf SKIP; exit 0; fi; "
                                 "PS1=\"user@host:/$(printf 'p%.0s' {1..78})\\$ \"; "
                                 "_ghostty_union_bash_osc133_prompt >/dev/null; _ghostty_union_bash_osc133_prompt >/dev/null; "
                                 "p=\"${PS1@P}\"; printf '%s' \"${p//[$'\\001\\002']/}\""),
                              qs("--"), bashRcPath});
        QVERIFY(bproc.waitForFinished(5000));
        QVERIFY2(bproc.exitStatus() == QProcess::NormalExit && bproc.exitCode() == 0,
                 bproc.readAllStandardError().constData());
        const QByteArray bashWrapPs1 = bproc.readAllStandardOutput();
        if (bashWrapPs1.trimmed() != "SKIP") {
            QCOMPARE(bashWrapPs1.count("\x1b]133;P;k=i\x07"), 1);
            QCOMPARE(bashWrapPs1.count("\x1b]133;B\x07"), 1);
            term.commandTracker()->resetSessionTracking();
            term.feedVtBytes("\x1b[2J\x1b[H");
            const QString bashRedrawLog = captureStderr([&]() {
                term.feedVtBytes("\x1b]133;A\007" + bashWrapPs1 + "x" "\x1b[2J\x1b[H" + bashWrapPs1 +
                                 "git status\r\n\x1b]133;C\007ok\r\n\x1b]133;D;0\007");
            });
            QCOMPARE(term.commandTracker()->trackedRowCount(), 1);
            QVERIFY(term.commandTracker()->trackedCommandAtViewportRow(1).has_value());
            QCOMPARE(term.commandTracker()->trackedCommandAtViewportRow(1)->normalizedCommand, qs("git status"));
            QVERIFY(!bashRedrawLog.contains(qs("workspace.capture.reanchor_applied")));
        }
    }

    // Fail-closed emitter guards: emit explicit %20 sentinel with zero user bytes on the wire.
    const QByteArray guardOut = runZsh(qs(
        "source \"$1\"; "
        "_ghostty_union_emit_133c ' private-cmd'; "
        "_ghostty_union_emit_133c $'line1\\nline2'; "
        "_ghostty_union_emit_133c $'esc\\e[31m'; "
        "long=$(printf 'a%.0s' {1..4100}); _ghostty_union_emit_133c \"$long\"; "
        "_ghostty_union_emit_133c 'export API_KEY=supersecret123'; "
        "_ghostty_union_emit_133c 'curl -u user:pass https://x'; "
        "_ghostty_union_emit_133c 'gh auth login ghp_1234567890abcdef'; "
        "_ghostty_union_emit_133c 'sudo -S id'"));
    QCOMPARE(guardOut.count("\x1b]133;C;cmdline_url=%20\x07"), 8);
    for (const char *leaked : {"private-cmd", "line1", "supersecret", "user:pass", "ghp_"}) {
        QVERIFY(!guardOut.contains(leaked));
    }

    // Benign commands with lowercase 'basic' or substring 'sk-' MUST emit cmdline_url.
    const QByteArray benignOut = runZsh(qs(
        "source \"$1\"; "
        "_ghostty_union_emit_133c 'echo basic test'; "
        "_ghostty_union_emit_133c 'kubectl get task-controller'; "
        "_ghostty_union_emit_133c 'df -h disk-usage-check'"));
    QCOMPARE(benignOut.count("\x1b]133;C;cmdline_url="), 3);
    QVERIFY(benignOut.contains("echo%20basic%20test") && benignOut.contains("kubectl%20get%20task-controller"));

    // Opt-out via GHOSTTY_UNION_NO_OSC133=1 registers zero hooks and restores ZDOTDIR.
    const QString origZdot = dir.filePath(qs("orig-zdot"));
    QVERIFY(QDir().mkpath(origZdot));
    const QByteArray optOut = runZsh(
        qs("source \"$1\"; print -r -- \"Z=$ZDOTDIR|PC=${#precmd_functions}|PE=${#preexec_functions}\""),
        {{qs("GHOSTTY_UNION_NO_OSC133"), qs("1")}, {qs("GHOSTTY_UNION_ORIG_ZDOTDIR"), origZdot}});
    QVERIFY(optOut.contains(("Z=" + origZdot + "|PC=0|PE=0").toUtf8()));
#endif
}

void ShellIntegrationTest::testCrossOsGhosttyResourcesAndOsc133OptOutPrecedence() {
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

void ShellIntegrationTest::testCrossOsPowerShellEncodedInitGuardsConflictArgsAndPassiveShells() {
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

    // PowerShell script StrictMode, ConstrainedLanguage latch, $? preservation, -cnotmatch & secret parity.
    ShellLaunchRequest noHistReq;
    noHistReq.profile = makeProfile(qs("pwsh"), qs("/usr/bin/pwsh"), ShellKind::PowerShell);
    noHistReq.targetOs = TargetOs::Linux;
    const auto noHistPlan = compileLaunchPlan(noHistReq);
    const qsizetype encIdx = noHistPlan.posixArgv.indexOf(qs("-EncodedCommand"));
    QVERIFY(encIdx > 0 && encIdx + 1 < noHistPlan.posixArgv.size());
    const QString oscOnly = decodePsUtf16LeB64(noHistPlan.posixArgv.at(encIdx + 1));
    QVERIFY(!oscOnly.contains(qs("HistorySavePath")) && oscOnly.contains(qs("Import-Module PSReadLine")));
    QVERIFY(oscOnly.contains(qs("if ($function:PSConsoleHostReadLine)")) && oscOnly.contains(qs("EscapeDataString")));
    QVERIFY(oscOnly.contains(qs("Test-Path Variable:global:LASTEXITCODE")) && oscOnly.contains(qs("$(Get-Location)")));
    QVERIFY(!oscOnly.contains(qs("$executionContext.SessionState.Path.CurrentLocation")));
    QVERIFY(oscOnly.contains(qs("Write-Error '' -ErrorAction Ignore")) && oscOnly.contains(qs("$global:__gu_osc133_clm")));
    QVERIFY(oscOnly.contains(qs("]133;C;cmdline_url=%20$__gu_b")) && oscOnly.contains(qs("Write-Host -NoNewline (\"$__gu_e]133;C$__gu_b\")")));
    QVERIFY(oscOnly.contains(qs("-cnotmatch")) && oscOnly.contains(qs("sudo\\b")) && oscOnly.contains(qs("global|script|local|private")));
    QVERIFY(!oscOnly.contains(qs("AddToHistoryHandler")) && !oscOnly.contains(qs("[scriptblock]::Create")) &&
            !oscOnly.contains(qs("GHOSTTY_UNION_PS_INIT")) && !oscOnly.contains(qs("ReadLine()")));

    // Parameterized PowerShell conflicting CLI args (including -, /, colon-joined, and prefixes).
    const QList<QStringList> conflictCases = {
        {qs("-File"), qs("init.ps1")},     {qs("-Command"), qs("echo hi")},
        {qs("-enc"), qs("ZQBjAGgAbwA=")},  {qs("-fi"), qs("run.ps1")},
        {qs("/Command"), qs("echo hi")},   {qs("-CommandWithArgs"), qs("echo")},
        {qs("-NonInteractive")},           {qs("-File:foo.ps1")},
    };
    for (const QStringList &badArgs : conflictCases) {
        ShellLaunchRequest cReq = noHistReq;
        cReq.enablePaneHistory = true; cReq.paneHistoryPath = qs("/tmp/p.history"); cReq.profile.args = badArgs;
        const auto cPlan = compileLaunchPlan(cReq);
        QCOMPARE(cPlan.historyMode, HistoryMode::None);
        QVERIFY2(!cPlan.posixArgv.contains(qs("-NoExit")) && !cPlan.posixArgv.contains(qs("-EncodedCommand")),
                 qPrintable(badArgs.join(QLatin1Char(' '))));
        QVERIFY(cPlan.diagnosticMessage.contains(qs("event_name=shell.history.skipped_unsupported")) &&
                cPlan.diagnosticMessage.contains(qs("event_name=shell.launch.osc133_skipped reason=conflicting_args")));
    }

    // Benign switches (-NoProfile, -NoLogo) must NOT conflict.
    ShellLaunchRequest benignPs = noHistReq;
    benignPs.profile.args = {qs("-NoProfile"), qs("-NoLogo")};
    QVERIFY(compileLaunchPlan(benignPs).posixArgv.contains(qs("-EncodedCommand")));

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

QTEST_MAIN(ShellIntegrationTest)
#include "shell_integration_test.moc"
