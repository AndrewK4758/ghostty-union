#pragma once

#include <QString>
#include <QWidget>

#include <functional>

class QKeyEvent;
class QLabel;
class QPaintEvent;
class QPushButton;

namespace GhosttyUnionHandoff {

/**
 * In-window Solar Forge modal shown whenever closing a tab or pane that holds
 * an active mobile lease, even when window.confirm_tab_close = false.
 */
class LeasedCloseModal final : public QWidget {
    Q_OBJECT

public:
    explicit LeasedCloseModal(QWidget *parent = nullptr);
    ~LeasedCloseModal() override = default;

    void present(const QString &targetTitle,
                 std::function<void()> onDetach,
                 std::function<void()> onTerminate,
                 std::function<void()> onCancel);
    void dismiss();

    [[nodiscard]] QPushButton *detachButton() const { return m_detachBtn; }
    [[nodiscard]] QPushButton *terminateButton() const { return m_terminateBtn; }
    [[nodiscard]] QPushButton *cancelButton() const { return m_cancelBtn; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    QLabel *m_bodyLabel = nullptr;
    QPushButton *m_detachBtn = nullptr;
    QPushButton *m_terminateBtn = nullptr;
    QPushButton *m_cancelBtn = nullptr;
    std::function<void()> m_onDetach;
    std::function<void()> m_onTerminate;
    std::function<void()> m_onCancel;
};

} // namespace GhosttyUnionHandoff
