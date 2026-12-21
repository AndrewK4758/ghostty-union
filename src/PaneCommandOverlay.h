#pragma once

#include "CommandTracker.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <optional>

class QLabel;
class QPushButton;
class QToolButton;
class QWidget;
class TerminalWidget;

namespace GhosttyUnionWorkspace {
class WorkspaceRegistry;
}

class PaneCommandOverlay final : public QObject {
    Q_OBJECT

public:
    static constexpr int kScrollbarHitWidth = 14;
    static constexpr int kEasyButtonWidth = 28;
    static constexpr int kEasyButtonHeight = 22;
    static constexpr int kMinPaneWidthForButton = 96 + 2 * kEasyButtonWidth + 4;

    explicit PaneCommandOverlay(TerminalWidget *terminal,
                                GhosttyUnionWorkspace::WorkspaceRegistry *registry = nullptr);
    ~PaneCommandOverlay() override = default;

    void setWorkspaceRegistry(GhosttyUnionWorkspace::WorkspaceRegistry *registry);
    void syncGeometry();
    void updateHoverRow(std::optional<GhosttyUnionWorkspace::TrackedRowMatch> match,
                        bool suppressOverlay);
    void hideRowSaveButton();
    void showSuggestion(const QString &normalizedCommand);
    void hideSuggestion();
    void openEasyCommandsMenu();
    bool saveCommandToGlobal(const QString &normalizedCommand, QString *errorOut = nullptr);

    [[nodiscard]] QToolButton *easyCommandsButton() const { return m_easyCommandsButton; }
    [[nodiscard]] QToolButton *rowSaveButton() const { return m_rowSaveButton; }
    [[nodiscard]] QWidget *suggestionToast() const { return m_suggestionToast; }
    [[nodiscard]] QString activeSuggestionCommand() const { return m_suggestedCommand; }

private:
    void onRegistryChanged();
    void refreshRowSaveState();
    void handleRowSaveClicked();
    void handleSuggestionSaveClicked();
    void handleSuggestionDismissClicked();

    TerminalWidget *m_terminal = nullptr;
    QPointer<GhosttyUnionWorkspace::WorkspaceRegistry> m_registry;
    QToolButton *m_easyCommandsButton = nullptr;
    QToolButton *m_rowSaveButton = nullptr;
    QWidget *m_suggestionToast = nullptr;
    QLabel *m_toastLabel = nullptr;
    QLabel *m_toastErrorLabel = nullptr;
    QPushButton *m_toastSaveBtn = nullptr;
    QPushButton *m_toastDismissBtn = nullptr;
    std::optional<GhosttyUnionWorkspace::TrackedRowMatch> m_hoveredMatch;
    QString m_suggestedCommand;
};
