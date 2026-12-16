#pragma once

#include "AppConfig.h"
#include "ConfigHelpContent.h"
#include "Theme.h"

#include <QList>
#include <QWidget>
#include <memory>

class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTabWidget;
class QTableWidget;
class QTextBrowser;
class QVBoxLayout;

class ConfigHelpWidget final : public QWidget {
    Q_OBJECT

public:
    explicit ConfigHelpWidget(QWidget *parent = nullptr);

    void updateContent(const QString &configPath,
                       const std::shared_ptr<const GhosttyUnionConfig::AppConfig> &config,
                       GhosttyUnionTheme::TerminalThemeId themeId);

    void setDockedMode(bool docked);
    [[nodiscard]] bool isDockedMode() const { return m_docked; }

    [[nodiscard]] int currentTabIndex() const;
    void setCurrentTabIndex(int index);

    [[nodiscard]] QString searchFilterText() const;
    void setSearchFilterText(const QString &text);

    [[nodiscard]] int totalKeymapRowCount() const { return static_cast<int>(m_keymapRows.size()); }
    [[nodiscard]] int visibleKeymapRowCount() const;
    [[nodiscard]] int tomlSectionCount() const { return static_cast<int>(m_tomlSections.size()); }

    [[nodiscard]] QString displayedConfigPath() const;
    [[nodiscard]] QString displayedPresetBadge() const;

    [[nodiscard]] QSize minimumSizeHint() const override;

Q_SIGNALS:
    void openConfigRequested();
    void reloadConfigRequested();
    void copyConfigPathRequested();
    void toggleDockRequested();
    void closeRequested();

private:
    void buildUi();
    void buildQuickGuideTab();
    void buildKeymapTab();
    void buildTomlReferenceTab();
    void populateKeymapTable();
    void applyKeymapFilter(const QString &query);
    void copyToClipboardWithFeedback(QPushButton *button, const QString &text, const QString &idleLabel);

    QLabel *m_titleLabel = nullptr;
    QLabel *m_presetBadge = nullptr;
    QLabel *m_pathLabel = nullptr;
    QPushButton *m_dockToggleButton = nullptr;
    QPushButton *m_closeButton = nullptr;
    QPushButton *m_openConfigButton = nullptr;
    QPushButton *m_reloadButton = nullptr;
    QPushButton *m_copyPathButton = nullptr;
    QTabWidget *m_tabs = nullptr;
    QTextBrowser *m_quickGuideBrowser = nullptr;
    QPushButton *m_copyPaneFocusButton = nullptr;
    QLineEdit *m_searchInput = nullptr;
    QTableWidget *m_keymapTable = nullptr;
    QPushButton *m_copyActionSnippetButton = nullptr;
    QScrollArea *m_tomlScrollArea = nullptr;
    QVBoxLayout *m_tomlListLayout = nullptr;
    QPushButton *m_copyStarterTemplateButton = nullptr;

    QList<GhosttyUnionHelp::KeymapRow> m_keymapRows;
    QList<GhosttyUnionHelp::TomlSectionDoc> m_tomlSections;
    QString m_configPath;
    QString m_presetName;
    QString m_paneFocusSnippet;
    bool m_docked = false;
};
