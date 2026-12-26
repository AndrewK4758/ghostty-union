#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;

/**
 * Calm Qt::NoFocus child overlay banner rendered over a TerminalWidget while a
 * mobile device holds the pane lease. Keeps TerminalTabPane::m_rootSplitter
 * leaves as bare TerminalWidget* instances.
 */
class HandoffBannerWidget final : public QWidget {
    Q_OBJECT

public:
    explicit HandoffBannerWidget(QWidget *parentTerminal);
    ~HandoffBannerWidget() override = default;

    void setLeasedState(bool leased,
                        const QString &deviceName = {},
                        uint16_t cols = 0,
                        uint16_t rows = 0);
    [[nodiscard]] bool isLeasedVisible() const noexcept { return m_leased; }
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QPushButton *pullBackButton() const { return m_pullBackBtn; }

    void syncGeometry();

Q_SIGNALS:
    void pullBackRequested();

private:
    bool m_leased = false;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_pullBackBtn = nullptr;
};
