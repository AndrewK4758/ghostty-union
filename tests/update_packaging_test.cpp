#include "MainWindow.h"
#include "TestShellIsolation.h"
#include "TestStderrCapture.h"
#include "UpdateChecker.h"
#include "UpdatePackaging.h"

#include <QApplication>
#include <QClipboard>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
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
};

QTEST_MAIN(UpdatePackagingTest)
#include "update_packaging_test.moc"
