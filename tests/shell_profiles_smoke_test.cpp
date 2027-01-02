#include "MainWindow.h"
#include "PaneHistory.h"
#include "SessionState.h"
#include "ShellLauncher.h"
#include "ShellProfile.h"
#include "SmokeTestCommon.h"
#include "TerminalTabPane.h"
#include "TerminalWidget.h"

#include <QAbstractButton>
#include <QApplication> // IWYU pragma: keep
#include <QCoreApplication>
#include <QDir> // IWYU pragma: keep
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTabBar>
#include <QTemporaryDir> // IWYU pragma: keep
#include <QTest>
#include <QToolButton>
#include <algorithm>
#include <memory>

namespace {

using GhosttyUnionTest::kLiveShellTimeoutMs;
using GhosttyUnionTest::kPhysicalCtrlMod;
using GhosttyUnionTest::kNewTabShortcutMods;
using GhosttyUnionTest::kCloseTabShortcutMods;

std::unique_ptr<GhosttyUnionTest::ShellTestIsolation> g_shellIsolation;

class ShellProfilesSmokeTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    [[maybe_unused]] static void initTestCase() {
        QVERIFY(GhosttyUnionTest::initSmokeTestIsolation(g_shellIsolation));
    }

    [[maybe_unused]] static void cleanupTestCase() {
        GhosttyUnionTest::cleanupSmokeTestIsolation(g_shellIsolation);
    }

    [[maybe_unused]] static void testShellProfileDiscoveryAndConfig() {
        using namespace GhosttyUnionShell;

        // Windows Lxss record filtering: state==1 kept, default first, transitional state==3 & docker-desktop* excluded
        const QList<LxssDistroRecord> lxss{
            {QStringLiteral("Ubuntu"), false, 1},
            {QStringLiteral("Debian"), true, 1},
            {QStringLiteral("ArchOld"), false, 3},
            {QStringLiteral("docker-desktop"), false, 1},
            {QStringLiteral("docker-desktop-data"), false, 1},
            {QStringLiteral("-invalid"), false, 1},
        };
        const QList<ShellProfile> wslProfiles = parseLxssDistros(lxss);
        QCOMPARE(wslProfiles.size(), 2);
        QCOMPARE(wslProfiles[0].id, QStringLiteral("wsl:Debian"));
        QCOMPARE(wslProfiles[0].displayName, QStringLiteral("Debian (WSL)"));
        QCOMPARE(wslProfiles[0].kind, ShellKind::WindowsWsl);
        QCOMPARE(wslProfiles[1].id, QStringLiteral("wsl:Ubuntu"));

        // UTF-16LE (BOM and BOM-less) and UTF-8 wsl.exe --list --quiet decoding
        auto makeUtf16Le = [](const QString &text, bool withBom) {
            QByteArray out;
            if (withBom) {
                out.append('\xFF');
                out.append('\xFE');
            }
            for (const QChar ch : text) {
                const ushort u = ch.unicode();
                out.append(static_cast<char>(u & 0xFF));
                out.append(static_cast<char>((u >> 8) & 0xFF));
            }
            return out;
        };
        const QString wslListText = QStringLiteral("Ubuntu\r\nDebian\r\ndocker-desktop\r\n\r\n");
        const auto parsedBom = parseWslListQuietOutput(makeUtf16Le(wslListText, true));
        const auto parsedNoBom = parseWslListQuietOutput(makeUtf16Le(wslListText, false));
        const auto parsedUtf8 = parseWslListQuietOutput(wslListText.toUtf8());
        QCOMPARE(parsedBom.size(), 2);
        QCOMPARE(parsedNoBom.size(), 2);
        QCOMPARE(parsedUtf8.size(), 2);
        QCOMPARE(parsedNoBom[0].wslDistro, QStringLiteral("Debian"));
        QCOMPARE(parsedNoBom[1].wslDistro, QStringLiteral("Ubuntu"));

        // Localized error text from uninitialized WSL must not become a distro entry
        const auto parsedErr = parseWslListQuietOutput(
            makeUtf16Le(QStringLiteral("Windows Subsystem for Linux has no installed distributions.\r\n"), false));
        QVERIFY(parsedErr.isEmpty());

        // POSIX discovery deduplicates canonical/symlinked shell paths and always returns >=1 profile
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        ShellDiscoveryContext posixCtx;
        posixCtx.targetOs = TargetOs::Linux;
        posixCtx.profilesConfigPath = QDir(tmpDir.path()).filePath(QStringLiteral("absent.json"));
        posixCtx.skipSettingsRead = true;
        posixCtx.posixEnvShellOverride = QStringLiteral("/usr/bin/zsh");
        posixCtx.posixShellCandidatesOverride = QStringList{
            QStringLiteral("/bin/zsh"),
            QStringLiteral("/usr/bin/zsh"),
            QStringLiteral("/usr/bin/bash"),
            QStringLiteral("/usr/bin/pwsh"),
        };
        const ShellCatalog posixCat = discoverProfiles(posixCtx);
        QVERIFY(posixCat.visibleProfiles.size() >= 3);
        int zshCount = 0;
        for (const ShellProfile &p : posixCat.allProfiles) {
            if (p.id == QLatin1String("zsh")) ++zshCount;
        }
        QCOMPARE(zshCount, 1);

        // Unquoted existing path with spaces (e.g. "Program Files" style) is kept intact as program
        const QString spacedDir = QDir(tmpDir.path()).filePath(QStringLiteral("Program Files"));
        QVERIFY(QDir().mkpath(spacedDir));
        const QString spacedBin = QDir(spacedDir).filePath(QStringLiteral("pwsh.exe"));
        {
            QFile f(spacedBin);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("stub");
        }
        const ShellProfile spacedProf = profileFromCommandOverride(spacedBin, TargetOs::Windows);
        QCOMPARE(spacedProf.program, spacedBin);
        QVERIFY(spacedProf.args.isEmpty());
        QCOMPARE(spacedProf.kind, ShellKind::PowerShell);

        // profiles.json merge: custom profile + partial built-in override (hidden=true omitting program) + defaultProfile
        const QString validCfgPath = QDir(tmpDir.path()).filePath(QStringLiteral("profiles.json"));
        {
            QFile f(validCfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({
                "version": 1,
                "defaultProfile": "custom-pwsh",
                "profiles": [
                    { "id": "bash", "hidden": true },
                    {
                        "id": "custom-pwsh",
                        "name": "PowerShell Custom",
                        "program": "/usr/local/bin/pwsh",
                        "args": ["-NoLogo"],
                        "env": { "MY_CUSTOM_VAR": "1" },
                        "startingDirectory": "/tmp"
                    }
                ]
            })");
        }
        posixCtx.profilesConfigPath = validCfgPath;
        const ShellCatalog mergedCat = discoverProfiles(posixCtx);
        QVERIFY(mergedCat.diagnostics.isEmpty());
        QCOMPARE(mergedCat.defaultProfileId, QStringLiteral("custom-pwsh"));
        const auto customProf = findProfileByIdOrName(mergedCat.allProfiles, QStringLiteral("custom-pwsh"));
        QVERIFY(customProf.has_value());
        QCOMPARE(customProf->args, QStringList{QStringLiteral("-NoLogo")});
        QCOMPARE(customProf->env.value(QStringLiteral("MY_CUSTOM_VAR")), QStringLiteral("1"));
        QCOMPARE(customProf->startingDirectory, QStringLiteral("/tmp"));
        bool bashVisible = false;
        for (const ShellProfile &p : mergedCat.visibleProfiles) {
            if (p.id == QLatin1String("bash")) bashVisible = true;
        }
        QVERIFY(!bashVisible);
        const ShellProfile resolvedDef = resolveDefaultProfile(mergedCat, std::optional<QString>(QString()), TargetOs::Linux);
        QCOMPARE(resolvedDef.id, QStringLiteral("custom-pwsh"));

        // Corrupt JSON & invalid entry degrade safely with boundary diagnostic
        const QString badCfgPath = QDir(tmpDir.path()).filePath(QStringLiteral("bad-profiles.json"));
        {
            QFile f(badCfgPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("{ broken json");
        }
        posixCtx.profilesConfigPath = badCfgPath;
        const ShellCatalog badCat = discoverProfiles(posixCtx);
        QVERIFY(!badCat.visibleProfiles.isEmpty());
        QVERIFY(!badCat.diagnostics.isEmpty());
        QVERIFY(badCat.diagnostics.first().contains(QLatin1String("shell.profiles.config_invalid")));

        // Partial invalid entry skipped while valid custom entry kept
        const QString partialBadPath = QDir(tmpDir.path()).filePath(QStringLiteral("partial-bad.json"));
        {
            QFile f(partialBadPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({
                "version": 1,
                "profiles": [
                    { "id": "bad-entry", "program": "" },
                    { "id": "good-entry", "name": "Good", "program": "/bin/sh" }
                ]
            })");
        }
        posixCtx.profilesConfigPath = partialBadPath;
        const ShellCatalog partialCat = discoverProfiles(posixCtx);
        QVERIFY(findProfileByIdOrName(partialCat.allProfiles, QStringLiteral("good-entry")).has_value());
        QVERIFY(!findProfileByIdOrName(partialCat.allProfiles, QStringLiteral("bad-entry")).has_value());
        QVERIFY(!partialCat.diagnostics.isEmpty());
    }

    [[maybe_unused]] static void testShellLauncherQuotingHistoryAndCwd() {
        using namespace GhosttyUnionShell;

        // Win32 CommandLineToArgvW quoting edge cases
        QCOMPARE(quoteWin32Arg(QString()), QStringLiteral("\"\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("plain")), QStringLiteral("plain"));
        QCOMPARE(quoteWin32Arg(QStringLiteral("C:\\Program Files\\PowerShell\\7\\pwsh.exe")),
                 QStringLiteral("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("C:\\My Dir\\")),
                 QStringLiteral("\"C:\\My Dir\\\\\""));
        QCOMPARE(quoteWin32Arg(QStringLiteral("say \"hi\"")),
                 QStringLiteral("\"say \\\"hi\\\"\""));

        // Windows PowerShell 7 with spaces + pane history vs conflicting user -Command/-File args
        ShellProfile winPwsh;
        winPwsh.id = QStringLiteral("pwsh");
        winPwsh.displayName = QStringLiteral("PowerShell 7");
        winPwsh.program = QStringLiteral("C:/Program Files/PowerShell/7/pwsh.exe");
        winPwsh.kind = ShellKind::PowerShell;
        winPwsh.env.insert(QStringLiteral("USER_VAR"), QStringLiteral("keep"));
        winPwsh.env.insert(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE"), QStringLiteral("spoofed"));
        winPwsh.env.insert(QStringLiteral("ghostty_union_pane_histfile"), QStringLiteral("lowercase_spoofed"));

        ShellLaunchRequest winPsReq;
        winPsReq.profile = winPwsh;
        winPsReq.workingDirectory = QStringLiteral("C:\\Users\\dev");
        winPsReq.targetOs = TargetOs::Windows;
        winPsReq.enablePaneHistory = true;
        winPsReq.paneHistoryPath = QStringLiteral("C:/Users/dev/pane.history");
        const ShellLaunchPlan winPsPlan = compileLaunchPlan(winPsReq);
        QVERIFY(winPsPlan.valid);
        QCOMPARE(winPsPlan.historyMode, HistoryMode::PowerShellPsReadLine);
        const QString winPsPrefix = QStringLiteral("\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\" -NoExit -EncodedCommand ");
        QVERIFY(winPsPlan.win32CommandLine.startsWith(winPsPrefix));
        const QByteArray psRaw = QByteArray::fromBase64(winPsPlan.win32CommandLine.mid(winPsPrefix.size()).toLatin1());
        QVERIFY(!psRaw.isEmpty() && (psRaw.size() % 2 == 0));
        QString psDecoded;
        for (qsizetype i = 0; i < psRaw.size(); i += 2) {
            psDecoded.append(QChar(static_cast<char16_t>(static_cast<unsigned char>(psRaw[i]) |
                                                         (static_cast<unsigned char>(psRaw[i + 1]) << 8))));
        }
        QVERIFY(psDecoded.contains(QLatin1String("HistorySavePath")) && psDecoded.contains(QLatin1String("PSConsoleHostReadLine")));
        QCOMPARE(winPsPlan.envSet.value(QStringLiteral("USER_VAR")), QStringLiteral("keep"));
        QCOMPARE(winPsPlan.envSet.value(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")),
                 QStringLiteral("C:\\Users\\dev\\pane.history"));
        QVERIFY(!winPsPlan.envSet.contains(QStringLiteral("ghostty_union_pane_histfile")));

        // Conflicting PowerShell -File suppresses -Command history injection and strips spoofed histfile from envSet
        winPsReq.profile.args = QStringList{QStringLiteral("-File"), QStringLiteral("init.ps1")};
        const ShellLaunchPlan winPsFilePlan = compileLaunchPlan(winPsReq);
        QCOMPARE(winPsFilePlan.historyMode, HistoryMode::None);
        QVERIFY(!winPsFilePlan.win32CommandLine.contains(QLatin1String("-NoExit")));
        QVERIFY(!winPsFilePlan.envSet.contains(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")));
        QVERIFY(!winPsFilePlan.envSet.contains(QStringLiteral("ghostty_union_pane_histfile")));
        QVERIFY(winPsFilePlan.envUnset.contains(QStringLiteral("GHOSTTY_UNION_PANE_HISTFILE")));

        // POSIX Zsh unset keys (GHOSTTY_UNION_GHOSTTY_ZSHENV, LINES, COLUMNS) are stripped from envSet
        ShellProfile zshEnvProf;
        zshEnvProf.id = QStringLiteral("zsh");
        zshEnvProf.program = QStringLiteral("/usr/bin/zsh");
        zshEnvProf.kind = ShellKind::PosixZsh;
        zshEnvProf.env.insert(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV"), QStringLiteral("/tmp/evil.zsh"));
        zshEnvProf.env.insert(QStringLiteral("LINES"), QStringLiteral("9"));
        zshEnvProf.env.insert(QStringLiteral("COLUMNS"), QStringLiteral("42"));
        ShellLaunchRequest zshEnvReq;
        zshEnvReq.profile = zshEnvProf;
        zshEnvReq.targetOs = TargetOs::Linux;
        zshEnvReq.enablePaneHistory = true;
        zshEnvReq.paneHistoryPath = QStringLiteral("/tmp/z.history");
        zshEnvReq.zshWrapperDir = QStringLiteral("/tmp/zwrap");
        const ShellLaunchPlan zshEnvPlan = compileLaunchPlan(zshEnvReq);
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("GHOSTTY_UNION_GHOSTTY_ZSHENV")));
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("LINES")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("LINES")));
        QVERIFY(!zshEnvPlan.envSet.contains(QStringLiteral("COLUMNS")));
        QVERIFY(zshEnvPlan.envUnset.contains(QStringLiteral("COLUMNS")));

        // Windows WSL launch: guest Linux path + empty CWD -> explicit --cd ~ and zero history
        ShellProfile wslProf;
        wslProf.id = QStringLiteral("wsl:Ubuntu-24.04");
        wslProf.displayName = QStringLiteral("Ubuntu-24.04 (WSL)");
        wslProf.program = QStringLiteral("wsl.exe");
        wslProf.wslDistro = QStringLiteral("Ubuntu-24.04");
        wslProf.kind = ShellKind::WindowsWsl;

        ShellLaunchRequest wslReq;
        wslReq.profile = wslProf;
        wslReq.workingDirectory = QStringLiteral("/home/dev/my project");
        wslReq.targetOs = TargetOs::Windows;
        wslReq.enablePaneHistory = true;
        wslReq.paneHistoryPath = QStringLiteral("C:/Users/dev/pane.history");
        const ShellLaunchPlan wslPlan = compileLaunchPlan(wslReq);
        QVERIFY(wslPlan.valid);
        QCOMPARE(wslPlan.historyMode, HistoryMode::None);
        QVERIFY(wslPlan.diagnosticMessage.contains(QLatin1String("shell.history.skipped_unsupported")));
        QCOMPARE(wslPlan.win32CommandLine,
                 QStringLiteral("wsl.exe -d Ubuntu-24.04 --cd \"/home/dev/my project\""));
        QVERIFY(wslPlan.win32CurrentDirectory.isEmpty());

        wslReq.workingDirectory.clear();
        const ShellLaunchPlan wslHomePlan = compileLaunchPlan(wslReq);
        QCOMPARE(wslHomePlan.win32CommandLine, QStringLiteral("wsl.exe -d Ubuntu-24.04 --cd ~"));
        QVERIFY(wslHomePlan.win32CurrentDirectory.isEmpty());

        // Default-distro wsl.exe (empty wslDistro) is valid, emits wsl.exe --cd ~, and is not hijacked by built-in distros
        const ShellProfile defaultWsl = profileFromCommandOverride(QStringLiteral("wsl.exe"), TargetOs::Windows);
        QVERIFY(defaultWsl.isValid());
        QVERIFY(defaultWsl.wslDistro.isEmpty());
        ShellLaunchRequest defWslReq;
        defWslReq.profile = defaultWsl;
        defWslReq.targetOs = TargetOs::Windows;
        defWslReq.enablePaneHistory = true;
        const ShellLaunchPlan defWslPlan = compileLaunchPlan(defWslReq);
        QVERIFY(defWslPlan.valid);
        QCOMPARE(defWslPlan.win32CommandLine, QStringLiteral("wsl.exe --cd ~"));

        ShellCatalog wslEnvCat;
        wslEnvCat.allProfiles = {wslProf};
        wslEnvCat.visibleProfiles = {wslProf};
        const ShellProfile envDefaultWsl = resolveDefaultProfile(
            wslEnvCat, QStringLiteral("wsl.exe"), TargetOs::Windows);
        QCOMPARE(envDefaultWsl.id, QStringLiteral("adhoc:wsl"));
        QVERIFY(envDefaultWsl.wslDistro.isEmpty());

        // WSL -d extraction stops at -- / -e / --exec so guest command flags are preserved
        const ShellProfile wslTmux = profileFromCommandOverride(
            QStringLiteral("wsl.exe -- tmux new-session -d work"), TargetOs::Windows);
        QVERIFY(wslTmux.isValid());
        QVERIFY(wslTmux.wslDistro.isEmpty());
        QCOMPARE(wslTmux.args, QStringList({QStringLiteral("--"), QStringLiteral("tmux"),
                                            QStringLiteral("new-session"), QStringLiteral("-d"), QStringLiteral("work")}));
        const ShellProfile wslLs = profileFromCommandOverride(
            QStringLiteral("wsl.exe -- ls -d /tmp"), TargetOs::Windows);
        QVERIFY(wslLs.isValid());
        QVERIFY(wslLs.wslDistro.isEmpty());

        // Ad-hoc wsl.exe with extra args uses adhoc:wsl:<distro> and round-trips through restore
        const ShellProfile adhocWsl = profileFromCommandOverride(
            QStringLiteral("wsl.exe -d Ubuntu -u root"), TargetOs::Windows);
        QVERIFY(adhocWsl.isValid());
        QCOMPARE(adhocWsl.id, QStringLiteral("adhoc:wsl:Ubuntu"));
        QCOMPARE(adhocWsl.wslDistro, QStringLiteral("Ubuntu"));
        QCOMPARE(adhocWsl.args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));
        ShellCatalog emptyWinCat;
        const RestoreProfileResult adhocWslRestored = resolveProfileForRestore(
            adhocWsl.id, adhocWsl.program,
            QStringList{QStringLiteral("-d"), QStringLiteral("Ubuntu"), QStringLiteral("-u"), QStringLiteral("root")},
            emptyWinCat, std::nullopt, TargetOs::Windows);
        QVERIFY(!adhocWslRestored.usedFallback);
        QCOMPARE(adhocWslRestored.profile.wslDistro, QStringLiteral("Ubuntu"));
        QCOMPARE(adhocWslRestored.profile.args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));

        // Invalid or dangling WSL -d args in ad-hoc restore fail closed to fallback
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d"), QStringLiteral("docker-desktop")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d"), QStringLiteral("-evil")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);
        QVERIFY(resolveProfileForRestore(QStringLiteral("adhoc:wsl"), QStringLiteral("wsl.exe"),
                                         QStringList{QStringLiteral("-d")},
                                         emptyWinCat, std::nullopt, TargetOs::Windows)
                    .usedFallback);

        // profiles.json WSL entries using args: ["-d", "Ubuntu", "-u", "root"] and default wsl.exe are accepted
        {
            QTemporaryDir wslCfgTmp;
            QVERIFY(wslCfgTmp.isValid());
            const QString wslCfgPath = QDir(wslCfgTmp.path()).filePath(QStringLiteral("profiles.json"));
            QFile wf(wslCfgPath);
            QVERIFY(wf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            wf.write(R"({"version":1,"profiles":[
                {"id":"ubuntu-root","name":"Ubuntu Root","program":"wsl.exe","args":["-d","Ubuntu","-u","root"]},
                {"id":"wsl-default","name":"Default WSL","program":"wsl.exe"}
            ]})");
            wf.close();
            const ProfilesMergeResult wslCfgRes = mergeUserProfilesFile({}, wslCfgPath);
            QVERIFY(wslCfgRes.diagnostics.isEmpty());
            const auto uRoot = findProfileByIdOrName(wslCfgRes.mergedProfiles, QStringLiteral("ubuntu-root"));
            const auto wDef = findProfileByIdOrName(wslCfgRes.mergedProfiles, QStringLiteral("wsl-default"));
            QVERIFY(uRoot.has_value() && wDef.has_value());
            QCOMPARE(uRoot->wslDistro, QStringLiteral("Ubuntu"));
            QCOMPARE(uRoot->args, QStringList({QStringLiteral("-u"), QStringLiteral("root")}));
            QVERIFY(wDef->wslDistro.isEmpty());
        }

        // Invalid flag-like WSL distro rejected fail-closed
        ShellProfile badWsl = wslProf;
        badWsl.wslDistro = QStringLiteral("-evil");
        wslReq.profile = badWsl;
        QVERIFY(!compileLaunchPlan(wslReq).valid);

        // WindowsCmd and POSIX /bin/sh suppress history
        ShellProfile cmdProf;
        cmdProf.id = QStringLiteral("cmd");
        cmdProf.program = QStringLiteral("cmd.exe");
        cmdProf.kind = ShellKind::WindowsCmd;
        ShellLaunchRequest cmdReq;
        cmdReq.profile = cmdProf;
        cmdReq.targetOs = TargetOs::Windows;
        cmdReq.enablePaneHistory = true;
        cmdReq.paneHistoryPath = QStringLiteral("C:/pane.history");
        const ShellLaunchPlan cmdPlan = compileLaunchPlan(cmdReq);
        QCOMPARE(cmdPlan.historyMode, HistoryMode::None);
        QVERIFY(cmdPlan.diagnosticMessage.contains(QLatin1String("shell.history.skipped_unsupported")));

        // Conflicting Bash --norc / -c and POSIX pwsh -EncodedCommand suppress history injection
        ShellProfile bashProf;
        bashProf.id = QStringLiteral("bash");
        bashProf.program = QStringLiteral("/bin/bash");
        bashProf.args = QStringList{QStringLiteral("--norc")};
        bashProf.kind = ShellKind::PosixBash;
        ShellLaunchRequest bashReq;
        bashReq.profile = bashProf;
        bashReq.targetOs = TargetOs::Linux;
        bashReq.enablePaneHistory = true;
        bashReq.paneHistoryPath = QStringLiteral("/tmp/p.history");
        bashReq.bashRcPath = QStringLiteral("/tmp/bashrc");
        const ShellLaunchPlan bashPlan = compileLaunchPlan(bashReq);
        QCOMPARE(bashPlan.historyMode, HistoryMode::None);
        QVERIFY(!bashPlan.posixArgv.contains(QStringLiteral("--rcfile")));

        ShellProfile linuxPwsh;
        linuxPwsh.id = QStringLiteral("pwsh");
        linuxPwsh.program = QStringLiteral("/usr/bin/pwsh");
        linuxPwsh.args = QStringList{QStringLiteral("-EncodedCommand"), QStringLiteral("QQ==")};
        linuxPwsh.kind = ShellKind::PowerShell;
        ShellLaunchRequest linuxPwshReq;
        linuxPwshReq.profile = linuxPwsh;
        linuxPwshReq.targetOs = TargetOs::Linux;
        linuxPwshReq.enablePaneHistory = true;
        linuxPwshReq.paneHistoryPath = QStringLiteral("/tmp/p.history");
        const ShellLaunchPlan linuxPwshPlan = compileLaunchPlan(linuxPwshReq);
        QCOMPARE(linuxPwshPlan.historyMode, HistoryMode::None);
        QCOMPARE(linuxPwshPlan.cwdPolicy, CwdPolicy::Osc7Preferred);

        // POSIX PowerShell CwdPolicy::Osc7Preferred preserves OSC 7 over stale /proc CWD
        QCOMPARE(resolveLiveCwd(CwdPolicy::Osc7Preferred, QStringLiteral("/tmp/target"), true, QStringLiteral("/tmp/start")),
                 QStringLiteral("/tmp/target"));
        QCOMPARE(resolveLiveCwd(CwdPolicy::Osc7Preferred, QStringLiteral("/tmp/start"), false, QStringLiteral("/tmp/proc")),
                 QStringLiteral("/tmp/proc"));

        // Windows WSL OSC 7 custom hostname accepted; post-decode control chars and UNC shares rejected
        QCOMPARE(GhosttyUnionLink::parseOsc7Pwd(
                     QStringLiteral("file://custom-wsl-host/home/dev/repo"),
                     QStringLiteral("WIN-PC"),
                     /*allowAnyHost=*/true),
                 QStringLiteral("/home/dev/repo"));
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://custom-wsl-host/home/dev%0Aevil"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://anyhost/%2f%2fattacker.com%2fshare"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("file://anyhost/%5cattacker.com%5cshare"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("kitty-shell-cwd://anyhost//attacker.com/share"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/true)
                    .isEmpty());
        QVERIFY(GhosttyUnionLink::parseOsc7Pwd(
                    QStringLiteral("//attacker.com/share"),
                    QStringLiteral("WIN-PC"),
                    /*allowAnyHost=*/false)
                    .isEmpty());
        QVERIFY(!isValidWslGuestPath(QStringLiteral("//attacker.com/share")));
        QCOMPARE(resolveRestoredCwd(winPwsh, QStringLiteral("//attacker.com/share"),
                                    TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("C:\\Users\\ak"));

        // WSL restore & cross-namespace resolveInitialCwd sanitization + startingDirectory precedence
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("/home/dev/repo"), TargetOs::Windows),
                 QStringLiteral("/home/dev/repo"));
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("~"), TargetOs::Windows),
                 QStringLiteral("~"));
        QCOMPARE(resolveRestoredCwd(wslProf, QStringLiteral("~foo"), TargetOs::Windows),
                 QStringLiteral("~"));
        QCOMPARE(resolveRestoredCwd(wslProf, QString(), TargetOs::Windows),
                 QStringLiteral("~"));

        // Fresh WSL tab opened from native Windows PowerShell defaults to ~
        QCOMPARE(resolveInitialCwd(wslProf, QString(), QStringLiteral("C:\\Users\\ak\\proj"),
                                   ShellKind::PowerShell, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("~"));
        // Splitting/duplicating an existing WSL pane inherits its WSL Linux CWD
        QCOMPARE(resolveInitialCwd(wslProf, QString(), QStringLiteral("/home/ak/work"),
                                   ShellKind::WindowsWsl, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("/home/ak/work"));
        // Opening native PowerShell from a focused WSL pane sanitizes POSIX path to Windows home
        QCOMPARE(resolveInitialCwd(winPwsh, QString(), QStringLiteral("/home/ak/work"),
                                   ShellKind::WindowsWsl, TargetOs::Windows, QStringLiteral("C:\\Users\\ak")),
                 QStringLiteral("C:\\Users\\ak"));
        // startingDirectory applies when explicitCwd is empty, and explicitCwd overrides startingDirectory
        // Use real OS-built temporary directories so the test passes identically on Linux, macOS, and Windows.
        QTemporaryDir cwdTmp;
        QVERIFY(cwdTmp.isValid());
        const QString startDir = QDir(cwdTmp.path()).filePath(QStringLiteral("projects"));
        const QString explicitDir = QDir(cwdTmp.path()).filePath(QStringLiteral("explicit"));
        const QString otherDir = QDir(cwdTmp.path()).filePath(QStringLiteral("other"));
        QVERIFY(QDir().mkpath(startDir));
        QVERIFY(QDir().mkpath(explicitDir));
        QVERIFY(QDir().mkpath(otherDir));
        ShellProfile startDirProf = winPwsh;
        startDirProf.startingDirectory = startDir;
        QCOMPARE(resolveInitialCwd(startDirProf, QString(), otherDir,
                                   ShellKind::PowerShell, currentTargetOs(), cwdTmp.path()),
                 startDir);
        QCOMPARE(resolveInitialCwd(startDirProf, explicitDir, otherDir,
                                   ShellKind::PowerShell, currentTargetOs(), cwdTmp.path()),
                 explicitDir);
    }

    [[maybe_unused]] static void testShellProfileSessionCliAndUi() {
        using namespace GhosttyUnionShell;
        using namespace GhosttyUnionSession;

        QTemporaryDir rootTmp;
        QVERIFY(rootTmp.isValid());
        const QString sessionPath = QDir(rootTmp.path()).filePath(QStringLiteral("session.json"));
        const QString histDir = QDir(rootTmp.path()).filePath(QStringLiteral("pane-history"));
        const QString profilesPath = QDir(rootTmp.path()).filePath(QStringLiteral("profiles.json"));

        const QByteArray prevSess = qgetenv("GHOSTTY_UNION_SESSION_PATH");
        const bool hadSess = qEnvironmentVariableIsSet("GHOSTTY_UNION_SESSION_PATH");
        const QByteArray prevHist = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const bool hadHist = qEnvironmentVariableIsSet("GHOSTTY_UNION_HISTORY_DIR");
        const QByteArray prevShell = qgetenv("GHOSTTY_UNION_SHELL");
        const bool hadShell = qEnvironmentVariableIsSet("GHOSTTY_UNION_SHELL");
        const QByteArray prevProf = qgetenv("GHOSTTY_UNION_PROFILES_PATH");
        const bool hadProf = qEnvironmentVariableIsSet("GHOSTTY_UNION_PROFILES_PATH");
        QSettings settings;
        const bool hadDefaultSetting = settings.contains(QStringLiteral("shell/defaultProfile"));
        const QVariant prevDefaultSetting = settings.value(QStringLiteral("shell/defaultProfile"));

        const auto restoreGuard = qScopeGuard([&]() {
            if (hadSess) qputenv("GHOSTTY_UNION_SESSION_PATH", prevSess); else qunsetenv("GHOSTTY_UNION_SESSION_PATH");
            if (hadHist) qputenv("GHOSTTY_UNION_HISTORY_DIR", prevHist); else qunsetenv("GHOSTTY_UNION_HISTORY_DIR");
            if (hadShell) qputenv("GHOSTTY_UNION_SHELL", prevShell); else qunsetenv("GHOSTTY_UNION_SHELL");
            if (hadProf) qputenv("GHOSTTY_UNION_PROFILES_PATH", prevProf); else qunsetenv("GHOSTTY_UNION_PROFILES_PATH");
            QSettings s;
            if (hadDefaultSetting) s.setValue(QStringLiteral("shell/defaultProfile"), prevDefaultSetting);
            else s.remove(QStringLiteral("shell/defaultProfile"));
        });

        qputenv("GHOSTTY_UNION_SESSION_PATH", sessionPath.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", histDir.toUtf8());
        qputenv("GHOSTTY_UNION_PROFILES_PATH", profilesPath.toUtf8());
        qunsetenv("GHOSTTY_UNION_SHELL");
        settings.remove(QStringLiteral("shell/defaultProfile"));

        // Mixed-shell SessionState v1 round-trip + legacy v1 compatibility + missing-profile fallback
        SessionSplitNode leaf1;
        leaf1.type = SessionSplitNode::Type::Terminal;
        leaf1.cwd = rootTmp.path();
        leaf1.active = true;
        leaf1.paneId = GhosttyUnionHistory::generatePaneId();
        leaf1.shellProfileId = QStringLiteral("bash");

        SessionSplitNode leaf2;
        leaf2.type = SessionSplitNode::Type::Terminal;
        leaf2.cwd = rootTmp.path();
        leaf2.paneId = GhosttyUnionHistory::generatePaneId();
        leaf2.shellProfileId = QStringLiteral("adhoc:sh");
        leaf2.shellProgram = QStringLiteral("/bin/sh");
        leaf2.shellArgs = QStringList{QStringLiteral("-i")};

        SessionSplitNode splitRoot;
        splitRoot.type = SessionSplitNode::Type::Split;
        splitRoot.orientation = Qt::Horizontal;
        splitRoot.ratios = {0.5, 0.5};
        splitRoot.children = {leaf1, leaf2};

        SessionState state;
        state.version = 1;
        state.windows.append(SessionWindowState{{}, false, 0, {SessionTabState{{}, false, splitRoot}}});
        QVERIFY(saveToFile(state, sessionPath));
        const auto reloaded = loadFromFile(sessionPath);
        QVERIFY(reloaded.has_value());
        const auto &rChildren = reloaded->windows[0].tabs[0].root.children;
        QCOMPARE(rChildren.size(), 2);
        QCOMPARE(rChildren[0].shellProfileId, QStringLiteral("bash"));
        QCOMPARE(rChildren[1].shellProfileId, QStringLiteral("adhoc:sh"));
        QCOMPARE(rChildren[1].shellProgram, QStringLiteral("/bin/sh"));
        QCOMPARE(rChildren[1].shellArgs, QStringList{QStringLiteral("-i")});

        // Legacy v1 JSON without shell fields loads cleanly
        const QJsonObject legacyObj{
            {QStringLiteral("version"), 1},
            {QStringLiteral("windows"), QJsonArray{QJsonObject{
                {QStringLiteral("activeTabIndex"), 0},
                {QStringLiteral("tabs"), QJsonArray{QJsonObject{
                    {QStringLiteral("splitTree"), QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("terminal")},
                        {QStringLiteral("cwd"), rootTmp.path()},
                        {QStringLiteral("active"), true},
                    }},
                }}},
            }}},
        };
        const auto legacyParsed = fromJson(legacyObj);
        QVERIFY(legacyParsed.has_value());
        QVERIFY(legacyParsed->windows[0].tabs[0].root.shellProfileId.isEmpty());

        // Missing saved profile triggers fallback diagnostic cleanly
        const ShellCatalog liveCat = discoverProfiles();
        const RestoreProfileResult missingRes = resolveProfileForRestore(
            QStringLiteral("wsl:RemovedDistro"), QString(), {}, liveCat);
        QVERIFY(missingRes.usedFallback);
        QVERIFY(missingRes.diagnostic.contains(QLatin1String("shell.profile.restore_fallback")));
        QVERIFY(missingRes.profile.isValid());

        // CLI profile & shell resolution
        const CliProfileResult emptyCli = resolveCliProfile(QString(), QString(), liveCat);
        QVERIFY(!emptyCli.profile.has_value());
        QVERIFY(!emptyCli.bypassSessionRestore);

        const ShellProfile &firstProf = liveCat.visibleProfiles.first();
        const CliProfileResult byName = resolveCliProfile(firstProf.displayName.toUpper(), QString(), liveCat);
        QVERIFY(byName.profile.has_value());
        QCOMPARE(byName.profile->id, firstProf.id);
        QVERIFY(byName.bypassSessionRestore);

        const CliProfileResult unknownCli = resolveCliProfile(QStringLiteral("no-such-profile"), QString(), liveCat);
        QVERIFY(unknownCli.profile.has_value());
        QVERIFY(unknownCli.bypassSessionRestore);
        QVERIFY(!unknownCli.warnings.isEmpty());

        const CliProfileResult dualCli = resolveCliProfile(firstProf.id, QStringLiteral("/bin/sh"), liveCat);
        QVERIFY(dualCli.profile.has_value());
        QCOMPARE(dualCli.profile->program, QStringLiteral("/bin/sh"));
        QVERIFY(!dualCli.warnings.isEmpty());

        // Built binary --help documents --profile and --shell cleanly alongside existing flags
        const QString appBin = QDir(QCoreApplication::applicationDirPath()).filePath(
#ifdef Q_OS_WIN
            QStringLiteral("ghostty-union.exe")
#else
            QStringLiteral("ghostty-union")
#endif
        );
        if (QFileInfo::exists(appBin)) {
            QProcess helpProc;
            helpProc.start(appBin, QStringList{QStringLiteral("--help")});
            QVERIFY(helpProc.waitForFinished(5000));
            QCOMPARE(helpProc.exitCode(), 0);
            const QString helpOut = QString::fromUtf8(helpProc.readAllStandardOutput());
            QVERIFY(helpOut.contains(QLatin1String("--profile")));
            QVERIFY(helpOut.contains(QLatin1String("--shell")));
            QVERIFY(helpOut.contains(QLatin1String("--working-directory")));
        }

#ifndef Q_OS_WIN
        // POSIX live UI, multi-shell panes, split inheritance, non-history /bin/sh, and spawn failure exit(127)
        const QString bashExe = QStandardPaths::findExecutable(QStringLiteral("bash"));
        const QString shExe = QStandardPaths::findExecutable(QStringLiteral("sh"));
        QVERIFY(!shExe.isEmpty());

        ShellProfile shProf;
        shProf.id = QStringLiteral("sh");
        shProf.displayName = QStringLiteral("POSIX Shell (sh)");
        shProf.program = shExe;
        shProf.kind = ShellKind::PosixSh;

        ShellProfile secondProf = shProf;
        if (!bashExe.isEmpty()) {
            secondProf.id = QStringLiteral("bash");
            secondProf.displayName = QStringLiteral("Bash");
            secondProf.program = bashExe;
            secondProf.kind = ShellKind::PosixBash;
        }

        // Open two MainWindows to verify +/▾ chrome, Set Default Profile persistence, and cross-window tooltip sync
        MainWindow winA(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge, shProf);
        MainWindow winB(rootTmp.path(), nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge, shProf);
        winA.resize(900, 600);
        winB.resize(900, 600);
        winA.show();
        winB.show();
        QVERIFY(QTest::qWaitForWindowExposed(&winA));
        QVERIFY(QTest::qWaitForWindowExposed(&winB));

        auto *plusA = winA.findChild<QToolButton *>(QStringLiteral("newTabButton"));
        auto *dropA = winA.findChild<QToolButton *>(QStringLiteral("shellProfileMenuButton"));
        auto *plusB = winB.findChild<QToolButton *>(QStringLiteral("newTabButton"));
        QVERIFY(plusA && dropA && plusB);
        // Dropdown button matches "+" new tab button dimensions and vertical alignment with the tab bar
        QCOMPARE(dropA->size(), plusA->size());
        QCOMPARE(dropA->geometry().top(), plusA->geometry().top());
        QVERIFY(dropA->height() >= 27);

        // Initial tab fallback title reflects shProf rather than hardcoded "zsh"
        auto *tabsA = winA.findChild<QTabWidget *>();
        QVERIFY(tabsA != nullptr);
        QVERIFY(std::abs(plusA->mapTo(&winA, QPoint(0, 0)).y() -
                         tabsA->tabBar()->mapTo(&winA, QPoint(0, 3)).y()) <= 1);
        auto *pane0 = qobject_cast<TerminalTabPane *>(tabsA->widget(0));
        QVERIFY(pane0 && pane0->activeTerminal());
        QCOMPARE(pane0->activeTerminal()->shellProfile().id, shProf.id);
        QCOMPARE(tabsA->tabText(0), shProf.displayName);

        // /bin/sh pane must not create an orphan .history file on disk
        QTest::qWait(250);
        QVERIFY(!QFileInfo::exists(pane0->activeTerminal()->historyFilePath()));

        // Plain split inherits active pane's shell (shProf); explicit split-with-profile uses secondProf
        TerminalWidget *shTerm0 = pane0->activeTerminal();
        pane0->splitActive(Qt::Horizontal);
        QCOMPARE(pane0->activeTerminal()->shellProfile().id, shProf.id);
        pane0->splitActive(Qt::Vertical, secondProf);
        TerminalWidget *secondTerm = pane0->activeTerminal();
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        // Verify live mixed-shell panes execute commands independently in the same window
        winA.raise();
        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(shTerm0, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        shTerm0->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->hasFocus(), 2000);
        QTest::keyClicks(shTerm0, QStringLiteral("echo __MIXED_SH_OK__"));
        QTest::keyClick(shTerm0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->plainTextSnapshot().contains(QLatin1String("__MIXED_SH_OK__")),
                                 kLiveShellTimeoutMs);

        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->hasFocus(), 2000);
        QTest::keyClicks(secondTerm, QStringLiteral("echo __MIXED_SECOND_OK__"));
        QTest::keyClick(secondTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->plainTextSnapshot().contains(QLatin1String("__MIXED_SECOND_OK__")),
                                 kLiveShellTimeoutMs);

        // Pick a discovered profile distinct from secondProf (or register an isolated custom sh profile
        // in the temp profiles.json on minimal hosts where /bin/sh is symlinked to bash and no other shell exists).
        ShellProfile switchTargetProf;
        for (const ShellProfile &cand : discoverProfiles().visibleProfiles) {
            if (cand.id.compare(secondProf.id, Qt::CaseInsensitive) != 0) {
                switchTargetProf = cand;
                break;
            }
        }
        if (!switchTargetProf.isValid()) {
            QFile pf(profilesPath);
            QVERIFY(pf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            pf.write(QJsonDocument(QJsonObject{
                         {QStringLiteral("profiles"),
                          QJsonArray{QJsonObject{
                              {QStringLiteral("id"), QStringLiteral("custom-alt-sh")},
                              {QStringLiteral("name"), QStringLiteral("Alt POSIX Shell")},
                              {QStringLiteral("program"), shExe},
                          }}},
                     })
                         .toJson(QJsonDocument::Compact));
            pf.close();
            for (const ShellProfile &cand : discoverProfiles().visibleProfiles) {
                if (cand.id == QLatin1String("custom-alt-sh")) {
                    switchTargetProf = cand;
                    break;
                }
            }
        }
        QVERIFY(switchTargetProf.isValid());
        QVERIFY(switchTargetProf.id.compare(secondProf.id, Qt::CaseInsensitive) != 0);

        // Terminal context menu exposes Switch Pane Shell, Split Right With Shell, and Split Down With Shell
        QTest::mouseClick(secondTerm, Qt::RightButton, Qt::NoModifier, QPoint(24, 24));
        QMenu *termCtxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (termCtxMenu = secondTerm->findChild<QMenu *>(QStringLiteral("terminalContextMenu"))) != nullptr &&
                termCtxMenu->isVisible(),
            2000);
        auto *switchPaneMenu = termCtxMenu->findChild<QMenu *>(QStringLiteral("switchShellMenu"));
        QVERIFY(switchPaneMenu != nullptr);
        QVERIFY(termCtxMenu->findChild<QMenu *>(QStringLiteral("splitRightWithShellMenu")) != nullptr);
        QVERIFY(termCtxMenu->findChild<QMenu *>(QStringLiteral("splitDownWithShellMenu")) != nullptr);

        // Switch ONLY secondTerm in place from secondProf -> switchTargetProf without disturbing sibling shTerm0
        const QString prevPaneId = secondTerm->paneId();
        QAction *switchTargetAct = nullptr;
        for (QAction *a : switchPaneMenu->actions()) {
            if (a->data().toString().compare(switchTargetProf.id, Qt::CaseInsensitive) == 0) {
                switchTargetAct = a;
                break;
            }
        }
        QVERIFY(switchTargetAct != nullptr);
        switchTargetAct->trigger();
        termCtxMenu->close();
        QCOMPARE(secondTerm->shellProfile().id, switchTargetProf.id);
        QVERIFY(secondTerm->paneId() != prevPaneId);
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(shTerm0->shellProfile().id, shProf.id);

        // Verify switched pane executes live commands in the new shell while sibling remains alive
        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->hasFocus(), 2000);
        QTest::keyClicks(secondTerm, QStringLiteral("echo __SWITCHED_PANE_OK__"));
        QTest::keyClick(secondTerm, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(secondTerm->plainTextSnapshot().contains(QLatin1String("__SWITCHED_PANE_OK__")),
                                 kLiveShellTimeoutMs);

        winA.activateWindow();
        QApplication::processEvents();
        QTest::mouseClick(shTerm0, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        shTerm0->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->hasFocus(), 2000);
        QTest::keyClicks(shTerm0, QStringLiteral("echo __SIBLING_ALIVE_OK__"));
        QTest::keyClick(shTerm0, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(shTerm0->plainTextSnapshot().contains(QLatin1String("__SIBLING_ALIVE_OK__")),
                                 kLiveShellTimeoutMs);

        // Focus secondTerm again and switch it back to secondProf via the tab-bar dropdown's Switch Current Pane Shell menu
        QTest::mouseClick(secondTerm, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
        secondTerm->setFocus();
        QTRY_VERIFY_WITH_TIMEOUT(pane0->activeTerminal() == secondTerm, 2000);
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *switchDropdown = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (switchDropdown = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                switchDropdown->isVisible(),
            2000);
        auto *dropSwitchSub = switchDropdown->findChild<QMenu *>(QStringLiteral("dropdownSwitchPaneShellMenu"));
        QVERIFY(dropSwitchSub != nullptr);
        QAction *switchBackAct = nullptr;
        for (QAction *a : dropSwitchSub->actions()) {
            if (a->data().toString().compare(secondProf.id, Qt::CaseInsensitive) == 0) {
                switchBackAct = a;
                break;
            }
        }
        QVERIFY(switchBackAct != nullptr);
        switchBackAct->trigger();
        switchDropdown->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);
        QCOMPARE(shTerm0->shellProfile().id, shProf.id);

        // Tab context menu exposes New Tab With Shell, Switch Active Pane Shell, and Duplicate Tab
        QTabBar *tabBarA = tabsA->tabBar();
        QVERIFY(tabBarA != nullptr);
        const QPoint tab0Center = tabBarA->tabRect(0).center();
        QContextMenuEvent tabCtxEv(QContextMenuEvent::Mouse, tab0Center, tabBarA->mapToGlobal(tab0Center));
        QCoreApplication::sendEvent(tabBarA, &tabCtxEv);
        QMenu *tabCtxMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (tabCtxMenu = winA.findChild<QMenu *>(QStringLiteral("tabBarContextMenu"))) != nullptr &&
                tabCtxMenu->isVisible(),
            2000);
        QVERIFY(tabCtxMenu->findChild<QMenu *>(QStringLiteral("newTabWithShellMenu")) != nullptr);
        QVERIFY(tabCtxMenu->findChild<QMenu *>(QStringLiteral("switchTabShellMenu")) != nullptr);
        QAction *dupAct = nullptr;
        for (QAction *a : tabCtxMenu->actions()) {
            if (a->text() == QLatin1String("Duplicate Tab")) {
                dupAct = a;
                break;
            }
        }
        QVERIFY(dupAct != nullptr);
        dupAct->trigger();
        tabCtxMenu->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(tabsA->count(), 2);
        auto *dupPane = qobject_cast<TerminalTabPane *>(tabsA->widget(1));
        QVERIFY(dupPane && dupPane->activeTerminal());
        QCOMPARE(dupPane->activeTerminal()->shellProfile().id, secondProf.id);

        // Set Default Profile via dropdown updates QSettings and both open windows' "+" tooltips
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *pickerMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((pickerMenu = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                                     pickerMenu->isVisible(),
                                 2000);
        auto *defaultSub = pickerMenu->findChild<QMenu *>(QStringLiteral("setDefaultProfileMenu"));
        QVERIFY(defaultSub != nullptr);
        QAction *pickDefaultAct = nullptr;
        for (QAction *a : defaultSub->actions()) {
            if (a->data().toString() == secondProf.id) {
                pickDefaultAct = a;
                break;
            }
        }
        QVERIFY(pickDefaultAct != nullptr);
        pickDefaultAct->trigger();
        pickerMenu->close();
        QCOMPARE(loadDefaultProfileId(), secondProf.id);
        QVERIFY(plusA->toolTip().contains(secondProf.displayName));
        QVERIFY(plusB->toolTip().contains(secondProf.displayName));

        // Clicking "+" opens a new tab with the persisted default profile
        QTest::mouseClick(plusA, Qt::LeftButton);
        QCOMPARE(tabsA->count(), 3);
        auto *pane2 = qobject_cast<TerminalTabPane *>(tabsA->widget(2));
        QVERIFY(pane2 && pane2->activeTerminal());
        QCOMPARE(pane2->activeTerminal()->shellProfile().id, secondProf.id);

        // S-2.1: Selecting a top-level profile directly from the dropdown menu opens a new tab with that profile
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::mouseClick(dropA, Qt::LeftButton);
        QMenu *newTabDropMenu = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(
            (newTabDropMenu = winA.findChild<QMenu *>(QStringLiteral("shellProfileMenu"))) != nullptr &&
                newTabDropMenu->isVisible(),
            2000);
        QAction *newTabTopAct = nullptr;
        for (QAction *a : newTabDropMenu->actions()) {
            if (a->data().toString().compare(switchTargetProf.id, Qt::CaseInsensitive) == 0) {
                newTabTopAct = a;
                break;
            }
        }
        QVERIFY(newTabTopAct != nullptr);
        newTabTopAct->trigger();
        newTabDropMenu->close();
        QCoreApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(tabsA->count(), 4);
        auto *pane3 = qobject_cast<TerminalTabPane *>(tabsA->widget(3));
        QVERIFY(pane3 && pane3->activeTerminal());
        QCOMPARE(pane3->activeTerminal()->shellProfile().id, switchTargetProf.id);

        // S-5.2: MainWindow session restore with missing profile ID falls back cleanly to default profile
        {
            SessionSplitNode missingLeaf;
            missingLeaf.type = SessionSplitNode::Type::Terminal;
            missingLeaf.cwd = rootTmp.path();
            missingLeaf.active = true;
            missingLeaf.paneId = GhosttyUnionHistory::generatePaneId();
            missingLeaf.shellProfileId = QStringLiteral("wsl:RemovedDistro");
            SessionWindowState restoreWinState{{}, false, 0, {SessionTabState{{}, false, missingLeaf}}};
            MainWindow restoredWin(restoreWinState, nullptr, GhosttyUnionTheme::TerminalThemeId::SolarForge);
            auto *rTabs = restoredWin.findChild<QTabWidget *>();
            QVERIFY(rTabs && rTabs->count() == 1);
            auto *rPane = qobject_cast<TerminalTabPane *>(rTabs->widget(0));
            QVERIFY(rPane && rPane->activeTerminal());
            QCOMPARE(rPane->activeTerminal()->shellProfile().id, secondProf.id);
        }

        // POSIX SHELL=/bin/sh on hosts where /bin/sh -> bash must still discover bash
        if (!bashExe.isEmpty()) {
            ShellDiscoveryContext shEnvCtx;
            shEnvCtx.targetOs = TargetOs::Linux;
            shEnvCtx.posixEnvShellOverride = shExe;
            shEnvCtx.profilesConfigPath = profilesPath;
            const ShellCatalog shEnvCat = discoverProfiles(shEnvCtx);
            QVERIFY(findProfileByIdOrName(shEnvCat.visibleProfiles, QStringLiteral("sh")).has_value());
            QVERIFY(findProfileByIdOrName(shEnvCat.visibleProfiles, QStringLiteral("bash")).has_value());
        }

        // Custom Zsh profile env.ZDOTDIR is preserved across the per-pane Zsh history wrapper
        const QString zshExe = QStandardPaths::findExecutable(QStringLiteral("zsh"));
        if (!zshExe.isEmpty()) {
            const QString customZdot = QDir(rootTmp.path()).filePath(QStringLiteral("custom-zdotdir"));
            QVERIFY(QDir().mkpath(customZdot));
            const QString markerFile = QDir(rootTmp.path()).filePath(QStringLiteral("zshrc-loaded.ok"));
            QFile zrc(QDir(customZdot).filePath(QStringLiteral(".zshrc")));
            QVERIFY(zrc.open(QIODevice::WriteOnly | QIODevice::Truncate));
            zrc.write(QStringLiteral("touch \"%1\"\n").arg(markerFile).toUtf8());
            zrc.close();

            ShellProfile zdotProf;
            zdotProf.id = QStringLiteral("custom:zdot-zsh");
            zdotProf.displayName = QStringLiteral("Custom Zsh");
            zdotProf.program = zshExe;
            zdotProf.kind = ShellKind::PosixZsh;
            zdotProf.env.insert(QStringLiteral("ZDOTDIR"), customZdot);
            TerminalWidget zdotTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, zdotProf);
            zdotTerm.resize(640, 400);
            zdotTerm.show();
            QVERIFY(QTest::qWaitForWindowExposed(&zdotTerm));
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(markerFile), kLiveShellTimeoutMs);
        }

        // Invalid executable fails pre-fork validation deterministically and emits exited(127)
        ShellProfile missingBin;
        missingBin.id = QStringLiteral("custom:missing");
        missingBin.displayName = QStringLiteral("Missing Shell");
        missingBin.program = QDir(rootTmp.path()).filePath(QStringLiteral("does-not-exist-shell"));
        missingBin.kind = ShellKind::Custom;

        // Switching a LIVE pane to a missing binary or bad-shebang (+x) script rolls back atomically without closing the pane
        QVERIFY(!secondTerm->switchShellProfile(missingBin));
        QCoreApplication::processEvents();
        QVERIFY(winA.isVisible());
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        const QString badShebangPath = QDir(rootTmp.path()).filePath(QStringLiteral("bad-shebang.sh"));
        {
            QFile sf(badShebangPath);
            QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Truncate));
            sf.write("#!/bin/sh\r\nexec /bin/sh \"$@\"\r\n");
            sf.close();
            QVERIFY(sf.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        }
        ShellProfile badShebangProf;
        badShebangProf.id = QStringLiteral("custom:bad-shebang");
        badShebangProf.displayName = QStringLiteral("Bad Shebang");
        badShebangProf.program = badShebangPath;
        badShebangProf.kind = ShellKind::Custom;
        QVERIFY(!secondTerm->switchShellProfile(badShebangProf));
        QCoreApplication::processEvents();
        QVERIFY(winA.isVisible());
        QCOMPARE(pane0->terminalCount(), 3);
        QCOMPARE(secondTerm->shellProfile().id, secondProf.id);

        // Fresh pane spawn failure emits exited(127)
        TerminalWidget badTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, missingBin);
        QSignalSpy exitSpy(&badTerm, &TerminalWidget::exited);
        badTerm.resize(640, 400);
        badTerm.show();
        QVERIFY(QTest::qWaitForWindowExposed(&badTerm));
        QTRY_COMPARE_WITH_TIMEOUT(exitSpy.count(), 1, 3000);
        QCOMPARE(exitSpy.first().at(1).toInt(), 127);

        // Generation guard: switching immediately after queued spawn failure cancels stale exited(127)
        TerminalWidget recoverTerm(rootTmp.path(), nullptr, /*startShell=*/true, {}, missingBin);
        QSignalSpy recoverExitSpy(&recoverTerm, &TerminalWidget::exited);
        recoverTerm.resize(640, 400);
        recoverTerm.show();
        QVERIFY(QTest::qWaitForWindowExposed(&recoverTerm));
        QVERIFY(recoverTerm.switchShellProfile(shProf));
        QTest::qWait(200);
        QCOMPARE(recoverExitSpy.count(), 0);
        QCOMPARE(recoverTerm.shellProfile().id, shProf.id);

        // Eager GHOSTTY_UNION_SHELL resolution sets m_shellProfile at construction time
        qputenv("GHOSTTY_UNION_SHELL", shExe.toUtf8());
        TerminalWidget envTerm(rootTmp.path(), nullptr, /*startShell=*/false);
        QCOMPARE(envTerm.shellProfile().kind, ShellKind::PosixSh);
        QCOMPARE(envTerm.shellProfile().program, shExe);
#endif
    }

    [[maybe_unused]] static void testLiveShellEnvironmentIsolationAndHostHomeProtection() {
        QVERIFY(g_shellIsolation && g_shellIsolation->isActive());
        QVERIFY(QStandardPaths::isTestModeEnabled());
        const QString sandboxRoot = QDir::cleanPath(g_shellIsolation->rootPath());
        auto verifyUnderSandbox = [&](const char *varName) {
            const QString val = QDir::cleanPath(qEnvironmentVariable(varName));
            QVERIFY2(!val.isEmpty(), varName);
            QVERIFY2(val.startsWith(sandboxRoot),
                     qPrintable(QStringLiteral("%1=%2").arg(QLatin1String(varName), val)));
        };
        verifyUnderSandbox("GHOSTTY_UNION_HISTORY_DIR");
        verifyUnderSandbox("GHOSTTY_UNION_CONFIG_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_PROFILES_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_WORKSPACES_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_SESSION_PATH");
        verifyUnderSandbox("GHOSTTY_UNION_UPDATE_STATE_PATH");
#ifndef Q_OS_WIN
        verifyUnderSandbox("HOME");
        verifyUnderSandbox("ZDOTDIR");
        verifyUnderSandbox("XDG_CONFIG_HOME");
        verifyUnderSandbox("XDG_DATA_HOME");
        verifyUnderSandbox("XDG_CACHE_HOME");
        verifyUnderSandbox("XDG_STATE_HOME");
        const QString isoHome = QDir::cleanPath(qEnvironmentVariable("HOME"));
        QCOMPARE(isoHome, QDir::cleanPath(g_shellIsolation->homePath()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), isoHome);
        QCOMPARE(QDir::cleanPath(QDir::homePath()), isoHome);
        QVERIFY(QFileInfo::exists(QDir(isoHome).filePath(QStringLiteral(".zshenv"))));
        QVERIFY(QFileInfo::exists(QDir(isoHome).filePath(QStringLiteral(".zshrc"))));
        QVERIFY(!qEnvironmentVariableIsSet("HISTFILE"));
        QVERIFY(!qEnvironmentVariableIsSet("ENV"));
        QVERIFY(!qEnvironmentVariableIsSet("BASH_ENV"));
        QVERIFY(!qEnvironmentVariableIsSet("ZSH_COMPDUMP"));

        // Verify ShellTestIsolation defeats a hostile external host HOME with a pre-existing
        // .zsh_history.LOCK and blocking .zshrc/.zshenv, spawns a live shell within timeout,
        // leaves hostile dotfiles untouched, and cleans up + restores env on teardown.
        QTemporaryDir hostileHome;
        QVERIFY(hostileHome.isValid());
        const QString hostileMarker = hostileHome.filePath(QStringLiteral("hostile-rc-ran"));
        const QString hostileHist = hostileHome.filePath(QStringLiteral(".zsh_history"));
        const QString hostileLock = hostileHome.filePath(QStringLiteral(".zsh_history.LOCK"));
        const QString hostilePaneHist = hostileHome.filePath(QStringLiteral(".config/ghostty-union/pane-history"));
        auto writeHostile = [](const QString &path, const QByteArray &data) -> bool {
            QFile f(path);
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   f.write(data) == static_cast<qint64>(data.size()) && f.flush();
        };
        QVERIFY(writeHostile(hostileHist, QByteArrayLiteral("echo host_history\n")));
        QVERIFY(writeHostile(hostileLock, QByteArrayLiteral("stale-lock\n")));
        const QByteArray hostileRc =
            QStringLiteral("touch \"%1\"; sleep 10; exit 99\n").arg(hostileMarker).toUtf8();
        QVERIFY(writeHostile(hostileHome.filePath(QStringLiteral(".zshrc")), hostileRc));
        QVERIFY(writeHostile(hostileHome.filePath(QStringLiteral(".zshenv")), hostileRc));

        const QByteArray savedHome = qgetenv("HOME");
        const QByteArray savedZdot = qgetenv("ZDOTDIR");
        const QByteArray savedHistDir = qgetenv("GHOSTTY_UNION_HISTORY_DIR");
        const auto restoreOuter = qScopeGuard([&]() {
            qputenv("HOME", savedHome);
            qputenv("ZDOTDIR", savedZdot);
            qputenv("GHOSTTY_UNION_HISTORY_DIR", savedHistDir);
            qunsetenv("HISTFILE");
        });

        qputenv("HOME", hostileHome.path().toUtf8());
        qputenv("ZDOTDIR", hostileHome.path().toUtf8());
        qputenv("HISTFILE", hostileHist.toUtf8());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", hostilePaneHist.toUtf8());

        QString innerRoot;
        {
            GhosttyUnionTest::ShellTestIsolation innerIso;
            QVERIFY(innerIso.activate(/*isolateQtGlobals=*/false));
            innerRoot = innerIso.rootPath();
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(innerIso.homePath()));
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(innerIso.homePath()));
            QCOMPARE(QDir::cleanPath(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR")),
                     QDir::cleanPath(innerIso.historyPath()));
            QVERIFY(!qEnvironmentVariableIsSet("HISTFILE"));

            GhosttyUnionShell::ShellProfile prof;
            const QString zshExe = QStandardPaths::findExecutable(QStringLiteral("zsh"));
            if (!zshExe.isEmpty()) {
                prof.id = QStringLiteral("zsh");
                prof.displayName = QStringLiteral("Zsh");
                prof.program = zshExe;
                prof.kind = GhosttyUnionShell::ShellKind::PosixZsh;
            } else {
                prof.id = QStringLiteral("sh");
                prof.displayName = QStringLiteral("sh");
                prof.program = QStringLiteral("/bin/sh");
                prof.kind = GhosttyUnionShell::ShellKind::PosixSh;
            }
            TerminalWidget term(innerIso.homePath(), nullptr, /*startShell=*/true, {}, prof);
            term.resize(640, 360);
            term.show();
            QVERIFY(QTest::qWaitForWindowExposed(&term));
            term.setFocus();
            QTest::keyClicks(&term, QStringLiteral("echo __ISOLATED_LIVE_OK__"));
            QTest::keyClick(&term, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(
                term.plainTextSnapshot().contains(QLatin1String("__ISOLATED_LIVE_OK__")),
                kLiveShellTimeoutMs);
        }

        QVERIFY(!QDir(innerRoot).exists());
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HOME")), QDir::cleanPath(hostileHome.path()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("ZDOTDIR")), QDir::cleanPath(hostileHome.path()));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("HISTFILE")), QDir::cleanPath(hostileHist));
        QCOMPARE(QDir::cleanPath(qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR")),
                 QDir::cleanPath(hostilePaneHist));
        QVERIFY(!QFileInfo::exists(hostileMarker));
        QVERIFY(!QFileInfo::exists(hostilePaneHist));
        QFile lockCheck(hostileLock);
        QVERIFY(lockCheck.open(QIODevice::ReadOnly));
        QCOMPARE(lockCheck.readAll(), QByteArrayLiteral("stale-lock\n"));
        QFile histCheck(hostileHist);
        QVERIFY(histCheck.open(QIODevice::ReadOnly));
        QCOMPARE(histCheck.readAll(), QByteArrayLiteral("echo host_history\n"));
#endif
    }
};

#include "shell_profiles_smoke_test.moc"

} // namespace

QTEST_MAIN(ShellProfilesSmokeTest)
