#include "AppConfig.h"
#include "ConfigHelpContent.h"
#include "ConfigHelpWidget.h"
#include "KeybindRegistry.h"
#include "Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QtTest/QtTest>

#include <cstdio>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace GhosttyUnionConfig;
using namespace GhosttyUnionHelp;
using namespace GhosttyUnionKeybinds;
using GhosttyUnionShell::TargetOs;
using GhosttyUnionTheme::TerminalThemeId;

namespace {

struct StderrCapture {
    int savedFd = -1;
    QTemporaryFile file;
    StderrCapture() {
        if (file.open()) {
            std::fflush(stderr);
#ifdef Q_OS_WIN
            savedFd = _dup(_fileno(stderr));
            _dup2(file.handle(), _fileno(stderr));
#else
            savedFd = ::dup(::fileno(stderr));
            ::dup2(file.handle(), ::fileno(stderr));
#endif
        }
    }
    ~StderrCapture() { restore(); }
    QString readAndRestore() {
        restore();
        file.seek(0);
        return QString::fromUtf8(file.readAll());
    }
    void restore() {
        if (savedFd >= 0) {
            std::fflush(stderr);
#ifdef Q_OS_WIN
            _dup2(savedFd, _fileno(stderr));
            _close(savedFd);
#else
            ::dup2(savedFd, ::fileno(stderr));
            ::close(savedFd);
#endif
            savedFd = -1;
        }
    }
};

} // namespace

class HelpGuideTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() {
        QVERIFY(m_tempDir.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_tempDir.path());
        qputenv("GHOSTTY_UNION_HISTORY_DIR", m_tempDir.filePath(QStringLiteral("hist")).toUtf8());
        qputenv("GHOSTTY_UNION_NO_UPDATE_CHECK", "1");
    }

    void testHelpContentBuildersEscapingAndWidgetFiltering() {
        const auto cfg = AppConfig::defaults(TargetOs::Linux, DesktopPreset::Gnome);
        const QString xssPath = m_tempDir.filePath(QStringLiteral("<b>cfg&1</b>.toml"));
        const auto pal = resolvePalette(TerminalThemeId::SolarForge, cfg->theme.colors);

        const QString html = buildQuickGuideHtml(xssPath, cfg->keybinds, pal);
        QVERIFY(html.contains(QLatin1String("&lt;b&gt;cfg&amp;1&lt;/b&gt;.toml")));
        QVERIFY(!html.contains(QLatin1String("<b>cfg&1</b>")));
        QVERIFY(html.contains(QLatin1String("Precedence")));
        QVERIFY(html.contains(QLatin1String("default")));
        QVERIFY(html.contains(QLatin1String("unbind")));
        QVERIFY(html.contains(QLatin1String("Alt+Left")));

        const QList<KeymapRow> rows = buildKeymapRows(cfg->keybinds);
        QCOMPARE(rows.size(), kActionCount);
        QCOMPARE(rows.size(), 47);

        const QList<TomlSectionDoc> sections = buildTomlReferenceSections();
        QCOMPARE(sections.size(), 12);
        QCOMPARE(sections.first().sectionHeader, QStringLiteral("[config]"));
        QCOMPARE(sections.last().sectionHeader, QStringLiteral("[keybinds]"));

        const QString snippet = buildPaneFocusSnippet(cfg->keybinds);
        QVERIFY(snippet.contains(QLatin1String("[keybinds]")));
        QVERIFY(snippet.contains(QLatin1String("navigate_split_left")));

        ConfigHelpWidget widget;
        widget.updateContent(xssPath, cfg, TerminalThemeId::SolarForge);
        QCOMPARE(widget.totalKeymapRowCount(), 47);
        QCOMPARE(widget.visibleKeymapRowCount(), 47);
        QCOMPARE(widget.tomlSectionCount(), 12);
        QCOMPARE(widget.displayedPresetBadge(), QStringLiteral("gnome"));
        QCOMPARE(widget.displayedConfigPath(), QDir::toNativeSeparators(xssPath));
        QVERIFY(widget.minimumSizeHint().width() <= 240);

        auto *pathLabel = widget.findChild<QLabel *>(QStringLiteral("helpConfigPathLabel"));
        auto *browser = widget.findChild<QTextBrowser *>(QStringLiteral("helpQuickGuideBrowser"));
        QVERIFY(pathLabel != nullptr && browser != nullptr);
        QCOMPARE(pathLabel->textFormat(), Qt::PlainText);
        QCOMPARE(browser->openExternalLinks(), false);

        widget.setSearchFilterText(QStringLiteral("navigate_split"));
        QCOMPARE(widget.visibleKeymapRowCount(), 4);
        widget.setSearchFilterText(QStringLiteral("no_such_action_xyz"));
        QCOMPARE(widget.visibleKeymapRowCount(), 0);
        QCOMPARE(widget.totalKeymapRowCount(), 47);
        widget.setSearchFilterText(QString());
        QCOMPARE(widget.visibleKeymapRowCount(), 47);
    }

    void testDockPreferencesValidationClampingAndQSettingsCompat() {
        QSettings settings;
        settings.clear();
        settings.setValue(QStringLiteral("terminal/theme"), QStringLiteral("ollie"));
        settings.setValue(QStringLiteral("shell/defaultProfile"), QStringLiteral("zsh"));
        settings.sync();

        // Absent keys return defaults silently.
        {
            StderrCapture cap;
            const HelpDockPreferences prefs = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(prefs.docked, false);
            QCOMPARE(prefs.dockWidth, kDefaultHelpDockWidth);
            QVERIFY(!err.contains(QLatin1String("UNSOUND_CONDITION")));
        }

        // Valid round-trip preserves unrelated QSettings keys.
        saveHelpDockPreferences(HelpDockPreferences{true, 460});
        const HelpDockPreferences loaded = loadHelpDockPreferences();
        QCOMPARE(loaded.docked, true);
        QCOMPARE(loaded.dockWidth, 460);
        QCOMPARE(settings.value(QStringLiteral("terminal/theme")).toString(), QStringLiteral("ollie"));
        QCOMPARE(settings.value(QStringLiteral("shell/defaultProfile")).toString(), QStringLiteral("zsh"));

        // Per-field fallback: valid help/docked preserved when help/dockWidth is out-of-range.
        settings.setValue(QStringLiteral("help/docked"), true);
        settings.setValue(QStringLiteral("help/dockWidth"), 99999);
        settings.sync();
        {
            StderrCapture cap;
            const HelpDockPreferences p = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(p.docked, true);
            QCOMPARE(p.dockWidth, 420);
            QVERIFY(err.contains(QLatin1String("seam_type=UNSOUND_CONDITION")));
            QVERIFY(err.contains(QLatin1String("event_name=help.preferences.invalid_fallback")));
            QVERIFY(err.contains(QLatin1String("help/dockWidth")));
        }

        // Per-field fallback: valid help/dockWidth preserved when help/docked is corrupt.
        settings.setValue(QStringLiteral("help/docked"), QStringLiteral("corrupt"));
        settings.setValue(QStringLiteral("help/dockWidth"), 480);
        settings.sync();
        {
            StderrCapture cap;
            const HelpDockPreferences p = loadHelpDockPreferences();
            const QString err = cap.readAndRestore();
            QCOMPARE(p.docked, false);
            QCOMPARE(p.dockWidth, 480);
            QVERIFY(err.contains(QLatin1String("seam_type=UNSOUND_CONDITION")));
            QVERIFY(err.contains(QLatin1String("help/docked")));
        }

        // Clamping checks: narrow (< 580) half-split vs normal (>= 580) [300, 720] + 280px workspace floor.
        QCOMPARE(clampHelpDockWidth(9999, 1200), 720);
        QCOMPARE(clampHelpDockWidth(100, 1200), 300);
        QCOMPARE(clampHelpDockWidth(500, 620), 340);
        const int narrow = clampHelpDockWidth(9999, 520);
        QVERIFY(narrow > 0 && narrow <= 260);
    }

private:
    QTemporaryDir m_tempDir;
};

QTEST_MAIN(HelpGuideTest)
#include "help_guide_test.moc"
