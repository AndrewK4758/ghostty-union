#include "MainWindow.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "UpdateChecker.h"
#include "UpdatePackaging.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace GhosttyUnionUpdate;
using GhosttyUnionTest::captureStderr;

namespace {

ReleaseInfo makeSampleRelease() {
    ReleaseInfo info;
    info.tagName = QStringLiteral("v9.9.9");
    info.normalizedVersion = QStringLiteral("9.9.9");
    info.releaseName = QStringLiteral("Ghostty Union v9.9.9");
    info.htmlUrl = QStringLiteral("https://github.com/AndrewK4758/ghostty-union/releases/tag/v9.9.9");
    info.valid = true;
    return info;
}

} // namespace

class UpdatePackagingTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    static void testPackageManagerParsingAndUpgradeCommands() {
        // Parameterized mapping across all supported OS package managers plus unknown/empty.
        QCOMPARE(parsePackageManager(QStringLiteral("pacman")), PackageManager::Pacman);
        QCOMPARE(parsePackageManager(QStringLiteral(" PACMAN ")), PackageManager::Pacman);
        QCOMPARE(parsePackageManager(QStringLiteral("apt")), PackageManager::Apt);
        QCOMPARE(parsePackageManager(QStringLiteral("Apt")), PackageManager::Apt);
        QCOMPARE(parsePackageManager(QStringLiteral("rpm")), PackageManager::Rpm);
        QCOMPARE(parsePackageManager(QStringLiteral("RPM")), PackageManager::Rpm);
        QCOMPARE(parsePackageManager(QStringLiteral("homebrew")), PackageManager::Homebrew);
        QCOMPARE(parsePackageManager(QStringLiteral("Homebrew")), PackageManager::Homebrew);
        QCOMPARE(parsePackageManager(QStringLiteral("winget")), PackageManager::Winget);
        QCOMPARE(parsePackageManager(QStringLiteral("WinGet")), PackageManager::Winget);
        QCOMPARE(parsePackageManager(QString()), PackageManager::None);
        QCOMPARE(parsePackageManager(QStringLiteral("snap")), PackageManager::None);
        QCOMPARE(parsePackageManager(QStringLiteral("pacman; rm -rf /")), PackageManager::None);

        QCOMPARE(packageUpgradeCommand(PackageManager::Pacman),
                 QStringLiteral("sudo pacman -Syu ghostty-union"));
        QCOMPARE(packageUpgradeCommand(PackageManager::Apt),
                 QStringLiteral("sudo apt update && sudo apt install --only-upgrade ghostty-union"));
        QCOMPARE(packageUpgradeCommand(PackageManager::Rpm),
                 QStringLiteral("sudo dnf upgrade --refresh ghostty-union"));
        QCOMPARE(packageUpgradeCommand(PackageManager::Homebrew),
                 QStringLiteral("brew upgrade andrewk4758/tap/ghostty-union"));
        QCOMPARE(packageUpgradeCommand(PackageManager::Winget),
                 QStringLiteral("winget upgrade --id AndrewK4758.GhosttyUnion -e"));
        QCOMPARE(packageUpgradeCommand(PackageManager::None), QString());

        const QString body = packagedUpdateDialogBody(
            PackageManager::Pacman, QStringLiteral("v9.9.9"), QStringLiteral("1.6.0"));
        QVERIFY(body.contains(QLatin1String("pacman")));
        QVERIFY(body.contains(QLatin1String("v9.9.9")));
        QVERIFY(body.contains(QLatin1String("1.6.0")));
        QVERIFY(body.contains(QLatin1String("sudo pacman -Syu ghostty-union")));
    }

    static void testCompileTimePackagedMetadataMatchesMacros() {
#if GHOSTTY_UNION_PACKAGED
        QVERIFY(isPackagedBuild());
        QVERIFY(!packageManagerId().isEmpty());
        QVERIFY(parsePackageManager(packageManagerId()) != PackageManager::None);
        QVERIFY(!packageUpgradeCommand(parsePackageManager(packageManagerId())).isEmpty());
#else
        QVERIFY(!isPackagedBuild());
        QVERIFY(packageManagerId().isEmpty());
#endif
    }

    static void testPackagedUpdateDialogRedirectsToCopyCommand() {
#if !GHOSTTY_UNION_PACKAGED
        QSKIP("Requires GHOSTTY_UNION_PACKAGED=ON build");
#else
        GhosttyUnionTest::ShellTestIsolation iso;
        QVERIFY(iso.activate());

        MainWindow win;
        win.resize(900, 620);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        const ReleaseInfo info = makeSampleRelease();
        const QString pmId = packageManagerId();
        const QString expectedCmd = packageUpgradeCommand(parsePackageManager(pmId));
        QVERIFY(!expectedCmd.isEmpty());

        QString captured = captureStderr([&]() {
            win.showUpdatePrompt(info);
        });

        QVERIFY(win.isUpdateModalVisible());
        auto *titleLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptTitle"));
        auto *bodyLabel = win.findChild<QLabel *>(QStringLiteral("updatePromptBody"));
        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("updateConfirmButton"));
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        auto *skipBtn = win.findChild<QPushButton *>(QStringLiteral("updateSkipButton"));
        QVERIFY(titleLabel && bodyLabel && confirmBtn && laterBtn && skipBtn);

        QCOMPARE(titleLabel->text(), QStringLiteral("Update Available"));
        QCOMPARE(confirmBtn->text(), QStringLiteral("Copy Command"));
        QVERIFY(confirmBtn->isVisible() && confirmBtn->isEnabled());
        QVERIFY(laterBtn->isVisible() && laterBtn->isEnabled());
        QVERIFY(skipBtn->isVisible() && skipBtn->isEnabled());
        QVERIFY(bodyLabel->text().contains(expectedCmd));

        QVERIFY(captured.contains(QLatin1String("update.dialog.packaged_mode_redirect")));
        QVERIFY(captured.contains(QStringLiteral("package_manager=%1").arg(pmId)));
        QVERIFY(captured.contains(QLatin1String("action=copy_command")));

        QClipboard *cb = QApplication::clipboard();
        QVERIFY(cb != nullptr);
        cb->clear();
        QTest::mouseClick(confirmBtn, Qt::LeftButton);
        QCOMPARE(cb->text(), expectedCmd);
        QVERIFY(bodyLabel->text().contains(QLatin1String("Copied command to clipboard:")));
        QVERIFY(bodyLabel->text().contains(expectedCmd));
        QVERIFY(win.findChildren<QProcess *>().isEmpty());

        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());

        // Re-present and verify Escape dismisses cleanly without side effects.
        win.showUpdatePrompt(info);
        QVERIFY(win.isUpdateModalVisible());
        QWidget *modal = win.findChild<QWidget *>(QStringLiteral("updatePromptModal"));
        QVERIFY(modal != nullptr);
        QTest::keyClick(modal, Qt::Key_Escape);
        QVERIFY(!win.isUpdateModalVisible());
#endif
    }

    static void testNonPackagedUpdateDialogKeepsPromptUpdate() {
#if GHOSTTY_UNION_PACKAGED
        QSKIP("Requires GHOSTTY_UNION_PACKAGED=OFF build");
#else
        GhosttyUnionTest::ShellTestIsolation iso;
        QVERIFY(iso.activate());

        MainWindow win;
        win.resize(900, 620);
        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));

        QVERIFY(!isPackagedBuild());
        win.showUpdatePrompt(makeSampleRelease());
        QVERIFY(win.isUpdateModalVisible());

        auto *confirmBtn = win.findChild<QPushButton *>(QStringLiteral("updateConfirmButton"));
        auto *laterBtn = win.findChild<QPushButton *>(QStringLiteral("updateLaterButton"));
        QVERIFY(confirmBtn && laterBtn);
        QCOMPARE(confirmBtn->text(), QStringLiteral("Update Now"));

        QTest::mouseClick(laterBtn, Qt::LeftButton);
        QVERIFY(!win.isUpdateModalVisible());
#endif
    }

    static void testWingetManifestGeneratorAndValidatorRejectRedundantDisplayVersion() {
        const QString sourceRoot = QStringLiteral(GHOSTTY_UNION_SOURCE_DIR);
        const QString scriptPath = QDir(sourceRoot).filePath(
            QStringLiteral("packaging/windows/generate-winget-manifests.ps1"));
        const QString verifyScriptPath = QDir(sourceRoot).filePath(
            QStringLiteral("packaging/repo/verify-linux-packages.sh"));

        QFile scriptFile(scriptPath);
        QVERIFY2(scriptFile.open(QIODevice::ReadOnly | QIODevice::Text),
                 qPrintable(scriptFile.errorString()));
        const QString scriptText = QString::fromUtf8(scriptFile.readAll());
        QVERIFY(scriptText.contains(QLatin1String("redundant_display_version")));
        QVERIFY(scriptText.contains(QLatin1String("winget-manifest.version.1.28.0.schema.json")));
        QVERIFY(scriptText.contains(QLatin1String("winget-manifest.installer.1.28.0.schema.json")));
        QVERIFY(scriptText.contains(QLatin1String("winget-manifest.defaultLocale.1.28.0.schema.json")));
        QVERIFY(scriptText.contains(QLatin1String("ManifestVersion: 1.28.0")));
        QVERIFY(!scriptText.contains(QLatin1String("1.9.0.schema.json")));
        QVERIFY(!scriptText.contains(QLatin1String("ManifestVersion: 1.9.0")));

        const QRegularExpression installerTemplateRe(
            QStringLiteral(R"(\$installerYaml\s*=\s*@\"\r?\n(.*?)\r?\n\"@)"),
            QRegularExpression::DotMatchesEverythingOption);
        const QRegularExpressionMatch match = installerTemplateRe.match(scriptText);
        QVERIFY(match.hasMatch());

        const QString version = QStringLiteral("1.7.3");
        const QString sha256 = QString(64, QLatin1Char('A'));
        const QString url = QStringLiteral(
            "https://github.com/AndrewK4758/ghostty-union/releases/download/v1.7.3/"
            "ghostty-union-1.7.3-windows-x64-setup.exe");
        QString rendered = match.captured(1);
        rendered.replace(QLatin1String("$pkgId"), QLatin1String("AndrewK4758.GhosttyUnion"));
        rendered.replace(QLatin1String("$Version"), version);
        rendered.replace(QLatin1String("$productCode"),
                         QLatin1String("{7B4F8D2E-5C3A-4E91-9A6B-1F8E2C4D7A39}_is1"));
        rendered.replace(QLatin1String("$InstallerUrl"), url);
        rendered.replace(QLatin1String("$sha256"), sha256);
        rendered.replace(QLatin1String("`$schema="), QLatin1String("$schema="));
        rendered.append(QLatin1Char('\n'));

        QVERIFY(rendered.contains(QLatin1String("AppsAndFeaturesEntries:")));
        QVERIFY(!rendered.contains(QRegularExpression(
            QStringLiteral(R"((?m)^\s*DisplayVersion:\s*1\.7\.3\s*$)"))));

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const auto writeTemp = [&](const QString &name, const QByteArray &data) -> QString {
            const QString p = tempDir.filePath(name);
            QFile f(p);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return {};
            f.write(data);
            return p;
        };

        const QString validPath = writeTemp(QStringLiteral("valid.installer.yaml"), rendered.toUtf8());
        QVERIFY(!validPath.isEmpty());

        QString redundant = rendered;
        redundant.replace(QLatin1String("  - DisplayName: Ghostty Union\n"),
                          QLatin1String("  - DisplayName: Ghostty Union\n    DisplayVersion: 1.7.3\n"));
        const QString redundantPath =
            writeTemp(QStringLiteral("redundant.installer.yaml"), redundant.toUtf8());
        QVERIFY(!redundantPath.isEmpty());

        QString distinct = rendered;
        distinct.replace(QLatin1String("  - DisplayName: Ghostty Union\n"),
                         QLatin1String("  - DisplayName: Ghostty Union\n    DisplayVersion: 1.7.3.0\n"));
        const QString distinctPath =
            writeTemp(QStringLiteral("distinct.installer.yaml"), distinct.toUtf8());
        QVERIFY(!distinctPath.isEmpty());

        QString badSha = rendered;
        badSha.replace(sha256, QLatin1String("NOT_A_SHA"));
        const QString badShaPath =
            writeTemp(QStringLiteral("badsha.installer.yaml"), badSha.toUtf8());
        QVERIFY(!badShaPath.isEmpty());

        // When PowerShell is available (e.g., Windows CI), execute the real generator script.
        QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh"));
        if (pwsh.isEmpty()) pwsh = QStandardPaths::findExecutable(QStringLiteral("powershell"));
        if (!pwsh.isEmpty()) {
            const QString dummyExe = writeTemp(QStringLiteral("setup.exe"), QByteArray("winget-test"));
            QVERIFY(!dummyExe.isEmpty());
            const QString outDir = tempDir.filePath(QStringLiteral("out"));
            QProcess proc;
            proc.start(pwsh, {QStringLiteral("-NoProfile"), QStringLiteral("-File"), scriptPath,
                              QStringLiteral("-InstallerPath"), dummyExe,
                              QStringLiteral("-OutputDir"), outDir,
                              QStringLiteral("-Version"), version,
                              QStringLiteral("-InstallerUrl"), url});
            QVERIFY(proc.waitForFinished(15000));
            QCOMPARE(proc.exitCode(), 0);
            QVERIFY(QFile::exists(QDir(outDir).filePath(QStringLiteral("AndrewK4758.GhosttyUnion.yaml"))));
            QVERIFY(QFile::exists(QDir(outDir).filePath(QStringLiteral("AndrewK4758.GhosttyUnion.locale.en-US.yaml"))));
            QFile genInst(QDir(outDir).filePath(QStringLiteral("AndrewK4758.GhosttyUnion.installer.yaml")));
            QVERIFY(genInst.open(QIODevice::ReadOnly | QIODevice::Text));
            const QString genText = QString::fromUtf8(genInst.readAll());
            QVERIFY(genText.contains(QLatin1String("AppsAndFeaturesEntries:")));
            QVERIFY(!genText.contains(QRegularExpression(
                QStringLiteral(R"((?m)^\s*DisplayVersion:\s*1\.7\.3\s*$)"))));
        }

#ifdef Q_OS_UNIX
        const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
        const QString py = QStandardPaths::findExecutable(QStringLiteral("python3"));
        if (!bash.isEmpty() && !py.isEmpty()) {
            QProcess yamlCheck;
            yamlCheck.start(py, {QStringLiteral("-c"), QStringLiteral("import yaml")});
            if (yamlCheck.waitForFinished(5000) && yamlCheck.exitCode() == 0) {
                const auto runValidator = [&](const QString &manifestPath) -> QPair<int, QString> {
                    QProcess p;
                    p.start(bash, {verifyScriptPath, QStringLiteral("--check-winget-manifest"), manifestPath});
                    if (!p.waitForFinished(10000)) return {-1, QStringLiteral("timeout")};
                    return {p.exitCode(), QString::fromUtf8(p.readAllStandardError())};
                };

                const auto okRes = runValidator(validPath);
                QVERIFY2(okRes.first == 0, qPrintable(okRes.second));

                const auto dupRes = runValidator(redundantPath);
                QVERIFY(dupRes.first != 0);
                QVERIFY2(dupRes.second.contains(QLatin1String("DisplayVersion")),
                         qPrintable(dupRes.second));

                const auto distRes = runValidator(distinctPath);
                QVERIFY2(distRes.first == 0, qPrintable(distRes.second));

                const auto shaRes = runValidator(badShaPath);
                QVERIFY(shaRes.first != 0);

                const QString linkPath = tempDir.filePath(QStringLiteral("link.installer.yaml"));
                QVERIFY(QFile::link(validPath, linkPath));
                const auto linkRes = runValidator(linkPath);
                QVERIFY(linkRes.first != 0);

                QString oldSchema = rendered;
                oldSchema.replace(QLatin1String("ManifestVersion: 1.28.0"),
                                  QLatin1String("ManifestVersion: 1.9.0"));
                const QString oldSchemaPath =
                    writeTemp(QStringLiteral("oldschema.installer.yaml"), oldSchema.toUtf8());
                QVERIFY(!oldSchemaPath.isEmpty());
                const auto oldSchemaRes = runValidator(oldSchemaPath);
                QVERIFY(oldSchemaRes.first != 0);
                QVERIFY2(oldSchemaRes.second.contains(QLatin1String("ManifestVersion")),
                         qPrintable(oldSchemaRes.second));
            }
        }
#endif
    }

    static void testDesktopExecResolutionPreventsTempStagingLeak() {
        const QString cmakeBin = QStandardPaths::findExecutable(QStringLiteral("cmake"));
        if (cmakeBin.isEmpty()) {
            QSKIP("cmake CLI unavailable");
        }
        const QString sourceRoot = QStringLiteral(GHOSTTY_UNION_SOURCE_DIR);
        const QString helperPath = QDir(sourceRoot).filePath(
            QStringLiteral("cmake/GhosttyUnionDesktopResolve.cmake"));
        QVERIFY(QFile::exists(helperPath));

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString scriptPath = tempDir.filePath(QStringLiteral("check.cmake"));
        QFile f(scriptPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        f.write(
            "include(\"${HELPER}\")\n"
            "ghostty_union_resolve_desktop_exec(OUT \"${PREFIX}\" \"bin\" \"${ENV_EXEC}\" \"${ENV_PREFIX}\")\n"
            "message(\"RESULT=${OUT}\")\n");
        f.close();

        auto runCase = [&](const QString &prefix,
                           const QString &envExec,
                           const QString &envPrefix) -> QString {
            QProcess p;
            p.start(cmakeBin, {
                QStringLiteral("-DHELPER=%1").arg(helperPath),
                QStringLiteral("-DPREFIX=%1").arg(prefix),
                QStringLiteral("-DENV_EXEC=%1").arg(envExec),
                QStringLiteral("-DENV_PREFIX=%1").arg(envPrefix),
                QStringLiteral("-P"), scriptPath,
            });
            if (!p.waitForFinished(10000) || p.exitCode() != 0) {
                return {};
            }
            const QString combined = QString::fromUtf8(p.readAllStandardOutput()) +
                                     QString::fromUtf8(p.readAllStandardError());
            const QRegularExpression re(QStringLiteral(R"(RESULT=(.*))"));
            const auto m = re.match(combined);
            return m.hasMatch() ? m.captured(1).trimmed() : QString();
        };

        QCOMPARE(runCase(QStringLiteral("/home/alice/.local"), {}, {}),
                 QStringLiteral("/home/alice/.local/bin/ghostty-union"));
        QCOMPARE(runCase(QStringLiteral("/tmp/gu-stage-123"), {}, {}),
                 QStringLiteral("ghostty-union"));
        QCOMPARE(runCase(QStringLiteral("/var/tmp/gu-pkg"), {}, {}),
                 QStringLiteral("ghostty-union"));
        QCOMPARE(runCase(QStringLiteral("/tmp/gu-stage-123"), {}, QStringLiteral("/home/alice/.local")),
                 QStringLiteral("/home/alice/.local/bin/ghostty-union"));
        QCOMPARE(runCase(QStringLiteral("/tmp/gu-stage-123"),
                         QStringLiteral("/opt/custom/ghostty-union"),
                         QStringLiteral("/home/alice/.local")),
                 QStringLiteral("/opt/custom/ghostty-union"));
    }

    static void testCanonicalVersionFileAndMetadataSync() {
        const QDir root(QStringLiteral(GHOSTTY_UNION_SOURCE_DIR));
        const auto readUtf8 = [&](const QString &relPath) -> QString {
            QFile f(root.filePath(relPath));
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                return {};
            }
            return QString::fromUtf8(f.readAll());
        };

        const QString ver = readUtf8(QStringLiteral("VERSION")).trimmed();
        const QRegularExpression semverRe(QStringLiteral(R"(^(\d+)\.(\d+)\.(\d+)$)"));
        const QRegularExpressionMatch semverMatch = semverRe.match(ver);
        QVERIFY2(semverMatch.hasMatch(), qPrintable(ver));
        QCOMPARE(ver, QStringLiteral(GHOSTTY_UNION_VERSION));

        const int expectedBuildNum = semverMatch.captured(1).toInt() * 100 +
                                     semverMatch.captured(2).toInt() * 10 +
                                     semverMatch.captured(3).toInt();

        const QString iosProject = readUtf8(QStringLiteral("mobile/ios/project.yml"));
        QVERIFY(iosProject.contains(QStringLiteral("MARKETING_VERSION: \"%1\"").arg(ver)));
        QVERIFY(iosProject.contains(
            QStringLiteral("CURRENT_PROJECT_VERSION: \"%1\"").arg(expectedBuildNum)));

        const QString pkgbuild = readUtf8(QStringLiteral("packaging/arch/PKGBUILD"));
        QVERIFY(pkgbuild.contains(QStringLiteral("pkgver=%1").arg(ver)));

        const QString formula = readUtf8(QStringLiteral("packaging/homebrew/ghostty-union.rb"));
        QVERIFY(formula.contains(QStringLiteral("version \"%1\"").arg(ver)));
        QVERIFY(formula.contains(QStringLiteral("archive/refs/tags/v%1.tar.gz").arg(ver)));

        const QString installPs1Path = root.filePath(QStringLiteral("scripts/install.ps1"));
        const QFileInfo installPs1Info(installPs1Path);
        QVERIFY(installPs1Info.exists());
        QVERIFY2(installPs1Info.size() < 100000,
                 qPrintable(QStringLiteral("scripts/install.ps1 too large: %1").arg(installPs1Info.size())));
        const QString installPs1 = readUtf8(QStringLiteral("scripts/install.ps1"));
        QVERIFY(!installPs1.contains(QLatin1String("$embeddedIcoBase64")));
    }
};

QTEST_MAIN(UpdatePackagingTest)
#include "update_packaging_test.moc"
