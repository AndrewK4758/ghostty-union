#include "VpnPopupWidget.h"

#include "Theme.h"
#include "VpnCardPainter.h"
#include "VpnManager.h"
#include "VpnPopupStyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace {

constexpr int kPopupWidthPx = 368;
constexpr int kPopupMaxHeightPx = 380;

} // namespace

VpnPopupWidget::VpnPopupWidget(VpnManager *manager, QWidget *parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
    , m_manager(manager) {
    setObjectName(QStringLiteral("VpnPopupWidget"));
    setFixedWidth(kPopupWidthPx);
    setStyleSheet(VpnPopupStyle::popupStyleSheet());
    buildUi();
    connectManagerSignals();
    syncProfiles();
}

void VpnPopupWidget::setManager(VpnManager *manager) {
    if (m_manager == manager) {
        return;
    }
    if (m_manager) {
        disconnect(m_manager, nullptr, this, nullptr);
    }
    m_manager = manager;
    connectManagerSignals();
    syncProfiles();
}

void VpnPopupWidget::buildUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout();
    header->setSpacing(6);

    auto *title = new QLabel(QStringLiteral("WIREGUARD VPN"), this);
    title->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; font-weight: 700; letter-spacing: 0.8px;")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));
    header->addWidget(title);

    m_activeBadge = new QLabel(QStringLiteral("0 UP"), this);
    m_activeBadge->setStyleSheet(VpnPopupStyle::stateBadgeStyle(VpnProfileState::Disconnected));
    header->addWidget(m_activeBadge);
    header->addStretch(1);

    m_refreshBtn = new QPushButton(QStringLiteral("Refresh"), this);
    m_refreshBtn->setCursor(Qt::PointingHandCursor);
    connect(m_refreshBtn, &QPushButton::clicked, this, [this]() {
        if (m_errorBanner) {
            m_errorBanner->hide();
            m_errorBanner->clear();
        }
        if (m_manager) {
            m_manager->refreshProfiles();
        }
    });
    header->addWidget(m_refreshBtn);
    root->addLayout(header);

    m_errorBanner = new QLabel(this);
    m_errorBanner->setWordWrap(true);
    m_errorBanner->setStyleSheet(
        QStringLiteral("color: %1; background: rgba(255, 61, 0, 26);"
                       " border: 1px solid rgba(255, 152, 0, 120);"
                       " border-radius: 6px; padding: 5px 8px; font-size: 10.5px;")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kAmberHex)));
    m_errorBanner->hide();
    root->addWidget(m_errorBanner);

    m_emptyLabel = new QLabel(QStringLiteral("No WireGuard profiles found on this machine."), this);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 11px; padding: 12px 6px;")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kDimTextHex)));
    root->addWidget(m_emptyLabel);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setMaximumHeight(kPopupMaxHeightPx - 96);

    m_listHost = new QWidget(m_scrollArea);
    m_listHost->setObjectName(QStringLiteral("VpnListHost"));
    m_listLayout = new QVBoxLayout(m_listHost);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(6);
    m_listLayout->addStretch(1);
    m_scrollArea->setWidget(m_listHost);
    root->addWidget(m_scrollArea);
}

void VpnPopupWidget::connectManagerSignals() {
    if (!m_manager) {
        return;
    }
    connect(m_manager, &VpnManager::profilesChanged, this, &VpnPopupWidget::syncProfiles);
    connect(m_manager, &VpnManager::trafficUpdated, this, &VpnPopupWidget::updateTrafficLabels);
    connect(m_manager, &VpnManager::errorOccurred, this, &VpnPopupWidget::onErrorOccurred);
}

VpnPopupWidget::RowWidgets VpnPopupWidget::createRow(const VpnProfileEntry &entry) {
    RowWidgets row;
    row.container = new QFrame(m_listHost);
    row.container->setObjectName(QStringLiteral("VpnProfileRow"));

    auto *outer = new QVBoxLayout(row.container);
    outer->setContentsMargins(8, 7, 8, 7);
    outer->setSpacing(4);

    auto *top = new QHBoxLayout();
    top->setSpacing(6);

    row.toggle = new QCheckBox(entry.displayName, row.container);
    row.toggle->setCursor(Qt::PointingHandCursor);
    const QString profileId = entry.id;
    connect(row.toggle, &QCheckBox::toggled, this, [this, profileId](bool checked) {
        if (m_manager) {
            m_manager->toggleProfile(profileId, checked);
        }
    });
    top->addWidget(row.toggle, 1);

    row.stateBadge = new QLabel(row.container);
    top->addWidget(row.stateBadge);

    row.copyBtn = new QPushButton(QStringLiteral("Copy IP"), row.container);
    row.copyBtn->setCursor(Qt::PointingHandCursor);
    connect(row.copyBtn, &QPushButton::clicked, this, [this, profileId]() {
        const auto it = m_rows.constFind(profileId);
        if (it == m_rows.cend() || it->ipv4.isEmpty()) {
            return;
        }
        QApplication::clipboard()->setText(it->ipv4);
        QPushButton *btn = it->copyBtn;
        if (!btn) {
            return;
        }
        btn->setText(QStringLiteral("Copied"));
        const QPointer<QPushButton> guard(btn);
        QTimer::singleShot(900, this, [guard]() {
            if (guard) {
                guard->setText(QStringLiteral("Copy IP"));
            }
        });
    });
    top->addWidget(row.copyBtn);
    outer->addLayout(top);

    auto *bottom = new QHBoxLayout();
    bottom->setSpacing(6);

    row.metaLabel = new QLabel(row.container);
    row.metaLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 10px;")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kDimTextHex)));
    bottom->addWidget(row.metaLabel, 1);

    row.rateLabel = new QLabel(row.container);
    row.rateLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row.rateLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
            .arg(QString::fromLatin1(GhosttyUnionTheme::kCyanHex)));
    bottom->addWidget(row.rateLabel);
    outer->addLayout(bottom);

    updateRowMetadata(row, entry);
    updateRowRate(row, entry);
    return row;
}

void VpnPopupWidget::updateRowMetadata(RowWidgets &row, const VpnProfileEntry &entry) {
    if (row.toggle) {
        const QSignalBlocker blocker(row.toggle);
        row.toggle->setText(entry.displayName);
        row.toggle->setEnabled(entry.toggleable);
        const bool checked = (entry.state == VpnProfileState::Connected ||
                              entry.state == VpnProfileState::Connecting);
        row.toggle->setChecked(checked);
    }
    if (row.stateBadge) {
        row.stateBadge->setText(VpnPopupStyle::stateLabelText(entry.state));
        row.stateBadge->setStyleSheet(VpnPopupStyle::stateBadgeStyle(entry.state));
    }
    row.ipv4 = entry.ipv4;
    if (row.copyBtn) {
        row.copyBtn->setVisible(entry.isActive() && !entry.ipv4.isEmpty());
    }
    if (row.metaLabel) {
        QStringList parts;
        if (!entry.interfaceName.isEmpty()) {
            parts.append(entry.interfaceName);
        }
        if (!entry.ipv4.isEmpty()) {
            parts.append(entry.ipv4);
        } else if (entry.state == VpnProfileState::Error && !entry.lastError.isEmpty()) {
            parts.append(entry.lastError);
        } else if (!entry.source.isEmpty()) {
            parts.append(entry.source);
        }
        row.metaLabel->setText(parts.isEmpty() ? QStringLiteral("--") : parts.join(QStringLiteral(" · ")));
    }
}

void VpnPopupWidget::updateRowRate(RowWidgets &row, const VpnProfileEntry &entry) {
    if (!row.rateLabel) {
        return;
    }
    if (!entry.isActive()) {
        row.rateLabel->setText(QStringLiteral("↓0B/s  ↑0B/s"));
        row.rateLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 10px;")
                .arg(QString::fromLatin1(GhosttyUnionTheme::kDimTextHex)));
        return;
    }
    row.rateLabel->setText(QStringLiteral("↓%1  ↑%2")
                               .arg(VpnCardPainter::formatRateCompact(entry.rxBps),
                                    VpnCardPainter::formatRateCompact(entry.txBps)));
    row.rateLabel->setStyleSheet(
        QStringLiteral("color: %1; font-size: 10px; font-weight: 600;")
            .arg(QString::fromLatin1((entry.rxBps > 0.0 || entry.txBps > 0.0)
                                         ? GhosttyUnionTheme::kGreenHex
                                         : GhosttyUnionTheme::kTealHex)));
}

void VpnPopupWidget::syncProfiles() {
    const QList<VpnProfileEntry> profiles = m_manager ? m_manager->profiles() : QList<VpnProfileEntry>{};

    QHash<QString, VpnProfileEntry> byId;
    QStringList nextOrder;
    int activeCount = 0;
    for (const VpnProfileEntry &entry : profiles) {
        byId.insert(entry.id, entry);
        nextOrder.append(entry.id);
        if (entry.isActive()) {
            ++activeCount;
        }
    }

    // Remove rows whose IDs disappeared
    for (const QString &oldId : m_rowOrder) {
        if (!byId.contains(oldId)) {
            RowWidgets removed = m_rows.take(oldId);
            if (removed.container) {
                m_listLayout->removeWidget(removed.container);
                removed.container->deleteLater();
            }
        }
    }

    // Reconcile existing rows in place and append new ones (preserving QCheckBox identity)
    QStringList finalOrder;
    for (const QString &id : nextOrder) {
        const VpnProfileEntry &entry = byId[id];
        auto it = m_rows.find(id);
        if (it == m_rows.end()) {
            RowWidgets created = createRow(entry);
            m_listLayout->insertWidget(std::max(0, m_listLayout->count() - 1), created.container);
            m_rows.insert(id, created);
        } else {
            updateRowMetadata(*it, entry);
            updateRowRate(*it, entry);
        }
        finalOrder.append(id);
    }
    m_rowOrder = std::move(finalOrder);

    if (m_activeBadge) {
        m_activeBadge->setText(QStringLiteral("%1 UP").arg(activeCount));
        m_activeBadge->setStyleSheet(VpnPopupStyle::stateBadgeStyle(activeCount > 0 ? VpnProfileState::Connected
                                                                                    : VpnProfileState::Disconnected));
    }

    const bool empty = m_rows.isEmpty();
    if (m_emptyLabel) {
        m_emptyLabel->setVisible(empty);
    }
    if (m_scrollArea) {
        m_scrollArea->setVisible(!empty);
    }
    if (m_errorBanner && m_manager && m_manager->lastError().isEmpty()) {
        m_errorBanner->hide();
    }
    adjustSize();
}

void VpnPopupWidget::updateTrafficLabels() {
    if (!m_manager) {
        return;
    }
    for (const VpnProfileEntry &entry : m_manager->profiles()) {
        auto it = m_rows.find(entry.id);
        if (it != m_rows.end()) {
            updateRowRate(*it, entry);
        }
    }
}

void VpnPopupWidget::onErrorOccurred(const QString &error) {
    if (!m_errorBanner) {
        return;
    }
    const QString trimmed = error.trimmed();
    if (trimmed.isEmpty()) {
        m_errorBanner->hide();
        m_errorBanner->clear();
    } else {
        m_errorBanner->setText(trimmed);
        m_errorBanner->show();
    }
    adjustSize();
}

void VpnPopupWidget::showAnchoredTo(QWidget *anchor) {
    syncProfiles();
    adjustSize();
    if (!anchor) {
        show();
        return;
    }

    const QPoint anchorBottomRight = anchor->mapToGlobal(QPoint(anchor->width(), anchor->height()));
    const QPoint anchorTopLeft = anchor->mapToGlobal(QPoint(0, 0));
    QPoint pos(anchorBottomRight.x() - width(), anchorBottomRight.y() + 4);

    if (QScreen *screen = QApplication::screenAt(anchorTopLeft)) {
        const QRect avail = screen->availableGeometry();
        if (pos.x() + width() > avail.right()) {
            pos.setX(avail.right() - width());
        }
        if (pos.x() < avail.left()) {
            pos.setX(avail.left());
        }
        if (pos.y() + height() > avail.bottom()) {
            pos.setY(std::max(avail.top(), anchorTopLeft.y() - height() - 4));
        }
    }

    move(pos);
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
}

void VpnPopupWidget::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        hide();
        event->accept();
        return;
    }
    QFrame::keyPressEvent(event);
}

QCheckBox *VpnPopupWidget::rowCheckBox(const QString &id) const {
    const auto it = m_rows.constFind(id);
    return (it == m_rows.cend()) ? nullptr : it->toggle;
}

QString VpnPopupWidget::rowRateText(const QString &id) const {
    const auto it = m_rows.constFind(id);
    return (it == m_rows.cend() || !it->rateLabel) ? QString() : it->rateLabel->text();
}

QPushButton *VpnPopupWidget::rowCopyButton(const QString &id) const {
    const auto it = m_rows.constFind(id);
    return (it == m_rows.cend()) ? nullptr : it->copyBtn;
}

QString VpnPopupWidget::errorBannerText() const {
    return m_errorBanner ? m_errorBanner->text() : QString();
}
