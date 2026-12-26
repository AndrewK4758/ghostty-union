#include "LeasedCloseModal.h"
#include "WorkspaceModalTheme.h"

#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

namespace GhosttyUnionHandoff {

LeasedCloseModal::LeasedCloseModal(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("leasedCloseModalOverlay"));
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outer = new QVBoxLayout(this);
    outer->setAlignment(Qt::AlignCenter);

    auto *card = new QFrame(this);
    card->setObjectName(QStringLiteral("leasedCloseCard"));
    card->setFixedWidth(440);
    card->setStyleSheet(GhosttyUnionWorkspace::workspaceModalStyleSheet(
        "leasedCloseCard", "leasedCloseTitle", "leasedCloseError",
        "QPushButton#leasedCloseDetachButton", "QPushButton#leasedCloseTerminateButton"));
    outer->addWidget(card);

    auto *root = new QVBoxLayout(card);
    root->setContentsMargins(20, 18, 20, 18);
    root->setSpacing(12);

    auto *title = new QLabel(QStringLiteral("Session Active on Mobile"), card);
    title->setObjectName(QStringLiteral("leasedCloseTitle"));
    root->addWidget(title);

    m_bodyLabel = new QLabel(card);
    m_bodyLabel->setWordWrap(true);
    root->addWidget(m_bodyLabel);

    m_detachBtn = GhosttyUnionWorkspace::makeModalButton("Detach (Keep Running)", "leasedCloseDetachButton", card);
    m_terminateBtn = GhosttyUnionWorkspace::makeModalButton("Terminate Shell", "leasedCloseTerminateButton", card);
    m_cancelBtn = GhosttyUnionWorkspace::makeModalButton("Cancel", "leasedCloseCancelButton", card);

    connect(m_detachBtn, &QPushButton::clicked, this, [this]() {
        auto cb = std::move(m_onDetach);
        dismiss();
        if (cb) cb();
    });
    connect(m_terminateBtn, &QPushButton::clicked, this, [this]() {
        auto cb = std::move(m_onTerminate);
        dismiss();
        if (cb) cb();
    });
    connect(m_cancelBtn, &QPushButton::clicked, this, [this]() {
        auto cb = std::move(m_onCancel);
        dismiss();
        if (cb) cb();
    });

    GhosttyUnionWorkspace::addModalButtonRow(root, {m_detachBtn, m_terminateBtn, m_cancelBtn}, 8);
}

void LeasedCloseModal::present(const QString &targetTitle,
                               std::function<void()> onDetach,
                               std::function<void()> onTerminate,
                               std::function<void()> onCancel) {
    m_onDetach = std::move(onDetach);
    m_onTerminate = std::move(onTerminate);
    m_onCancel = std::move(onCancel);
    m_bodyLabel->setText(
        QStringLiteral("\"%1\" is currently leased to a mobile device. "
                       "Detach closes this desktop view while keeping the shell alive, "
                       "or Terminate ends the shell process.")
            .arg(targetTitle));
    show();
    raise();
    m_detachBtn->setFocus();
}

void LeasedCloseModal::dismiss() {
    m_onDetach = nullptr;
    m_onTerminate = nullptr;
    m_onCancel = nullptr;
    hide();
}

void LeasedCloseModal::paintEvent(QPaintEvent * /*event*/) {
    QPainter p(this);
    p.fillRect(rect(), QColor(12, 11, 16, 178));
}

void LeasedCloseModal::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        auto cb = std::move(m_onCancel);
        dismiss();
        if (cb) cb();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace GhosttyUnionHandoff
