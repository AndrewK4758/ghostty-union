#include "AppConfig.h"
#include "AppConfigMobileParser.h"
#include "AppConfigWatcher.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#ifdef Q_OS_WIN
#include <QThread>
#endif
#include <QtTest/QtTest>

using namespace GhosttyUnionConfig;
using GhosttyUnionShell::TargetOs;

namespace {

class ScopedEnvVar final {
public:
    ScopedEnvVar(const char *name, const QString &value, bool unset = false)
        : m_name(name), m_hadOriginal(qEnvironmentVariableIsSet(name)), m_original(qgetenv(name)) {
        if (unset) {
            qunsetenv(name);
        } else {
            qputenv(name, value.toUtf8());
        }
    }
    ~ScopedEnvVar() {
        if (m_hadOriginal) {
            qputenv(m_name.constData(), m_original);
        } else {
            qunsetenv(m_name.constData());
        }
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
    if (!opened) {
        return false;
    }
    return f.write(data) == data.size() && f.flush();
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
    for (const auto &d : diags) {
        if (d.code == code && d.severity == sev) {
            return true;
        }
    }
    return false;
}

} // namespace

class ConfigTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tempDir.path());
        qRegisterMetaType<GhosttyUnionConfig::ConfigLoadResult>("GhosttyUnionConfig::ConfigLoadResult");
    }

    void cleanup() {
        QSettings settings;
        settings.clear();
        settings.sync();
    }

    void testMissingDefaultAndExplicitConfig() {
        const ScopedEnvVar clearCfg("GHOSTTY_UNION_CONFIG_PATH", {}, true);
        QSettings settings;
        settings.setValue(QStringLiteral("terminal/theme"), QStringLiteral("ollie"));
        settings.sync();

        const QString defaultPath = resolveConfigPath();
        QFile::remove(defaultPath);

        const ConfigLoadResult res = loadAppConfig(CliConfigOverrides{}, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!res.fatalError);
        QVERIFY(!res.fileExisted);
        QVERIFY(res.diagnostics.isEmpty());
        QVERIFY(!QFileInfo::exists(defaultPath));
        QCOMPARE(res.config->theme.name, GhosttyUnionTheme::TerminalThemeId::Ollie);
        QCOMPARE(res.config->updates.minIntervalHours, 0);

        CliConfigOverrides explicitMissing;
        explicitMissing.configPath = m_tempDir.filePath(QStringLiteral("does-not-exist.toml"));
        const ConfigLoadResult missingRes = loadAppConfig(explicitMissing, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!missingRes.fatalError);
        QVERIFY(!missingRes.fileExisted);
        QVERIFY(hasDiag(missingRes.diagnostics, QStringLiteral("config.file.missing"), DiagnosticSeverity::Warning));
        QCOMPARE(missingRes.config->theme.name, GhosttyUnionTheme::TerminalThemeId::Ollie);
    }

    void testPrecedenceAcrossCliEnvTomlQSettingsProfiles() {
        QSettings settings;
        settings.setValue(QStringLiteral("terminal/theme"), QStringLiteral("solar-forge"));
        settings.setValue(QStringLiteral("shell/defaultProfile"), QStringLiteral("bash"));
        settings.sync();

        const QString primaryProfiles = m_tempDir.filePath(QStringLiteral("primary-profiles.json"));
        const QString secondaryProfiles = m_tempDir.filePath(QStringLiteral("secondary-profiles.json"));
        QVERIFY(writeFileBytes(primaryProfiles,
                               R"({"version":1,"defaultProfile":"sh","profiles":[{"id":"primary-custom","name":"Primary","program":"/bin/sh"}]})"));
        QVERIFY(writeFileBytes(secondaryProfiles,
                               R"({"version":1,"defaultProfile":"sh","profiles":[{"id":"secondary-custom","name":"Secondary","program":"/bin/sh"}]})"));

        const QString envToml = m_tempDir.filePath(QStringLiteral("env-config.toml"));
        const QString cliToml = m_tempDir.filePath(QStringLiteral("cli-config.toml"));
        QVERIFY(writeFileBytes(envToml, "[font]\nsize = 16.0\n"));
        const QByteArray cliBody = QStringLiteral(
            "[theme]\nname = \"ollie\"\n"
            "[shells]\ndefault_profile = \"zsh\"\nprofiles_path = \"%1\"\n"
            "[telemetry]\nvpn_interface = \"wg0\"\n"
            "[updates]\ncheck_on_startup = true\n")
            .arg(QDir::fromNativeSeparators(secondaryProfiles)).toUtf8();
        QVERIFY(writeFileBytes(cliToml, cliBody));

        const ScopedEnvVar cfgEnv("GHOSTTY_UNION_CONFIG_PATH", envToml);
        const ScopedEnvVar profEnv("GHOSTTY_UNION_PROFILES_PATH", primaryProfiles);
        const ScopedEnvVar vpnEnv("GHOSTTY_UNION_VPN_INTERFACE", QStringLiteral("home-lan"));
        const ScopedEnvVar noUpdEnv("GHOSTTY_UNION_NO_UPDATE_CHECK", QStringLiteral("1"));

        CliConfigOverrides cli;
        cli.configPath = cliToml;
        cli.themeOverride = GhosttyUnionTheme::TerminalThemeId::SolarForge;

        const ConfigLoadResult res = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!res.fatalError);
        QCOMPARE(res.resolvedPath, cliToml);
        QCOMPARE(res.config->theme.name, GhosttyUnionTheme::TerminalThemeId::SolarForge);
        QVERIFY(res.config->themePinnedInToml);
        QVERIFY(res.config->defaultProfilePinnedInToml);
        QCOMPARE(res.config->telemetry.vpnInterface, QStringLiteral("home-lan"));
        QCOMPARE(res.config->updates.checkOnStartup, false);

        GhosttyUnionShell::ShellDiscoveryContext ctx = buildShellDiscoveryContext(*res.config);
        ctx.targetOs = TargetOs::Linux;
        ctx.posixShellCandidatesOverride = QStringList{
            QStringLiteral("/bin/sh"), QStringLiteral("/bin/bash"), QStringLiteral("/bin/zsh")};
        const auto catalog = GhosttyUnionShell::discoverProfiles(ctx);
        QCOMPARE(catalog.defaultProfileId, QStringLiteral("zsh"));
        QVERIFY(GhosttyUnionShell::findProfileByIdOrName(catalog.allProfiles, QStringLiteral("primary-custom")).has_value());
        QVERIFY(!GhosttyUnionShell::findProfileByIdOrName(catalog.allProfiles, QStringLiteral("secondary-custom")).has_value());

        // When GHOSTTY_UNION_PROFILES_PATH is unset, [shells].profiles_path takes effect.
        const ScopedEnvVar clearProfEnv("GHOSTTY_UNION_PROFILES_PATH", {}, true);
        const auto catalogFromToml = GhosttyUnionShell::discoverProfiles(ctx);
        QVERIFY(GhosttyUnionShell::findProfileByIdOrName(catalogFromToml.allProfiles, QStringLiteral("secondary-custom")).has_value());
    }

    void testSyntaxErrorRollbackAndOversizedFileCap() {
        const QString path = m_tempDir.filePath(QStringLiteral("syntax-test.toml"));
        QVERIFY(writeFileBytes(path, "[font]\nsize = 13.0\n"));

        CliConfigOverrides cli;
        cli.configPath = path;
        const ConfigLoadResult good = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!good.fatalError);
        QCOMPARE(good.config->font.size, 13.0);

        QByteArray badToml;
        for (int i = 1; i <= 11; ++i) {
            badToml.append("# filler line\n");
        }
        badToml.append("broken = [1, 2\n"); // line 12 syntax error
        QVERIFY(writeFileBytes(path, badToml));

        const ConfigLoadResult failed = loadAppConfig(cli, good.config, TargetOs::Linux, {}, {});
        QVERIFY(failed.fatalError);
        QCOMPARE(failed.config, good.config);
        QCOMPARE(failed.config->font.size, 13.0);
        bool foundLine12 = false;
        for (const auto &d : failed.diagnostics) {
            if (d.severity == DiagnosticSeverity::Error && d.line == 12 && d.message.contains(path)) {
                foundLine12 = true;
            }
        }
        QVERIFY(foundLine12);

        const QString bigPath = m_tempDir.filePath(QStringLiteral("oversized.toml"));
        QVERIFY(writeFileBytes(bigPath, QByteArray(kMaxConfigFileBytes + 64, '#')));
        CliConfigOverrides bigCli;
        bigCli.configPath = bigPath;
        const ConfigLoadResult bigRes = loadAppConfig(bigCli, good.config, TargetOs::Linux, {}, {});
        QVERIFY(bigRes.fatalError);
        QCOMPARE(bigRes.config, good.config);
        QVERIFY(hasDiag(bigRes.diagnostics, QStringLiteral("config.file.oversized"), DiagnosticSeverity::Error));

        CliConfigOverrides dirCli;
        dirCli.configPath = m_tempDir.path();
        const ConfigLoadResult dirRes = loadAppConfig(dirCli, good.config, TargetOs::Linux, {}, {});
        QVERIFY(dirRes.fatalError);
        QVERIFY(hasDiag(dirRes.diagnostics, QStringLiteral("config.file.unreadable"), DiagnosticSeverity::Error));
    }

    void testPerFieldValidationPaletteAndUnknownKeys() {
        const QString path = m_tempDir.filePath(QStringLiteral("validation.toml"));
        const QByteArray body = QStringLiteral(
            "[font]\nsize = 999.0\nfamily = \"JetBrains Mono\"\n"
            "[colors]\nbackground = \"not-hex\"\ncursor = \"#00FFAA\"\ncursor_text = \"#112233\"\n"
            "[colors.palette]\n0 = \"#102030\"\n"
            "[terminal]\nkitty_image_mediums = [\"direct\", \"file\"]\n"
            "terminfo = \"%1\"\npadding_x = 10\nunfocused_split_opacity = 0.75\n"
            "[window]\nconfirm_tab_close = false\ntray_icon = false\nclose_to_tray = true\ntray_icon_style = \"monochrome\"\nunknown_option = true\n"
            "[updates]\nmin_interval_hours = 12\n")
            .arg(QString(140, QLatin1Char('x'))).toUtf8();
        QVERIFY(writeFileBytes(path, body));

        CliConfigOverrides cli;
        cli.configPath = path;
        const ConfigLoadResult res = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!res.fatalError);
        QVERIFY(hasDiag(res.diagnostics, QStringLiteral("config.field.invalid"), DiagnosticSeverity::Warning));
        QVERIFY(hasDiag(res.diagnostics, QStringLiteral("config.key.unknown"), DiagnosticSeverity::Warning));

        // Invalid fields fell back per-field while valid siblings took effect.
        QCOMPARE(res.config->font.size, 10.5);
        QCOMPARE(res.config->font.family, QStringLiteral("JetBrains Mono"));
        QVERIFY(!res.config->theme.colors.background.has_value());
        QVERIFY(res.config->theme.colors.cursor.has_value());
        QCOMPARE(res.config->terminal.kittyImageMediumFile, true);
        QCOMPARE(res.config->terminal.kittyImageMediumTemp, false);
        QCOMPARE(res.config->terminal.kittyImageMediumShm, false);
        QCOMPARE(res.config->terminal.terminfo, QStringLiteral("auto"));
        QCOMPARE(res.config->terminal.paddingX, 10);
        QCOMPARE(res.config->terminal.unfocusedSplitOpacity, 0.75);
        QCOMPARE(res.config->window.confirmTabClose, false);
        QCOMPARE(res.config->window.trayIcon, false);
        QCOMPARE(res.config->window.closeToTray, true);
        QCOMPARE(res.config->window.trayIconStyle, TrayIconStyle::Monochrome);
        QCOMPARE(res.config->updates.minIntervalHours, 12);

        // Invalid tray_icon_style emits config.field.invalid and falls back to Auto.
        const QString badTrayPath = m_tempDir.filePath(QStringLiteral("bad-tray.toml"));
        QVERIFY(writeFileBytes(badTrayPath, "[window]\ntray_icon_style = \"invalid\"\n"));
        CliConfigOverrides badTrayCli;
        badTrayCli.configPath = badTrayPath;
        const ConfigLoadResult badTrayRes = loadAppConfig(badTrayCli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!badTrayRes.fatalError);
        QVERIFY(hasDiag(badTrayRes.diagnostics, QStringLiteral("config.field.invalid"), DiagnosticSeverity::Warning));
        QCOMPARE(badTrayRes.config->window.trayIconStyle, TrayIconStyle::Auto);

        const auto pal = resolvePalette(GhosttyUnionTheme::TerminalThemeId::SolarForge, res.config->theme.colors);
        QCOMPARE(pal.cursor.r, static_cast<uint8_t>(0x00));
        QCOMPARE(pal.cursor.g, static_cast<uint8_t>(0xFF));
        QCOMPARE(pal.cursor.b, static_cast<uint8_t>(0xAA));
        QCOMPARE(pal.cursorText.r, static_cast<uint8_t>(0x11));
        QCOMPARE(pal.ansi16[0].r, static_cast<uint8_t>(0x10));
        QCOMPARE(pal.ansi16[0].g, static_cast<uint8_t>(0x20));
        QCOMPARE(pal.ansi16[0].b, static_cast<uint8_t>(0x30));

        // Verify TOML [keybinds] + [keybinds.gnome] + [] unbind end-to-end through loadAppConfig.
        const QString kbPath = m_tempDir.filePath(QStringLiteral("kb-e2e.toml"));
        QVERIFY(writeFileBytes(kbPath,
            "[keybinds]\npreset = \"auto\"\nnew_tab = [\"default\", \"Ctrl+Alt+T\"]\nselect_tab_1 = []\n"
            "[keybinds.gnome]\nnavigate_split_left = \"Alt+H\"\n"));
        CliConfigOverrides kbCli;
        kbCli.configPath = kbPath;
        const ConfigLoadResult kbRes = loadAppConfig(kbCli, nullptr, TargetOs::Linux, QStringLiteral("ubuntu:GNOME"), {});
        QVERIFY(!kbRes.fatalError);
        QVERIFY(kbRes.diagnostics.isEmpty());
        QCOMPARE(kbRes.config->keybinds.activePreset(), GhosttyUnionKeybinds::DesktopPreset::Gnome);
        QCOMPARE(kbRes.config->keybinds.bindingsFor(GhosttyUnionKeybinds::ActionId::NewTab).size(), 2);
        QVERIFY(kbRes.config->keybinds.bindingsFor(GhosttyUnionKeybinds::ActionId::SelectTab1).isEmpty());
        QCOMPARE(kbRes.config->keybinds.primaryDisplayString(GhosttyUnionKeybinds::ActionId::NavigateSplitLeft),
                 QStringLiteral("Alt+H"));
    }

    void testStarterConfigAtomicCreateAndRoundTrip() {
        const QString starterPath = m_tempDir.filePath(QStringLiteral("nested/config.toml"));
        QString err;
        QCOMPARE(ensureStarterConfigExists(starterPath, &err), StarterCreateResult::Created);
        QVERIFY(err.isEmpty());
        QVERIFY(QFileInfo::exists(starterPath));

        CliConfigOverrides cli;
        cli.configPath = starterPath;
        const ConfigLoadResult parsed = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!parsed.fatalError);
        QVERIFY2(parsed.diagnostics.isEmpty(),
                 qPrintable(parsed.diagnostics.isEmpty() ? QString() : parsed.diagnostics.first().message));

        // Existing user bytes must never be overwritten.
        const QByteArray customBytes = "# user custom config\n[font]\nsize = 15.0\n";
        QVERIFY(writeFileBytes(starterPath, customBytes));
        QCOMPARE(ensureStarterConfigExists(starterPath, &err), StarterCreateResult::AlreadyExists);
        QFile verifyFile(starterPath);
        QVERIFY(verifyFile.open(QIODevice::ReadOnly));
        QCOMPARE(verifyFile.readAll(), customBytes);
    }

    void testAppConfigWatcherAtomicRenameDedupAndCancellation() {
        const QString watchDir = m_tempDir.filePath(QStringLiteral("watch-test"));
        QVERIFY(QDir().mkpath(watchDir));
        const QString path = QDir(watchDir).filePath(QStringLiteral("config.toml"));
        const QByteArray initialBytes = "[config]\nauto_reload = true\n[font]\nsize = 11.0\n";
        QVERIFY(writeFileBytes(path, initialBytes));

        CliConfigOverrides cli;
        cli.configPath = path;
        const ConfigLoadResult initRes = loadAppConfig(cli, nullptr, TargetOs::Linux, {}, {});
        QVERIFY(!initRes.fatalError);

        AppConfigWatcher watcher(cli);
        QSignalSpy spy(&watcher, &AppConfigWatcher::autoReloadTriggered);
        watcher.configure(path, true, initRes.contentSha256, initRes.config);
        QVERIFY(watcher.isActive());

        // 1. Atomic rename triggers one debounced reload advancing reloadEpoch.
        const QByteArray updatedBytes = "[config]\nauto_reload = true\n[font]\nsize = 14.0\n";
        QVERIFY(atomicWriteFile(path, updatedBytes));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 1500);
        const auto reloadRes = spy.at(0).at(0).value<ConfigLoadResult>();
        const uint64_t epoch1 = spy.at(0).at(1).toULongLong();
        QVERIFY(!reloadRes.fatalError);
        QCOMPARE(reloadRes.config->font.size, 14.0);
        QCOMPARE(epoch1, uint64_t{1});
        QCOMPARE(watcher.reloadEpoch(), uint64_t{1});

        // 2. Rewriting identical bytes is suppressed by SHA-256 content-hash dedup.
        QVERIFY(atomicWriteFile(path, updatedBytes));
        QTest::qWait(1500);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(watcher.reloadEpoch(), uint64_t{1});

        // 3. Manual reload cancels armed debounce timer and prevents stale auto-reload.
        const QByteArray manualBytes = "[config]\nauto_reload = true\n[font]\nsize = 15.0\n";
        QVERIFY(atomicWriteFile(path, manualBytes));
        QCoreApplication::processEvents();
        QCOMPARE(spy.count(), 1);
        const ConfigLoadResult manualRes = loadAppConfig(cli, reloadRes.config, TargetOs::Linux, {}, {});
        const uint64_t epoch2 = watcher.notifyManualReload(manualRes.contentSha256, manualRes.config);
        QCOMPARE(epoch2, uint64_t{2});
        QTest::qWait(1000);
        QCOMPARE(spy.count(), 1);

        // 4. Toggle-off stops watching so subsequent edits emit zero auto-reloads.
        watcher.configure(path, false, manualRes.contentSha256, manualRes.config);
        QVERIFY(!watcher.isActive());
        QVERIFY(atomicWriteFile(path, "[config]\nauto_reload = false\n[font]\nsize = 16.0\n"));
        QTest::qWait(400);
        QCOMPARE(spy.count(), 1);
    }

    void testRelayUrlRejectsLocalhostWs() {
        QVERIFY(GhosttyUnionConfig::Detail::isValidRelayUrl(QStringLiteral("ws://127.0.0.1:8080"), true));
        QVERIFY(GhosttyUnionConfig::Detail::isValidRelayUrl(QStringLiteral("ws://[::1]:8080"), true));
        QVERIFY(!GhosttyUnionConfig::Detail::isValidRelayUrl(QStringLiteral("ws://localhost:8080"), true));
        QVERIFY(!GhosttyUnionConfig::Detail::isValidRelayUrl(QStringLiteral("ws://127.0.0.1:8080"), false));
    }

private:
    QTemporaryDir m_tempDir;
};

QTEST_MAIN(ConfigTest)
#include "config_test.moc"
