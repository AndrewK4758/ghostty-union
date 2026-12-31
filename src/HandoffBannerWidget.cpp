#include "HandoffBannerWidget.h"
#include "Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>

#include <algorithm>

HandoffBannerWidget::HandoffBannerWidget(QWidget *parentTerminal)
    : QWidget(parentTerminal) {
    setObjectName(QStringLiteral("handoffBannerWidget"));
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(QStringLiteral(
                      "QWidget#handoffBannerWidget {"
                      "  background: rgba(29, 27, 37, 238);"
                      "  border: 1px solid %1;"
                      "  border-radius: 7px;"
                      "}"
                      "QLabel#handoffBannerLabel {"
                      "  color: #F4F3F8;"
                      "  background: transparent;"
                      "  font-size: 12px;"
                      "  font-weight: 600;"
                      "}"
                      "QPushButton#handoffPullBackButton {"
                      "  background: %1;"
                      "  color: #16151C;"
                      "  border: none;"
                      "  border-radius: 5px;"
                      "  padding: 3px 10px;"
                      "  font-size: 11.5px;"
                      "  font-weight: 700;"
                      "}"
                      "QPushButton#handoffPullBackButton:hover {"
                      "  background: %2;"
                      "}")
                      .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
                           QString::fromLatin1(GhosttyUnionTheme::kAmberHex)));

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 4, 8, 4);
    layout->setSpacing(10);

    m_statusLabel = new QLabel(QStringLiteral("Handed off to Mobile"), this);
    m_statusLabel->setObjectName(QStringLiteral("handoffBannerLabel"));
    m_statusLabel->setFocusPolicy(Qt::NoFocus);

    m_pullBackBtn = new QPushButton(QStringLiteral("Pull Back"), this);
    m_pullBackBtn->setObjectName(QStringLiteral("handoffPullBackButton"));
    m_pullBackBtn->setFocusPolicy(Qt::NoFocus);
    m_pullBackBtn->setCursor(Qt::PointingHandCursor);
    m_pullBackBtn->setAutoDefault(false);
    m_pullBackBtn->setDefault(false);
    connect(m_pullBackBtn, &QPushButton::clicked, this, &HandoffBannerWidget::pullBackRequested);

    layout->addWidget(m_statusLabel, 1);
    layout->addWidget(m_pullBackBtn, 0);
    hide();
}

void HandoffBannerWidget::setLeasedState(bool leased,
                                         const QString &deviceName,
                                         uint16_t cols,
                                         uint16_t rows) {
    m_leased = leased;
    if (!leased) {
        hide();
        return;
    }
    QString text = QStringLiteral("Handed off to Mobile");
    if (!deviceName.trimmed().isEmpty()) {
        text += QStringLiteral(" (%1)").arg(deviceName.trimmed());
    }
    if (cols > 0 && rows > 0) {
        text += QStringLiteral(" · %1×%2").arg(cols).arg(rows);
    }
    text += QStringLiteral(" \u2014 Pull Back");
    m_statusLabel->setText(text);
    syncGeometry();
    raise();
    show();
}

QString HandoffBannerWidget::statusText() const {
    return m_statusLabel ? m_statusLabel->text() : QString();
}

void HandoffBannerWidget::syncGeometry() {
    QWidget *p = parentWidget();
    if (!p) {
        return;
    }
    constexpr int kMarginX = 12;
    constexpr int kMarginTop = 8;
    constexpr int kBarHeight = 32;
    const int availW = std::max(120, p->width() - 2 * kMarginX);
    const int desiredW = std::min(availW, std::max(260, sizeHint().width() + 8));
    const int x = (p->width() - desiredW) / 2;
    setGeometry(std::max(0, x), kMarginTop, desiredW, kBarHeight);
    if (m_leased) {
        raise();
    }
}
