#pragma once

#include "MainWindow.h"
#include "UpdateChecker.h"

#include <QPixmap>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

class QKeyEvent;
class QLabel;
class QLineEdit;
class QMouseEvent;
class QPaintEvent;
class QPlainTextEdit;
class QProcess;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QVariantAnimation;

class ModalEmblemBadge final : public QWidget {
public:
    explicit ModalEmblemBadge(QWidget *parent = nullptr);

    void setDangerMode(bool closingWindow);

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

private:
    bool m_closingWindow = false;
};

class ModalCardWidget final : public QWidget {
public:
    explicit ModalCardWidget(QWidget *parent = nullptr);

    void setDangerMode(bool closingWindow);

    void setRevealProgress(qreal progress);

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

private:
    bool m_closingWindow = false;
    qreal m_revealProgress = 1.0;
};

class ModalRenameBadge final : public QWidget {
public:
    explicit ModalRenameBadge(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent * /*event*/) override;
};

class ModalSessionBadge final : public QWidget {
public:
    explicit ModalSessionBadge(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent * /*event*/) override;
};

class MainWindow::TabCloseModalOverlay final : public QWidget {
public:
    explicit TabCloseModalOverlay(QWidget *parent);

    void present(const QString &tabTitle,
                 int paneCount,
                 bool isLastTab,
                 std::function<void()> onConfirm,
                 std::function<void()> onCancel);

    void setLastTabState(bool isLastTab);

    void dismiss();

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void wheelEvent(QWheelEvent *event) override;

    bool focusNextPrevChild(bool /*next*/) override;

    void keyPressEvent(QKeyEvent *event) override;

private:
    void applyCopyAndAccent();

    void triggerConfirm();

    void triggerCancel();

    ModalCardWidget *m_card = nullptr;
    ModalEmblemBadge *m_badge = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_targetLabel = nullptr;
    QLabel *m_paneBadge = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_closeBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    QString m_tabTitle;
    int m_paneCount = 1;
    bool m_isLastTab = false;
    std::function<void()> m_onConfirm;
    std::function<void()> m_onCancel;
};

class MainWindow::TabRenameModalOverlay final : public QWidget {
public:
    explicit TabRenameModalOverlay(QWidget *parent);

    void present(const QString &currentTitle,
                 bool hasCustomTitle,
                 std::function<void(const QString &)> onSave,
                 std::function<void()> onCancel);

    void dismiss();

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

    bool focusNextPrevChild(bool next) override;

    void keyPressEvent(QKeyEvent *event) override;

private:
    void triggerSave(const QString &name);

    void triggerCancel();

    ModalCardWidget *m_card = nullptr;
    QLineEdit *m_input = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_resetBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    std::function<void(const QString &)> m_onSave;
    std::function<void()> m_onCancel;
};

class MainWindow::SessionSaveModalOverlay final : public QWidget {
public:
    explicit SessionSaveModalOverlay(QWidget *parent);

    void present(int openWindowCount,
                 int totalTabs,
                 int totalPanes,
                 bool multiWindowAlreadySaved,
                 std::function<void()> onSave,
                 std::function<void()> onSkip,
                 std::function<void()> onCancel);

    void dismiss();

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

    bool focusNextPrevChild(bool next) override;

    void keyPressEvent(QKeyEvent *event) override;

private:
    bool stepFocus(int delta);

    void triggerSave();

    void triggerSkip();

    void triggerCancel();

    ModalCardWidget *m_card = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    QPushButton *m_skipBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    std::function<void()> m_onSave;
    std::function<void()> m_onSkip;
    std::function<void()> m_onCancel;
};

class MainWindow::UpdatePromptModalOverlay final : public QWidget {
public:
    explicit UpdatePromptModalOverlay(QWidget *parent);

    ~UpdatePromptModalOverlay() override;

    void present(const GhosttyUnionUpdate::ReleaseInfo &info, MainWindow *owner);

    void presentChecking(MainWindow *owner);

    void presentUpToDate(const QString &latestTag, MainWindow *owner);

    void presentCheckFailed(const QString &reason, MainWindow *owner);

    [[nodiscard]] bool isInstalling() const;

    void dismiss();

protected:
    void paintEvent(QPaintEvent * /*event*/) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

    bool focusNextPrevChild(bool next) override;

    void keyPressEvent(QKeyEvent *event) override;

private:
    enum class ActionMode {
        Checking,
        UpToDate,
        CheckFailed,
        PromptUpdate,
        Installing,
        CopyCommand,
        RestartReady,
    };

    void showModalCard(QWidget *focusTarget);

    bool stepFocus(int delta);

    void redirectToPackagedCopyCommand();

    void appendLogChunk(const QByteArray &raw);

    void triggerLater();

    void triggerSkip();

    void triggerConfirm();

    ModalCardWidget *m_card = nullptr;
    QLabel *m_titleLabel = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QLabel *m_bodyLabel = nullptr;
    QPlainTextEdit *m_logOutput = nullptr;
    QPushButton *m_laterBtn = nullptr;
    QPushButton *m_skipBtn = nullptr;
    QPushButton *m_confirmBtn = nullptr;
    QVariantAnimation *m_revealAnim = nullptr;
    QPixmap m_frostedBackdrop;
    qreal m_revealProgress = 1.0;
    QPointer<MainWindow> m_owner;
    QPointer<QProcess> m_proc;
    GhosttyUnionUpdate::ReleaseInfo m_info;
    ActionMode m_mode = ActionMode::PromptUpdate;
    QString m_copyCommand;
};
