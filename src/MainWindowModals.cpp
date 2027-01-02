#include "MainWindowModals.h"
#include "MainWindowTabChrome.h"
#include "ThemePalette.h"

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QEasingCurve>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRadialGradient>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShowEvent>
#include <QStandardPaths>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <algorithm>

#if defined(Q_OS_WIN)
#include <windows.h>
#endif

ModalEmblemBadge::ModalEmblemBadge(QWidget *parent)
    : QWidget(parent) {
    setFixedSize(56, 56);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void ModalEmblemBadge::setDangerMode(bool closingWindow) {
    if (m_closingWindow != closingWindow) {
        m_closingWindow = closingWindow;
        update();
    }
}

void ModalEmblemBadge::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPointF center(width() * 0.5, height() * 0.5);
    const QColor primaryAccent = m_closingWindow
                                     ? QColor(GhosttyUnionTheme::kRedOrangeHex)
                                     : QColor(GhosttyUnionTheme::kAmberHex);
    const QColor secondaryAccent(GhosttyUnionTheme::kGoldHex);

    // Soft outer luminous halo
    QRadialGradient halo(center, 27.0);
    QColor haloInner = primaryAccent;
    haloInner.setAlpha(68);
    QColor haloMid = primaryAccent;
    haloMid.setAlpha(20);
    halo.setColorAt(0.0, haloInner);
    halo.setColorAt(0.68, haloMid);
    halo.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawEllipse(center, 27.0, 27.0);

    // Medallion surface with luminous gradient ring
    const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
    QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
    fillGrad.setColorAt(0.0, m_closingWindow ? QColor(0x3D, 0x22, 0x26, 235) : QColor(0x3A, 0x2F, 0x22, 235));
    fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x26, 245));

    QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
    ringGrad.setColorAt(0.0, m_closingWindow ? primaryAccent : secondaryAccent);
    ringGrad.setColorAt(1.0, primaryAccent);

    p.setBrush(fillGrad);
    p.setPen(QPen(ringGrad, 1.4));
    p.drawEllipse(medallion);

    // Crisp vector terminal frame (>_) inside medallion
    const QRectF termRect(center.x() - 10.5, center.y() - 8.5, 21.0, 17.0);
    p.setBrush(QColor(0x16, 0x15, 0x1A, 220));
    p.setPen(QPen(QColor(255, 255, 255, 175), 1.35));
    p.drawRoundedRect(termRect, 3.5, 3.5);

    // Prompt chevron ">"
    QPainterPath chev;
    chev.moveTo(termRect.left() + 4.5, termRect.top() + 5.5);
    chev.lineTo(termRect.left() + 8.5, termRect.top() + 8.5);
    chev.lineTo(termRect.left() + 4.5, termRect.top() + 11.5);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(secondaryAccent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(chev);

    // Prompt cursor "_"
    p.setPen(QPen(QColor(GhosttyUnionTheme::kCyanHex), 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(termRect.left() + 11.0, termRect.top() + 11.5),
               QPointF(termRect.left() + 16.0, termRect.top() + 11.5));

    // Top-right crimson close badge dot
    const QPointF xCenter(center.x() + 14.5, center.y() - 14.0);
    p.setPen(QPen(QColor(0x25, 0x24, 0x2B), 1.8));
    p.setBrush(QColor(0xE0, 0x3D, 0x3B));
    p.drawEllipse(xCenter, 7.5, 7.5);

    p.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(xCenter.x() - 2.6, xCenter.y() - 2.6),
               QPointF(xCenter.x() + 2.6, xCenter.y() + 2.6));
    p.drawLine(QPointF(xCenter.x() + 2.6, xCenter.y() - 2.6),
               QPointF(xCenter.x() - 2.6, xCenter.y() + 2.6));
}

ModalCardWidget::ModalCardWidget(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("tabCloseConfirmCard"));
    setMinimumWidth(368);
    setMaximumWidth(428);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void ModalCardWidget::setDangerMode(bool closingWindow) {
    if (m_closingWindow != closingWindow) {
        m_closingWindow = closingWindow;
        update();
    }
}

void ModalCardWidget::setRevealProgress(qreal progress) {
    m_revealProgress = std::clamp(progress, 0.0, 1.0);
    update();
}

void ModalCardWidget::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    constexpr qreal radius = 16.0;

    QPainterPath clipPath;
    clipPath.addRoundedRect(r, radius, radius);

    p.save();
    p.setClipPath(clipPath);

    // Rich obsidian-Ollie glassmorphic surface gradient
    QLinearGradient bgGrad(r.topLeft(), r.bottomLeft());
    bgGrad.setColorAt(0.0, QColor(0x2D, 0x2B, 0x35, 248));
    bgGrad.setColorAt(0.45, QColor(0x24, 0x23, 0x2A, 250));
    bgGrad.setColorAt(1.0, QColor(0x1D, 0x1C, 0x22, 252));
    p.fillRect(r, bgGrad);

    // Ambient warm Solar Forge glow behind the top emblem
    QRadialGradient topGlow(QPointF(r.center().x(), r.top() + 26.0), r.width() * 0.56);
    QColor glowCol = m_closingWindow
                         ? QColor(GhosttyUnionTheme::kRedOrangeHex)
                         : QColor(GhosttyUnionTheme::kAmberHex);
    glowCol.setAlpha(static_cast<int>((m_closingWindow ? 42.0 : 32.0) * (0.4 + 0.6 * m_revealProgress)));
    topGlow.setColorAt(0.0, glowCol);
    topGlow.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.fillRect(r, topGlow);

    // Luminous 3px Solar Forge top accent ribbon
    QLinearGradient topBar(r.topLeft(), r.topRight());
    if (m_closingWindow) {
        topBar.setColorAt(0.0, QColor(GhosttyUnionTheme::kAmberHex));
        topBar.setColorAt(0.5, QColor(GhosttyUnionTheme::kRedOrangeHex));
        topBar.setColorAt(1.0, QColor(0xFF, 0x2A, 0x55));
    } else {
        topBar.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
        topBar.setColorAt(0.55, QColor(GhosttyUnionTheme::kAmberHex));
        topBar.setColorAt(1.0, QColor(GhosttyUnionTheme::kRedOrangeHex));
    }
    p.fillRect(QRectF(r.left(), r.top(), r.width(), 3.0), topBar);
    p.restore();

    // Crisp glassmorphic rim highlight border
    QLinearGradient borderGrad(r.topLeft(), r.bottomLeft());
    borderGrad.setColorAt(0.0, QColor(255, 255, 255, 46));
    borderGrad.setColorAt(0.45, QColor(255, 255, 255, 20));
    borderGrad.setColorAt(1.0, QColor(255, 255, 255, 12));
    p.setPen(QPen(borderGrad, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(clipPath);
}

ModalRenameBadge::ModalRenameBadge(QWidget *parent)
    : QWidget(parent) {
    setFixedSize(56, 56);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void ModalRenameBadge::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPointF center(width() * 0.5, height() * 0.5);
    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor amber(GhosttyUnionTheme::kAmberHex);

    QRadialGradient halo(center, 27.0);
    halo.setColorAt(0.0, QColor(255, 211, 0, 72));
    halo.setColorAt(0.68, QColor(255, 152, 0, 22));
    halo.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawEllipse(center, 27.0, 27.0);

    const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
    QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
    fillGrad.setColorAt(0.0, QColor(0x3B, 0x32, 0x22, 238));
    fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x27, 245));

    QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
    ringGrad.setColorAt(0.0, gold);
    ringGrad.setColorAt(1.0, amber);

    p.setBrush(fillGrad);
    p.setPen(QPen(ringGrad, 1.4));
    p.drawEllipse(medallion);

    // Crisp vector pencil glyph inside medallion
    QPainterPath penBody;
    penBody.moveTo(center.x() - 7.5, center.y() + 7.5);
    penBody.lineTo(center.x() - 3.2, center.y() + 6.4);
    penBody.lineTo(center.x() + 7.2, center.y() - 4.0);
    penBody.lineTo(center.x() + 4.0, center.y() - 7.2);
    penBody.lineTo(center.x() - 6.4, center.y() + 3.2);
    penBody.closeSubpath();

    p.setPen(QPen(gold, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor(255, 211, 0, 38));
    p.drawPath(penBody);
    p.drawLine(QPointF(center.x() + 1.8, center.y() - 5.0),
               QPointF(center.x() + 5.0, center.y() - 1.8));
}

ModalSessionBadge::ModalSessionBadge(QWidget *parent)
    : QWidget(parent) {
    setFixedSize(56, 56);
    setAttribute(Qt::WA_TransparentForMouseEvents);
}

void ModalSessionBadge::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QPointF center(width() * 0.5, height() * 0.5);
    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor amber(GhosttyUnionTheme::kAmberHex);

    QRadialGradient halo(center, 27.0);
    halo.setColorAt(0.0, QColor(255, 211, 0, 72));
    halo.setColorAt(0.68, QColor(255, 152, 0, 22));
    halo.setColorAt(1.0, QColor(0, 0, 0, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(halo);
    p.drawEllipse(center, 27.0, 27.0);

    const QRectF medallion(center.x() - 21.0, center.y() - 21.0, 42.0, 42.0);
    QLinearGradient fillGrad(medallion.topLeft(), medallion.bottomRight());
    fillGrad.setColorAt(0.0, QColor(0x3B, 0x32, 0x22, 238));
    fillGrad.setColorAt(1.0, QColor(0x21, 0x1F, 0x27, 245));

    QLinearGradient ringGrad(medallion.topLeft(), medallion.bottomRight());
    ringGrad.setColorAt(0.0, gold);
    ringGrad.setColorAt(1.0, amber);

    p.setBrush(fillGrad);
    p.setPen(QPen(ringGrad, 1.4));
    p.drawEllipse(medallion);

    // Crisp vector split-pane layout glyph inside medallion
    const QRectF frame(center.x() - 8.5, center.y() - 7.5, 17.0, 15.0);
    p.setPen(QPen(gold, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor(255, 211, 0, 28));
    p.drawRoundedRect(frame, 2.5, 2.5);
    // Vertical split divider + horizontal sub-split divider
    p.drawLine(QPointF(center.x() - 0.5, frame.top() + 1.0),
               QPointF(center.x() - 0.5, frame.bottom() - 1.0));
    p.drawLine(QPointF(center.x() - 0.5, center.y() + 0.5),
               QPointF(frame.right() - 1.0, center.y() + 0.5));
}

MainWindow::TabCloseModalOverlay::TabCloseModalOverlay(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("tabCloseConfirmModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(24, 24, 24, 24);
    outerLayout->addStretch(1);

    auto *centerRow = new QHBoxLayout();
    centerRow->addStretch(1);

    m_card = new ModalCardWidget(this);
    m_card->setStyleSheet(QStringLiteral(
        "QLabel#tabCloseModalTitle {"
        "  color: #F6F5FA;"
        "  font-size: 16px;"
        "  font-weight: 700;"
        "  background: transparent;"
        "}"
        "QFrame#tabCloseTargetPill {"
        "  background-color: rgba(20, 19, 25, 215);"
        "  border: 1px solid rgba(255, 255, 255, 24);"
        "  border-radius: 9px;"
        "}"
        "QLabel#tabCloseTargetDot {"
        "  color: %2;"
        "  font-size: 10px;"
        "  background: transparent;"
        "}"
        "QLabel#tabCloseModalTarget {"
        "  color: %2;"
        "  font-size: 12.5px;"
        "  font-weight: 600;"
        "  background: transparent;"
        "}"
        "QLabel#tabClosePaneBadge {"
        "  background-color: rgba(255, 211, 0, 34);"
        "  color: %1;"
        "  border: 1px solid rgba(255, 211, 0, 90);"
        "  border-radius: 6px;"
        "  padding: 1px 6px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"
        "QLabel#tabCloseModalBody {"
        "  color: #A9ACC0;"
        "  font-size: 12.5px;"
        "  background: transparent;"
        "}"
        "QLabel#tabCloseKeyHint {"
        "  color: #787B90;"
        "  font-size: 11px;"
        "  background: transparent;"
        "}"
        "QPushButton#tabCloseCancelButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
        "  color: #F0EFF6;"
        "  border: 1px solid rgba(255, 255, 255, 32);"
        "  border-radius: 10px;"
        "  padding: 8px 18px;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "  min-height: 22px;"
        "}"
        "QPushButton#tabCloseCancelButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
        "  border: 1px solid rgba(255, 255, 255, 48);"
        "}"
        "QPushButton#tabCloseCancelButton:pressed {"
        "  background-color: #2A2932;"
        "}"
        "QPushButton#tabCloseCancelButton:focus {"
        "  border: 2px solid %1;"
        "}"
        "QPushButton#tabCloseConfirmButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #E3443C, stop:1 #B6262C);"
        "  color: #FFFFFF;"
        "  border: 1px solid rgba(255, 138, 128, 110);"
        "  border-radius: 10px;"
        "  padding: 8px 18px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  min-height: 22px;"
        "}"
        "QPushButton#tabCloseConfirmButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F35249, stop:1 #CA2E34);"
        "  border: 1px solid rgba(255, 168, 160, 150);"
        "}"
        "QPushButton#tabCloseConfirmButton:pressed {"
        "  background-color: #9A2025;"
        "}"
        "QPushButton#tabCloseConfirmButton:focus {"
        "  border: 2px solid %1;"
        "}"
    )
        .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
             QString::fromLatin1(GhosttyUnionTheme::kCyanHex)));

    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(46.0);
    shadow->setOffset(0.0, 14.0);
    shadow->setColor(QColor(0, 0, 0, 195));
    m_card->setGraphicsEffect(shadow);

    auto *cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(24, 24, 24, 18);
    cardLayout->setSpacing(10);

    auto *badgeRow = new QHBoxLayout();
    badgeRow->addStretch(1);
    m_badge = new ModalEmblemBadge(m_card);
    badgeRow->addWidget(m_badge);
    badgeRow->addStretch(1);
    cardLayout->addLayout(badgeRow);

    m_titleLabel = new QLabel(QStringLiteral("Close Tab?"), m_card);
    m_titleLabel->setObjectName(QStringLiteral("tabCloseModalTitle"));
    m_titleLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(m_titleLabel);

    auto *pillWrap = new QHBoxLayout();
    pillWrap->addStretch(1);
    auto *targetPill = new QFrame(m_card);
    targetPill->setObjectName(QStringLiteral("tabCloseTargetPill"));
    auto *pillLayout = new QHBoxLayout(targetPill);
    pillLayout->setContentsMargins(10, 5, 10, 5);
    pillLayout->setSpacing(7);

    auto *targetDot = new QLabel(QStringLiteral("●"), targetPill);
    targetDot->setObjectName(QStringLiteral("tabCloseTargetDot"));
    pillLayout->addWidget(targetDot);

    m_targetLabel = new QLabel(targetPill);
    m_targetLabel->setObjectName(QStringLiteral("tabCloseModalTarget"));
    pillLayout->addWidget(m_targetLabel);

    m_paneBadge = new QLabel(targetPill);
    m_paneBadge->setObjectName(QStringLiteral("tabClosePaneBadge"));
    m_paneBadge->hide();
    pillLayout->addWidget(m_paneBadge);

    pillWrap->addWidget(targetPill);
    pillWrap->addStretch(1);
    cardLayout->addLayout(pillWrap);

    m_bodyLabel = new QLabel(m_card);
    m_bodyLabel->setObjectName(QStringLiteral("tabCloseModalBody"));
    m_bodyLabel->setAlignment(Qt::AlignHCenter);
    m_bodyLabel->setWordWrap(true);
    cardLayout->addWidget(m_bodyLabel);

    cardLayout->addSpacing(8);

    auto *btnRow = new QHBoxLayout();
    btnRow->setSpacing(12);

    m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
    m_cancelBtn->setObjectName(QStringLiteral("tabCloseCancelButton"));
    m_cancelBtn->setAutoDefault(false);
    m_cancelBtn->setDefault(false);
    m_cancelBtn->setCursor(Qt::PointingHandCursor);
    m_cancelBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    m_closeBtn = new QPushButton(QStringLiteral("Close Tab"), m_card);
    m_closeBtn->setObjectName(QStringLiteral("tabCloseConfirmButton"));
    m_closeBtn->setAutoDefault(false);
    m_closeBtn->setDefault(false);
    m_closeBtn->setCursor(Qt::PointingHandCursor);
    m_closeBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
    connect(m_closeBtn, &QPushButton::clicked, this, [this]() { triggerConfirm(); });

    btnRow->addWidget(m_cancelBtn, 1);
    btnRow->addWidget(m_closeBtn, 1);
    cardLayout->addLayout(btnRow);

    cardLayout->addSpacing(2);
    auto *hintLabel = new QLabel(QStringLiteral("Esc  Cancel   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
    hintLabel->setObjectName(QStringLiteral("tabCloseKeyHint"));
    hintLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(hintLabel);

    centerRow->addWidget(m_card);
    centerRow->addStretch(1);
    outerLayout->addLayout(centerRow);
    outerLayout->addStretch(1);

    m_revealAnim = new QVariantAnimation(this);
    m_revealAnim->setDuration(140);
    m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_revealProgress = v.toReal();
        if (m_card) {
            m_card->setRevealProgress(m_revealProgress);
        }
        update();
    });
}

void MainWindow::TabCloseModalOverlay::present(const QString &tabTitle,
             int paneCount,
             bool isLastTab,
             std::function<void()> onConfirm,
             std::function<void()> onCancel) {
    m_onConfirm = std::move(onConfirm);
    m_onCancel = std::move(onCancel);
    m_tabTitle = tabTitle.trimmed().isEmpty() ? QStringLiteral("zsh") : tabTitle.trimmed();
    m_paneCount = std::max(1, paneCount);
    m_isLastTab = isLastTab;

    applyCopyAndAccent();

    m_frostedBackdrop = {};
    if (QWidget *pw = parentWidget()) {
        setGeometry(pw->rect());
        m_frostedBackdrop = createFrostedBackdrop(pw->grab());
    }

    m_revealProgress = 0.0;
    if (m_card) {
        m_card->setRevealProgress(0.0);
    }
    raise();
    show();
    m_cancelBtn->setFocus(Qt::PopupFocusReason);

    m_revealAnim->stop();
    m_revealAnim->setStartValue(0.0);
    m_revealAnim->setEndValue(1.0);
    m_revealAnim->start();
    update();
}

void MainWindow::TabCloseModalOverlay::setLastTabState(bool isLastTab) {
    if (m_isLastTab != isLastTab) {
        m_isLastTab = isLastTab;
        applyCopyAndAccent();
        update();
    }
}

void MainWindow::TabCloseModalOverlay::dismiss() {
    m_revealAnim->stop();
    m_frostedBackdrop = {};
    m_onConfirm = nullptr;
    m_onCancel = nullptr;
    hide();
}

void MainWindow::TabCloseModalOverlay::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

    if (!m_frostedBackdrop.isNull()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setOpacity(0.92 * t);
        p.drawPixmap(rect(), m_frostedBackdrop);
        p.restore();
    }

    // Radial vignette scrim over the frosted glass
    const QPointF center(width() * 0.5, height() * 0.5);
    const qreal rad = std::max(width(), height()) * 0.72;
    QRadialGradient scrim(center, std::max(1.0, rad));
    scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
    scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
    p.fillRect(rect(), scrim);
}

void MainWindow::TabCloseModalOverlay::mousePressEvent(QMouseEvent *event)  {
    if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
        triggerCancel();
    }
    event->accept();
}

void MainWindow::TabCloseModalOverlay::mouseReleaseEvent(QMouseEvent *event)  {
    event->accept();
}

void MainWindow::TabCloseModalOverlay::mouseMoveEvent(QMouseEvent *event)  {
    event->accept();
}

void MainWindow::TabCloseModalOverlay::wheelEvent(QWheelEvent *event)  {
    event->accept();
}

bool MainWindow::TabCloseModalOverlay::focusNextPrevChild(bool /*next*/)  {
    if (m_cancelBtn && m_closeBtn) {
        if (m_cancelBtn->hasFocus()) {
            m_closeBtn->setFocus(Qt::TabFocusReason);
        } else {
            m_cancelBtn->setFocus(Qt::TabFocusReason);
        }
        return true;
    }
    return false;
}

void MainWindow::TabCloseModalOverlay::keyPressEvent(QKeyEvent *event)  {
    if (event->key() == Qt::Key_Escape) {
        triggerCancel();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left && m_cancelBtn) {
        m_cancelBtn->setFocus(Qt::OtherFocusReason);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Right && m_closeBtn) {
        m_closeBtn->setFocus(Qt::OtherFocusReason);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_closeBtn && m_closeBtn->hasFocus()) {
            triggerConfirm();
        } else {
            triggerCancel();
        }
        event->accept();
        return;
    }
    event->accept();
}

void MainWindow::TabCloseModalOverlay::applyCopyAndAccent() {
    if (m_card) {
        m_card->setDangerMode(m_isLastTab);
    }
    if (m_badge) {
        m_badge->setDangerMode(m_isLastTab);
    }

    const QFontMetrics fm(m_targetLabel->font());
    const QString elided = fm.elidedText(m_tabTitle, Qt::ElideMiddle, 240);
    m_targetLabel->setText(elided);
    m_targetLabel->setToolTip(m_tabTitle);

    if (m_paneCount > 1) {
        m_paneBadge->setText(QStringLiteral("%1 panes").arg(m_paneCount));
        m_paneBadge->show();
    } else {
        m_paneBadge->hide();
    }

    if (m_isLastTab) {
        m_closeBtn->setText(QStringLiteral("Close Window"));
        if (m_paneCount > 1) {
            m_titleLabel->setText(QStringLiteral("Close Window with %1 Panes?").arg(m_paneCount));
            m_bodyLabel->setText(
                QStringLiteral("This is the last open tab. Closing it will exit ghostty-union and terminate all %1 split panes.")
                    .arg(m_paneCount));
        } else {
            m_titleLabel->setText(QStringLiteral("Close Window?"));
            m_bodyLabel->setText(
                QStringLiteral("This is the last open tab. Closing it will exit ghostty-union and terminate any running process."));
        }
    } else {
        m_closeBtn->setText(QStringLiteral("Close Tab"));
        if (m_paneCount > 1) {
            m_titleLabel->setText(QStringLiteral("Close Tab with %1 Panes?").arg(m_paneCount));
            m_bodyLabel->setText(
                QStringLiteral("Running processes in all %1 split panes of this tab will be terminated.")
                    .arg(m_paneCount));
        } else {
            m_titleLabel->setText(QStringLiteral("Close Tab?"));
            m_bodyLabel->setText(
                QStringLiteral("Any running process in this tab will be terminated."));
        }
    }
}

void MainWindow::TabCloseModalOverlay::triggerConfirm() {
    auto cb = std::move(m_onConfirm);
    dismiss();
    if (cb) {
        cb();
    }
}

void MainWindow::TabCloseModalOverlay::triggerCancel() {
    auto cb = std::move(m_onCancel);
    dismiss();
    if (cb) {
        cb();
    }
}

MainWindow::TabRenameModalOverlay::TabRenameModalOverlay(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("tabRenameModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(24, 24, 24, 24);
    outerLayout->addStretch(1);

    auto *centerRow = new QHBoxLayout();
    centerRow->addStretch(1);

    m_card = new ModalCardWidget(this);
    m_card->setObjectName(QStringLiteral("tabRenameCard"));
    m_card->setStyleSheet(QStringLiteral(
        "QLabel#tabRenameTitle {"
        "  color: #F6F5FA;"
        "  font-size: 16px;"
        "  font-weight: 700;"
        "  background: transparent;"
        "}"
        "QLabel#tabRenameHint {"
        "  color: #A9ACC0;"
        "  font-size: 12px;"
        "  background: transparent;"
        "}"
        "QLineEdit#tabRenameInput {"
        "  background-color: rgba(18, 17, 23, 235);"
        "  color: #F4F3FA;"
        "  border: 1px solid rgba(255, 255, 255, 36);"
        "  border-radius: 10px;"
        "  padding: 9px 12px;"
        "  font-size: 13.5px;"
        "  selection-background-color: rgba(255, 211, 0, 120);"
        "  selection-color: #FFFFFF;"
        "}"
        "QLineEdit#tabRenameInput:focus {"
        "  border: 2px solid %1;"
        "}"
        "QLabel#tabRenameKeyHint {"
        "  color: #787B90;"
        "  font-size: 11px;"
        "  background: transparent;"
        "}"
        "QPushButton#tabRenameCancelButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
        "  color: #F0EFF6;"
        "  border: 1px solid rgba(255, 255, 255, 32);"
        "  border-radius: 10px;"
        "  padding: 8px 16px;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "  min-height: 22px;"
        "}"
        "QPushButton#tabRenameCancelButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
        "}"
        "QPushButton#tabRenameCancelButton:focus {"
        "  border: 2px solid %1;"
        "}"
        "QPushButton#tabRenameResetButton {"
        "  background: rgba(137, 221, 247, 24);"
        "  color: %3;"
        "  border: 1px solid rgba(137, 221, 247, 85);"
        "  border-radius: 10px;"
        "  padding: 8px 14px;"
        "  font-size: 12.5px;"
        "  font-weight: 600;"
        "  min-height: 22px;"
        "}"
        "QPushButton#tabRenameResetButton:hover {"
        "  background: rgba(137, 221, 247, 42);"
        "}"
        "QPushButton#tabRenameResetButton:focus {"
        "  border: 2px solid %1;"
        "}"
        "QPushButton#tabRenameSaveButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2);"
        "  color: #19181D;"
        "  border: 1px solid rgba(255, 232, 110, 170);"
        "  border-radius: 10px;"
        "  padding: 8px 18px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  min-height: 22px;"
        "}"
        "QPushButton#tabRenameSaveButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #FFE047, stop:1 #FFA929);"
        "}"
        "QPushButton#tabRenameSaveButton:focus {"
        "  border: 2px solid #FFFFFF;"
        "}"
    )
        .arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex),
             QString::fromLatin1(GhosttyUnionTheme::kAmberHex),
             QString::fromLatin1(GhosttyUnionTheme::kCyanHex)));

    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(46.0);
    shadow->setOffset(0.0, 14.0);
    shadow->setColor(QColor(0, 0, 0, 195));
    m_card->setGraphicsEffect(shadow);

    auto *cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(24, 24, 24, 18);
    cardLayout->setSpacing(10);

    auto *badgeRow = new QHBoxLayout();
    badgeRow->addStretch(1);
    badgeRow->addWidget(new ModalRenameBadge(m_card));
    badgeRow->addStretch(1);
    cardLayout->addLayout(badgeRow);

    auto *titleLbl = new QLabel(QStringLiteral("Rename Tab"), m_card);
    titleLbl->setObjectName(QStringLiteral("tabRenameTitle"));
    titleLbl->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(titleLbl);

    auto *hintLbl = new QLabel(QStringLiteral("Set a custom label, or leave blank to follow the shell title."), m_card);
    hintLbl->setObjectName(QStringLiteral("tabRenameHint"));
    hintLbl->setAlignment(Qt::AlignHCenter);
    hintLbl->setWordWrap(true);
    cardLayout->addWidget(hintLbl);

    m_input = new QLineEdit(m_card);
    m_input->setObjectName(QStringLiteral("tabRenameInput"));
    m_input->setPlaceholderText(QStringLiteral("Automatic shell title…"));
    m_input->setClearButtonEnabled(true);
    m_input->setMaxLength(120);
    connect(m_input, &QLineEdit::returnPressed, this, [this]() { triggerSave(m_input->text()); });
    cardLayout->addWidget(m_input);

    cardLayout->addSpacing(6);

    auto *btnRow = new QHBoxLayout();
    btnRow->setSpacing(10);

    m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
    m_cancelBtn->setObjectName(QStringLiteral("tabRenameCancelButton"));
    m_cancelBtn->setAutoDefault(false);
    m_cancelBtn->setDefault(false);
    m_cancelBtn->setCursor(Qt::PointingHandCursor);

    m_resetBtn = new QPushButton(QStringLiteral("Reset"), m_card);
    m_resetBtn->setObjectName(QStringLiteral("tabRenameResetButton"));
    m_resetBtn->setAutoDefault(false);
    m_resetBtn->setDefault(false);
    m_resetBtn->setCursor(Qt::PointingHandCursor);

    m_saveBtn = new QPushButton(QStringLiteral("Save Name"), m_card);
    m_saveBtn->setObjectName(QStringLiteral("tabRenameSaveButton"));
    m_saveBtn->setAutoDefault(false);
    m_saveBtn->setDefault(false);
    m_saveBtn->setCursor(Qt::PointingHandCursor);

    connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
    connect(m_resetBtn, &QPushButton::clicked, this, [this]() { triggerSave(QString()); });
    connect(m_saveBtn, &QPushButton::clicked, this, [this]() { triggerSave(m_input->text()); });

    btnRow->addWidget(m_cancelBtn, 1);
    btnRow->addWidget(m_resetBtn);
    btnRow->addWidget(m_saveBtn, 1);
    cardLayout->addLayout(btnRow);

    cardLayout->addSpacing(2);
    auto *keyHint = new QLabel(QStringLiteral("Enter  Save   ·   Esc  Cancel"), m_card);
    keyHint->setObjectName(QStringLiteral("tabRenameKeyHint"));
    keyHint->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(keyHint);

    centerRow->addWidget(m_card);
    centerRow->addStretch(1);
    outerLayout->addLayout(centerRow);
    outerLayout->addStretch(1);

    m_revealAnim = new QVariantAnimation(this);
    m_revealAnim->setDuration(140);
    m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_revealProgress = v.toReal();
        if (m_card) {
            m_card->setRevealProgress(m_revealProgress);
        }
        update();
    });
}

void MainWindow::TabRenameModalOverlay::present(const QString &currentTitle,
             bool hasCustomTitle,
             std::function<void(const QString &)> onSave,
             std::function<void()> onCancel) {
    m_onSave = std::move(onSave);
    m_onCancel = std::move(onCancel);

    m_input->setText(currentTitle);
    m_resetBtn->setVisible(hasCustomTitle);

    m_frostedBackdrop = {};
    if (QWidget *pw = parentWidget()) {
        setGeometry(pw->rect());
        m_frostedBackdrop = createFrostedBackdrop(pw->grab());
    }

    m_revealProgress = 0.0;
    if (m_card) {
        m_card->setRevealProgress(0.0);
    }
    raise();
    show();
    m_input->setFocus(Qt::PopupFocusReason);
    m_input->selectAll();

    m_revealAnim->stop();
    m_revealAnim->setStartValue(0.0);
    m_revealAnim->setEndValue(1.0);
    m_revealAnim->start();
    update();
}

void MainWindow::TabRenameModalOverlay::dismiss() {
    m_revealAnim->stop();
    m_frostedBackdrop = {};
    m_onSave = nullptr;
    m_onCancel = nullptr;
    hide();
}

void MainWindow::TabRenameModalOverlay::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);
    if (!m_frostedBackdrop.isNull()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setOpacity(0.92 * t);
        p.drawPixmap(rect(), m_frostedBackdrop);
        p.restore();
    }
    const QPointF center(width() * 0.5, height() * 0.5);
    const qreal rad = std::max(width(), height()) * 0.72;
    QRadialGradient scrim(center, std::max(1.0, rad));
    scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(150.0 * t)));
    scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(218.0 * t)));
    p.fillRect(rect(), scrim);
}

void MainWindow::TabRenameModalOverlay::mousePressEvent(QMouseEvent *event)  {
    if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
        triggerCancel();
    }
    event->accept();
}

void MainWindow::TabRenameModalOverlay::mouseReleaseEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::TabRenameModalOverlay::mouseMoveEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::TabRenameModalOverlay::wheelEvent(QWheelEvent *event)  { event->accept(); }

bool MainWindow::TabRenameModalOverlay::focusNextPrevChild(bool next)  {
    QList<QWidget *> ring{m_input, m_cancelBtn};
    if (m_resetBtn && m_resetBtn->isVisible()) {
        ring.append(m_resetBtn);
    }
    ring.append(m_saveBtn);
    int cur = -1;
    for (int i = 0; i < ring.size(); ++i) {
        if (ring[i] && ring[i]->hasFocus()) {
            cur = i;
            break;
        }
    }
    const int step = next ? 1 : -1;
    const int target = (cur < 0) ? 0 : (cur + step + ring.size()) % ring.size();
    if (ring[target]) {
        ring[target]->setFocus(Qt::TabFocusReason);
        return true;
    }
    return false;
}

void MainWindow::TabRenameModalOverlay::keyPressEvent(QKeyEvent *event)  {
    if (event->key() == Qt::Key_Escape) {
        triggerCancel();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_cancelBtn && m_cancelBtn->hasFocus()) {
            triggerCancel();
        } else if (m_resetBtn && m_resetBtn->isVisible() && m_resetBtn->hasFocus()) {
            triggerSave(QString());
        } else {
            triggerSave(m_input->text());
        }
        event->accept();
        return;
    }
    event->accept();
}

void MainWindow::TabRenameModalOverlay::triggerSave(const QString &name) {
    auto cb = std::move(m_onSave);
    dismiss();
    if (cb) {
        cb(name);
    }
}

void MainWindow::TabRenameModalOverlay::triggerCancel() {
    auto cb = std::move(m_onCancel);
    dismiss();
    if (cb) {
        cb();
    }
}

MainWindow::SessionSaveModalOverlay::SessionSaveModalOverlay(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("sessionSaveModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(24, 24, 24, 24);
    outerLayout->addStretch(1);

    auto *centerRow = new QHBoxLayout();
    centerRow->addStretch(1);

    m_card = new ModalCardWidget(this);
    m_card->setObjectName(QStringLiteral("sessionSaveCard"));
    m_card->setFixedWidth(452);
    m_card->setDangerMode(false);
    m_card->setStyleSheet(QStringLiteral(
        "QLabel#sessionSaveTitle {"
        "  color: #F6F7FB;"
        "  font-size: 16.5px;"
        "  font-weight: 700;"
        "  background: transparent;"
        "}"
        "QFrame#sessionSaveSummaryPill {"
        "  background-color: rgba(255, 255, 255, 12);"
        "  border: 1px solid rgba(255, 255, 255, 22);"
        "  border-radius: 10px;"
        "}"
        "QLabel#sessionSaveSummaryDot {"
        "  color: %1;"
        "  font-size: 9px;"
        "  background: transparent;"
        "}"
        "QLabel#sessionSaveSummaryText {"
        "  color: #E7E9F4;"
        "  font-size: 12.5px;"
        "  font-weight: 600;"
        "  background: transparent;"
        "}"
        "QLabel#sessionSaveBody {"
        "  color: #A9ACC0;"
        "  font-size: 12.5px;"
        "  background: transparent;"
        "}"
        "QLabel#sessionSaveKeyHint {"
        "  color: #787B90;"
        "  font-size: 11px;"
        "  background: transparent;"
        "}"
        "QPushButton#sessionSaveCancelButton, QPushButton#sessionSaveSkipButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
        "  color: #F0EFF6;"
        "  border: 1px solid rgba(255, 255, 255, 32);"
        "  border-radius: 10px;"
        "  padding: 8px 14px;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "  min-height: 22px;"
        "}"
        "QPushButton#sessionSaveCancelButton:hover, QPushButton#sessionSaveSkipButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
        "  border: 1px solid rgba(255, 255, 255, 48);"
        "}"
        "QPushButton#sessionSaveCancelButton:pressed, QPushButton#sessionSaveSkipButton:pressed {"
        "  background-color: #2A2932;"
        "}"
        "QPushButton#sessionSaveCancelButton:focus, QPushButton#sessionSaveSkipButton:focus {"
        "  border: 2px solid %1;"
        "}"
        "QPushButton#sessionSaveConfirmButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F3B321, stop:1 #D97917);"
        "  color: #17161B;"
        "  border: 1px solid rgba(255, 230, 140, 145);"
        "  border-radius: 10px;"
        "  padding: 8px 14px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  min-height: 22px;"
        "}"
        "QPushButton#sessionSaveConfirmButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FFC63B, stop:1 #E88721);"
        "  border: 1px solid rgba(255, 240, 175, 190);"
        "}"
        "QPushButton#sessionSaveConfirmButton:pressed {"
        "  background-color: #C36912;"
        "}"
        "QPushButton#sessionSaveConfirmButton:focus {"
        "  border: 2px solid #FFFFFF;"
        "}"
    ).arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(46.0);
    shadow->setOffset(0.0, 14.0);
    shadow->setColor(QColor(0, 0, 0, 195));
    m_card->setGraphicsEffect(shadow);

    auto *cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(24, 24, 24, 18);
    cardLayout->setSpacing(10);

    auto *badgeRow = new QHBoxLayout();
    badgeRow->addStretch(1);
    badgeRow->addWidget(new ModalSessionBadge(m_card));
    badgeRow->addStretch(1);
    cardLayout->addLayout(badgeRow);

    m_titleLabel = new QLabel(QStringLiteral("Save Layout Before Closing?"), m_card);
    m_titleLabel->setObjectName(QStringLiteral("sessionSaveTitle"));
    m_titleLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(m_titleLabel);

    auto *pillWrap = new QHBoxLayout();
    pillWrap->addStretch(1);
    auto *summaryPill = new QFrame(m_card);
    summaryPill->setObjectName(QStringLiteral("sessionSaveSummaryPill"));
    auto *pillLayout = new QHBoxLayout(summaryPill);
    pillLayout->setContentsMargins(10, 5, 10, 5);
    pillLayout->setSpacing(7);

    auto *summaryDot = new QLabel(QStringLiteral("●"), summaryPill);
    summaryDot->setObjectName(QStringLiteral("sessionSaveSummaryDot"));
    pillLayout->addWidget(summaryDot);

    m_summaryLabel = new QLabel(summaryPill);
    m_summaryLabel->setObjectName(QStringLiteral("sessionSaveSummaryText"));
    pillLayout->addWidget(m_summaryLabel);

    pillWrap->addWidget(summaryPill);
    pillWrap->addStretch(1);
    cardLayout->addLayout(pillWrap);

    m_bodyLabel = new QLabel(m_card);
    m_bodyLabel->setObjectName(QStringLiteral("sessionSaveBody"));
    m_bodyLabel->setAlignment(Qt::AlignHCenter);
    m_bodyLabel->setWordWrap(true);
    cardLayout->addWidget(m_bodyLabel);

    cardLayout->addSpacing(8);

    auto *btnRow = new QHBoxLayout();
    btnRow->setSpacing(10);

    m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), m_card);
    m_cancelBtn->setObjectName(QStringLiteral("sessionSaveCancelButton"));
    m_cancelBtn->setAutoDefault(false);
    m_cancelBtn->setDefault(false);
    m_cancelBtn->setCursor(Qt::PointingHandCursor);

    m_skipBtn = new QPushButton(QStringLiteral("Don't Save"), m_card);
    m_skipBtn->setObjectName(QStringLiteral("sessionSaveSkipButton"));
    m_skipBtn->setAutoDefault(false);
    m_skipBtn->setDefault(false);
    m_skipBtn->setCursor(Qt::PointingHandCursor);

    m_saveBtn = new QPushButton(QStringLiteral("Save && Close"), m_card);
    m_saveBtn->setObjectName(QStringLiteral("sessionSaveConfirmButton"));
    m_saveBtn->setAutoDefault(false);
    m_saveBtn->setDefault(false);
    m_saveBtn->setCursor(Qt::PointingHandCursor);

    connect(m_cancelBtn, &QPushButton::clicked, this, [this]() { triggerCancel(); });
    connect(m_skipBtn, &QPushButton::clicked, this, [this]() { triggerSkip(); });
    connect(m_saveBtn, &QPushButton::clicked, this, [this]() { triggerSave(); });

    btnRow->addWidget(m_cancelBtn, 1);
    btnRow->addWidget(m_skipBtn, 1);
    btnRow->addWidget(m_saveBtn, 1);
    cardLayout->addLayout(btnRow);

    cardLayout->addSpacing(2);
    auto *hintLabel = new QLabel(QStringLiteral("Esc  Cancel   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
    hintLabel->setObjectName(QStringLiteral("sessionSaveKeyHint"));
    hintLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(hintLabel);

    centerRow->addWidget(m_card);
    centerRow->addStretch(1);
    outerLayout->addLayout(centerRow);
    outerLayout->addStretch(1);

    m_revealAnim = new QVariantAnimation(this);
    m_revealAnim->setDuration(140);
    m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_revealProgress = v.toReal();
        if (m_card) {
            m_card->setRevealProgress(m_revealProgress);
        }
        update();
    });
}

void MainWindow::SessionSaveModalOverlay::present(int openWindowCount,
             int totalTabs,
             int totalPanes,
             bool multiWindowAlreadySaved,
             std::function<void()> onSave,
             std::function<void()> onSkip,
             std::function<void()> onCancel) {
    m_onSave = std::move(onSave);
    m_onSkip = std::move(onSkip);
    m_onCancel = std::move(onCancel);

    const QString tabWord = (totalTabs == 1) ? QStringLiteral("tab") : QStringLiteral("tabs");
    const QString paneWord = (totalPanes == 1) ? QStringLiteral("pane") : QStringLiteral("panes");
    if (openWindowCount > 1) {
        m_summaryLabel->setText(QStringLiteral("%1 open windows · %2 %3 · %4 %5")
                                    .arg(openWindowCount)
                                    .arg(totalTabs)
                                    .arg(tabWord)
                                    .arg(totalPanes)
                                    .arg(paneWord));
        m_saveBtn->setText(QStringLiteral("Save All (%1)").arg(openWindowCount));
        if (multiWindowAlreadySaved) {
            m_bodyLabel->setText(QStringLiteral(
                "All open windows were already saved this session. Choose Don't Save to keep that layout, or Save All to update it."));
        } else {
            m_bodyLabel->setText(QStringLiteral(
                "Save all %1 open windows to reopen together next time, or close without saving to decide on the last window.")
                                     .arg(openWindowCount));
        }
    } else {
        m_summaryLabel->setText(QStringLiteral("%1 %2 · %3 %4")
                                    .arg(totalTabs)
                                    .arg(tabWord)
                                    .arg(totalPanes)
                                    .arg(paneWord));
        m_saveBtn->setText(QStringLiteral("Save && Close"));
        if (multiWindowAlreadySaved) {
            m_bodyLabel->setText(QStringLiteral(
                "A multi-window layout was already saved this session. Choose Don't Save to keep it, or Save & Close to replace it with just this window."));
        } else {
            m_bodyLabel->setText(QStringLiteral(
                "Save your tabs, split layout, and working directories so ghostty-union restores this layout next time."));
        }
    }

    m_frostedBackdrop = {};
    if (QWidget *pw = parentWidget()) {
        setGeometry(pw->rect());
        m_frostedBackdrop = createFrostedBackdrop(pw->grab());
    }

    m_revealProgress = 0.0;
    if (m_card) {
        m_card->setRevealProgress(0.0);
    }
    raise();
    show();
    if (multiWindowAlreadySaved) {
        m_skipBtn->setFocus(Qt::PopupFocusReason);
    } else {
        m_saveBtn->setFocus(Qt::PopupFocusReason);
    }

    m_revealAnim->stop();
    m_revealAnim->setStartValue(0.0);
    m_revealAnim->setEndValue(1.0);
    m_revealAnim->start();
    update();
}

void MainWindow::SessionSaveModalOverlay::dismiss() {
    m_revealAnim->stop();
    m_frostedBackdrop = {};
    m_onSave = nullptr;
    m_onSkip = nullptr;
    m_onCancel = nullptr;
    hide();
}

void MainWindow::SessionSaveModalOverlay::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

    if (!m_frostedBackdrop.isNull()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setOpacity(0.92 * t);
        p.drawPixmap(rect(), m_frostedBackdrop);
        p.restore();
    }

    const QPointF center(width() * 0.5, height() * 0.5);
    const qreal rad = std::max(width(), height()) * 0.72;
    QRadialGradient scrim(center, std::max(1.0, rad));
    scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
    scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
    p.fillRect(rect(), scrim);
}

void MainWindow::SessionSaveModalOverlay::mousePressEvent(QMouseEvent *event)  {
    if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
        triggerCancel();
    }
    event->accept();
}

void MainWindow::SessionSaveModalOverlay::mouseReleaseEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::SessionSaveModalOverlay::mouseMoveEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::SessionSaveModalOverlay::wheelEvent(QWheelEvent *event)  { event->accept(); }

bool MainWindow::SessionSaveModalOverlay::focusNextPrevChild(bool next)  {
    return stepFocus(next ? 1 : -1);
}

void MainWindow::SessionSaveModalOverlay::keyPressEvent(QKeyEvent *event)  {
    if (event->key() == Qt::Key_Escape) {
        triggerCancel();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left) {
        stepFocus(-1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Right) {
        stepFocus(1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_cancelBtn && m_cancelBtn->hasFocus()) {
            triggerCancel();
        } else if (m_skipBtn && m_skipBtn->hasFocus()) {
            triggerSkip();
        } else {
            triggerSave();
        }
        event->accept();
        return;
    }
    event->accept();
}

bool MainWindow::SessionSaveModalOverlay::stepFocus(int delta) {
    const QList<QPushButton *> ring = {m_cancelBtn, m_skipBtn, m_saveBtn};
    int cur = -1;
    for (int i = 0; i < ring.size(); ++i) {
        if (ring[i] && ring[i]->hasFocus()) {
            cur = i;
            break;
        }
    }
    const int target = (cur < 0) ? 0 : (cur + delta + ring.size()) % ring.size();
    if (ring[target]) {
        ring[target]->setFocus(Qt::TabFocusReason);
        return true;
    }
    return false;
}

void MainWindow::SessionSaveModalOverlay::triggerSave() {
    auto cb = std::move(m_onSave);
    dismiss();
    if (cb) {
        cb();
    }
}

void MainWindow::SessionSaveModalOverlay::triggerSkip() {
    auto cb = std::move(m_onSkip);
    dismiss();
    if (cb) {
        cb();
    }
}

void MainWindow::SessionSaveModalOverlay::triggerCancel() {
    auto cb = std::move(m_onCancel);
    dismiss();
    if (cb) {
        cb();
    }
}

MainWindow::UpdatePromptModalOverlay::UpdatePromptModalOverlay(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("updatePromptModal"));
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    hide();

    auto *outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(24, 24, 24, 24);
    outerLayout->addStretch(1);

    auto *centerRow = new QHBoxLayout();
    centerRow->addStretch(1);

    m_card = new ModalCardWidget(this);
    m_card->setObjectName(QStringLiteral("updatePromptCard"));
    m_card->setFixedWidth(492);
    m_card->setDangerMode(false);
    m_card->setStyleSheet(QStringLiteral(
        "QLabel#updatePromptTitle {"
        "  color: #F6F7FB;"
        "  font-size: 16.5px;"
        "  font-weight: 700;"
        "  background: transparent;"
        "}"
        "QFrame#updatePromptSummaryPill {"
        "  background-color: rgba(255, 255, 255, 12);"
        "  border: 1px solid rgba(255, 255, 255, 22);"
        "  border-radius: 10px;"
        "}"
        "QLabel#updatePromptSummaryDot {"
        "  color: %1;"
        "  font-size: 9px;"
        "  background: transparent;"
        "}"
        "QLabel#updatePromptSummaryText {"
        "  color: #E7E9F4;"
        "  font-size: 12.5px;"
        "  font-weight: 600;"
        "  background: transparent;"
        "}"
        "QLabel#updatePromptBody {"
        "  color: #A9ACC0;"
        "  font-size: 12.5px;"
        "  background: transparent;"
        "}"
        "QPlainTextEdit#updateLogOutput {"
        "  background-color: #131218;"
        "  color: #D7D9E4;"
        "  border: 1px solid rgba(255, 255, 255, 24);"
        "  border-radius: 8px;"
        "  font-family: monospace;"
        "  font-size: 11px;"
        "  padding: 6px;"
        "}"
        "QLabel#updatePromptKeyHint {"
        "  color: #787B90;"
        "  font-size: 11px;"
        "  background: transparent;"
        "}"
        "QPushButton#updateLaterButton, QPushButton#updateSkipButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #3A3945, stop:1 #2F2E38);"
        "  color: #F0EFF6;"
        "  border: 1px solid rgba(255, 255, 255, 32);"
        "  border-radius: 10px;"
        "  padding: 8px 14px;"
        "  font-size: 13px;"
        "  font-weight: 600;"
        "  min-height: 22px;"
        "}"
        "QPushButton#updateLaterButton:hover, QPushButton#updateSkipButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #464554, stop:1 #383743);"
        "  border: 1px solid rgba(255, 255, 255, 48);"
        "}"
        "QPushButton#updateLaterButton:pressed, QPushButton#updateSkipButton:pressed {"
        "  background-color: #2A2932;"
        "}"
        "QPushButton#updateLaterButton:focus, QPushButton#updateSkipButton:focus {"
        "  border: 2px solid %1;"
        "}"
        "QPushButton#updateLaterButton:disabled, QPushButton#updateSkipButton:disabled {"
        "  color: #6B6D7E;"
        "}"
        "QPushButton#updateConfirmButton {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #F3B321, stop:1 #D97917);"
        "  color: #17161B;"
        "  border: 1px solid rgba(255, 230, 140, 145);"
        "  border-radius: 10px;"
        "  padding: 8px 14px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "  min-height: 22px;"
        "}"
        "QPushButton#updateConfirmButton:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #FFC63B, stop:1 #E88721);"
        "  border: 1px solid rgba(255, 240, 175, 190);"
        "}"
        "QPushButton#updateConfirmButton:pressed {"
        "  background-color: #C36912;"
        "}"
        "QPushButton#updateConfirmButton:focus {"
        "  border: 2px solid #FFFFFF;"
        "}"
        "QPushButton#updateConfirmButton:disabled {"
        "  background: #6B5733;"
        "  color: #2B2A30;"
        "}"
    ).arg(QString::fromLatin1(GhosttyUnionTheme::kGoldHex)));

    auto *shadow = new QGraphicsDropShadowEffect(m_card);
    shadow->setBlurRadius(46.0);
    shadow->setOffset(0.0, 14.0);
    shadow->setColor(QColor(0, 0, 0, 195));
    m_card->setGraphicsEffect(shadow);

    auto *cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(24, 24, 24, 18);
    cardLayout->setSpacing(10);

    auto *badgeRow = new QHBoxLayout();
    badgeRow->addStretch(1);
    badgeRow->addWidget(new ModalSessionBadge(m_card));
    badgeRow->addStretch(1);
    cardLayout->addLayout(badgeRow);

    m_titleLabel = new QLabel(QStringLiteral("Update Available"), m_card);
    m_titleLabel->setObjectName(QStringLiteral("updatePromptTitle"));
    m_titleLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(m_titleLabel);

    auto *pillWrap = new QHBoxLayout();
    pillWrap->addStretch(1);
    auto *summaryPill = new QFrame(m_card);
    summaryPill->setObjectName(QStringLiteral("updatePromptSummaryPill"));
    auto *pillLayout = new QHBoxLayout(summaryPill);
    pillLayout->setContentsMargins(10, 5, 10, 5);
    pillLayout->setSpacing(7);

    auto *summaryDot = new QLabel(QStringLiteral("●"), summaryPill);
    summaryDot->setObjectName(QStringLiteral("updatePromptSummaryDot"));
    pillLayout->addWidget(summaryDot);

    m_summaryLabel = new QLabel(summaryPill);
    m_summaryLabel->setObjectName(QStringLiteral("updatePromptSummaryText"));
    pillLayout->addWidget(m_summaryLabel);

    pillWrap->addWidget(summaryPill);
    pillWrap->addStretch(1);
    cardLayout->addLayout(pillWrap);

    m_bodyLabel = new QLabel(m_card);
    m_bodyLabel->setObjectName(QStringLiteral("updatePromptBody"));
    m_bodyLabel->setAlignment(Qt::AlignHCenter);
    m_bodyLabel->setWordWrap(true);
    cardLayout->addWidget(m_bodyLabel);

    m_logOutput = new QPlainTextEdit(m_card);
    m_logOutput->setObjectName(QStringLiteral("updateLogOutput"));
    m_logOutput->setReadOnly(true);
    m_logOutput->setMaximumHeight(160);
    m_logOutput->hide();
    cardLayout->addWidget(m_logOutput);

    cardLayout->addSpacing(8);

    auto *btnRow = new QHBoxLayout();
    btnRow->setSpacing(10);

    m_laterBtn = new QPushButton(QStringLiteral("Later"), m_card);
    m_laterBtn->setObjectName(QStringLiteral("updateLaterButton"));
    m_laterBtn->setAutoDefault(false);
    m_laterBtn->setDefault(false);
    m_laterBtn->setCursor(Qt::PointingHandCursor);

    m_skipBtn = new QPushButton(QStringLiteral("Skip Version"), m_card);
    m_skipBtn->setObjectName(QStringLiteral("updateSkipButton"));
    m_skipBtn->setAutoDefault(false);
    m_skipBtn->setDefault(false);
    m_skipBtn->setCursor(Qt::PointingHandCursor);

    m_confirmBtn = new QPushButton(QStringLiteral("Update Now"), m_card);
    m_confirmBtn->setObjectName(QStringLiteral("updateConfirmButton"));
    m_confirmBtn->setAutoDefault(false);
    m_confirmBtn->setDefault(false);
    m_confirmBtn->setCursor(Qt::PointingHandCursor);

    connect(m_laterBtn, &QPushButton::clicked, this, [this]() { triggerLater(); });
    connect(m_skipBtn, &QPushButton::clicked, this, [this]() { triggerSkip(); });
    connect(m_confirmBtn, &QPushButton::clicked, this, [this]() { triggerConfirm(); });

    btnRow->addWidget(m_laterBtn, 1);
    btnRow->addWidget(m_skipBtn, 1);
    btnRow->addWidget(m_confirmBtn, 1);
    cardLayout->addLayout(btnRow);

    cardLayout->addSpacing(2);
    auto *hintLabel = new QLabel(QStringLiteral("Esc  Later   ·   ← →  Switch   ·   Enter  Confirm"), m_card);
    hintLabel->setObjectName(QStringLiteral("updatePromptKeyHint"));
    hintLabel->setAlignment(Qt::AlignHCenter);
    cardLayout->addWidget(hintLabel);

    centerRow->addWidget(m_card);
    centerRow->addStretch(1);
    outerLayout->addLayout(centerRow);
    outerLayout->addStretch(1);

    m_revealAnim = new QVariantAnimation(this);
    m_revealAnim->setDuration(140);
    m_revealAnim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_revealAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_revealProgress = v.toReal();
        if (m_card) {
            m_card->setRevealProgress(m_revealProgress);
        }
        update();
    });
}

MainWindow::UpdatePromptModalOverlay::~UpdatePromptModalOverlay()  {
    if (m_proc) {
        static_cast<void>(m_proc->disconnect(this));
        m_proc->kill();
        m_proc->waitForFinished(500);
        m_proc.clear();
    }
}

void MainWindow::UpdatePromptModalOverlay::present(const GhosttyUnionUpdate::ReleaseInfo &info, MainWindow *owner) {
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        return;
    }
    m_info = info;
    m_owner = owner;
    m_mode = ActionMode::PromptUpdate;
    m_copyCommand.clear();

    m_titleLabel->setText(QStringLiteral("Update Available"));
    m_summaryLabel->setText(
        QStringLiteral("v%1 -> %2").arg(GhosttyUnionUpdate::currentVersion(), info.tagName));
    if (GhosttyUnionUpdate::isPackagedBuild()) {
        redirectToPackagedCopyCommand();
        m_logOutput->clear();
        m_logOutput->hide();
        m_laterBtn->setText(QStringLiteral("Later"));
        m_laterBtn->setEnabled(true);
        m_laterBtn->show();
        m_skipBtn->setText(QStringLiteral("Skip Version"));
        m_skipBtn->setEnabled(true);
        m_skipBtn->show();
        m_confirmBtn->setText(QStringLiteral("Copy Command"));
        m_confirmBtn->setEnabled(!m_copyCommand.isEmpty());
        m_confirmBtn->show();
        showModalCard(m_confirmBtn);
        return;
    }
    if (!info.releaseName.isEmpty() && info.releaseName != info.tagName) {
        m_bodyLabel->setText(QStringLiteral("%1 is available to pull and install (installed: v%2).")
                                 .arg(info.releaseName, GhosttyUnionUpdate::currentVersion()));
    } else {
        m_bodyLabel->setText(QStringLiteral("Ghostty Union %1 is available to pull and install (installed: v%2).")
                                 .arg(info.tagName, GhosttyUnionUpdate::currentVersion()));
    }

    m_logOutput->clear();
    m_logOutput->hide();
    m_laterBtn->setText(QStringLiteral("Later"));
    m_laterBtn->setEnabled(true);
    m_laterBtn->show();
    m_skipBtn->setText(QStringLiteral("Skip Version"));
    m_skipBtn->setEnabled(true);
    m_skipBtn->show();
    m_confirmBtn->setText(QStringLiteral("Update Now"));
    m_confirmBtn->setEnabled(true);
    m_confirmBtn->show();

    showModalCard(m_confirmBtn);
}

void MainWindow::UpdatePromptModalOverlay::presentChecking(MainWindow *owner) {
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        return;
    }
    m_owner = owner;
    m_mode = ActionMode::Checking;
    m_copyCommand.clear();

    m_titleLabel->setText(QStringLiteral("Checking for Updates..."));
    m_summaryLabel->setText(
        QStringLiteral("v%1").arg(GhosttyUnionUpdate::currentVersion()));
    m_bodyLabel->setText(QStringLiteral(
        "Querying GitHub Releases for a newer version of Ghostty Union..."));

    m_logOutput->clear();
    m_logOutput->hide();
    m_laterBtn->setText(QStringLiteral("Close"));
    m_laterBtn->setEnabled(true);
    m_laterBtn->show();
    m_skipBtn->hide();
    m_confirmBtn->hide();

    showModalCard(m_laterBtn);
}

void MainWindow::UpdatePromptModalOverlay::presentUpToDate(const QString &latestTag, MainWindow *owner) {
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        return;
    }
    m_owner = owner;
    m_mode = ActionMode::UpToDate;
    m_copyCommand.clear();

    const QString cur = GhosttyUnionUpdate::currentVersion();
    m_titleLabel->setText(QStringLiteral("Up to Date"));
    m_summaryLabel->setText(latestTag.isEmpty()
                                ? QStringLiteral("v%1").arg(cur)
                                : QStringLiteral("v%1 (%2)").arg(cur, latestTag));
    m_bodyLabel->setText(QStringLiteral(
        "You are already running the latest release of Ghostty Union."));

    m_logOutput->clear();
    m_logOutput->hide();
    m_laterBtn->hide();
    m_skipBtn->hide();
    m_confirmBtn->setText(QStringLiteral("OK"));
    m_confirmBtn->setEnabled(true);
    m_confirmBtn->show();

    showModalCard(m_confirmBtn);
}

void MainWindow::UpdatePromptModalOverlay::presentCheckFailed(const QString &reason, MainWindow *owner) {
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        return;
    }
    m_owner = owner;
    m_mode = ActionMode::CheckFailed;
    m_copyCommand.clear();

    m_titleLabel->setText(QStringLiteral("Update Check Failed"));
    m_summaryLabel->setText(
        QStringLiteral("v%1").arg(GhosttyUnionUpdate::currentVersion()));
    m_bodyLabel->setText(
        QStringLiteral("Could not check GitHub Releases (%1).").arg(reason));

    m_logOutput->clear();
    m_logOutput->hide();
    m_laterBtn->setText(QStringLiteral("Close"));
    m_laterBtn->setEnabled(true);
    m_laterBtn->show();
    m_skipBtn->hide();
    m_confirmBtn->setText(QStringLiteral("Retry"));
    m_confirmBtn->setEnabled(true);
    m_confirmBtn->show();

    showModalCard(m_confirmBtn);
}

bool MainWindow::UpdatePromptModalOverlay::isInstalling() const {
    return m_mode == ActionMode::Installing || (m_proc && m_proc->state() != QProcess::NotRunning);
}

void MainWindow::UpdatePromptModalOverlay::dismiss() {
    m_revealAnim->stop();
    m_frostedBackdrop = {};
    hide();
}

void MainWindow::UpdatePromptModalOverlay::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    const qreal t = std::clamp(m_revealProgress, 0.25, 1.0);

    if (!m_frostedBackdrop.isNull()) {
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.setOpacity(0.92 * t);
        p.drawPixmap(rect(), m_frostedBackdrop);
        p.restore();
    }

    const QPointF center(width() * 0.5, height() * 0.5);
    const qreal rad = std::max(width(), height()) * 0.72;
    QRadialGradient scrim(center, std::max(1.0, rad));
    scrim.setColorAt(0.0, QColor(0x11, 0x10, 0x16, static_cast<int>(155.0 * t)));
    scrim.setColorAt(1.0, QColor(0x09, 0x08, 0x0C, static_cast<int>(222.0 * t)));
    p.fillRect(rect(), scrim);
}

void MainWindow::UpdatePromptModalOverlay::mousePressEvent(QMouseEvent *event)  {
    if (m_mode != ActionMode::Installing && m_card &&
        !m_card->geometry().contains(event->position().toPoint())) {
        triggerLater();
    }
    event->accept();
}

void MainWindow::UpdatePromptModalOverlay::mouseReleaseEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::UpdatePromptModalOverlay::mouseMoveEvent(QMouseEvent *event)  { event->accept(); }

void MainWindow::UpdatePromptModalOverlay::wheelEvent(QWheelEvent *event)  { event->accept(); }

bool MainWindow::UpdatePromptModalOverlay::focusNextPrevChild(bool next)  {
    return stepFocus(next ? 1 : -1);
}

void MainWindow::UpdatePromptModalOverlay::keyPressEvent(QKeyEvent *event)  {
    if (event->key() == Qt::Key_Escape) {
        if (m_mode != ActionMode::Installing) {
            triggerLater();
        }
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left) {
        stepFocus(-1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Right) {
        stepFocus(1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (m_laterBtn && m_laterBtn->isVisible() && m_laterBtn->isEnabled() && m_laterBtn->hasFocus()) {
            triggerLater();
        } else if (m_skipBtn && m_skipBtn->isVisible() && m_skipBtn->isEnabled() && m_skipBtn->hasFocus()) {
            triggerSkip();
        } else if (m_confirmBtn && m_confirmBtn->isVisible() && m_confirmBtn->isEnabled()) {
            triggerConfirm();
        }
        event->accept();
        return;
    }
    event->accept();
}

void MainWindow::UpdatePromptModalOverlay::showModalCard(QWidget *focusTarget) {
    if (!isVisible()) {
        m_frostedBackdrop = {};
        if (QWidget *pw = parentWidget()) {
            setGeometry(pw->rect());
            m_frostedBackdrop = createFrostedBackdrop(pw->grab());
        }
        m_revealProgress = 0.0;
        if (m_card) {
            m_card->setRevealProgress(0.0);
        }
        raise();
        show();
        m_revealAnim->stop();
        m_revealAnim->setStartValue(0.0);
        m_revealAnim->setEndValue(1.0);
        m_revealAnim->start();
    } else {
        m_revealProgress = 1.0;
        if (m_card) {
            m_card->setRevealProgress(1.0);
        }
        raise();
    }
    if (focusTarget) {
        focusTarget->setFocus(Qt::PopupFocusReason);
    }
    update();
}

bool MainWindow::UpdatePromptModalOverlay::stepFocus(int delta) {
    QList<QPushButton *> ring;
    for (QPushButton *btn : {m_laterBtn, m_skipBtn, m_confirmBtn}) {
        if (btn && btn->isVisible() && btn->isEnabled()) {
            ring.append(btn);
        }
    }
    if (ring.isEmpty()) {
        return false;
    }
    int cur = -1;
    for (int i = 0; i < ring.size(); ++i) {
        if (ring[i]->hasFocus()) {
            cur = i;
            break;
        }
    }
    const int target = (cur < 0) ? 0 : (cur + delta + ring.size()) % ring.size();
    ring[target]->setFocus(Qt::TabFocusReason);
    return true;
}

void MainWindow::UpdatePromptModalOverlay::redirectToPackagedCopyCommand() {
    const QString pmId = GhosttyUnionUpdate::packageManagerId();
    const GhosttyUnionUpdate::PackageManager pm =
        GhosttyUnionUpdate::parsePackageManager(pmId);
    m_mode = ActionMode::CopyCommand;
    m_copyCommand = GhosttyUnionUpdate::packageUpgradeCommand(pm);
    m_bodyLabel->setText(GhosttyUnionUpdate::packagedUpdateDialogBody(
        pm, m_info.tagName, GhosttyUnionUpdate::currentVersion()));
    std::fprintf(stderr,
                 "[ghostty-union] update.dialog.packaged_mode_redirect "
                 "package_manager=%s action=copy_command\n",
                 pmId.toUtf8().constData());
    std::fflush(stderr);
}

void MainWindow::UpdatePromptModalOverlay::appendLogChunk(const QByteArray &raw) {
    if (raw.isEmpty() || !m_logOutput) {
        return;
    }
    m_logOutput->moveCursor(QTextCursor::End);
    m_logOutput->insertPlainText(QString::fromUtf8(raw));
    if (QScrollBar *sb = m_logOutput->verticalScrollBar()) {
        sb->setValue(sb->maximum());
    }
}

void MainWindow::UpdatePromptModalOverlay::triggerLater() {
    if (m_mode == ActionMode::Installing) {
        return;
    }
    if (m_owner) {
        m_owner->dismissUpdateModal(/*restoreFocus=*/true);
    } else {
        dismiss();
    }
}

void MainWindow::UpdatePromptModalOverlay::triggerSkip() {
    if (m_mode == ActionMode::Installing) {
        return;
    }
    GhosttyUnionUpdate::UpdateState state = GhosttyUnionUpdate::loadUpdateState();
    state.skippedVersion = m_info.tagName;
    static_cast<void>(GhosttyUnionUpdate::saveUpdateState(state));
    if (m_owner) {
        m_owner->dismissUpdateModal(/*restoreFocus=*/true);
    } else {
        dismiss();
    }
}

void MainWindow::UpdatePromptModalOverlay::triggerConfirm() {
    if (m_mode == ActionMode::UpToDate) {
        triggerLater();
        return;
    }
    if (m_mode == ActionMode::CheckFailed) {
        if (m_owner) {
            m_owner->checkForUpdatesNow();
        }
        return;
    }
    if (m_mode == ActionMode::CopyCommand) {
        if (QClipboard *cb = QApplication::clipboard()) {
            cb->setText(m_copyCommand);
        }
        m_bodyLabel->setText(
            QStringLiteral("Copied command to clipboard:\n%1").arg(m_copyCommand));
        return;
    }

    if (m_mode == ActionMode::RestartReady) {
        const QList<MainWindow *> wins = MainWindow::openWindows();
        if (m_owner) {
            static_cast<void>(m_owner->saveSessionLayout(wins.size() > 1));
        }
        for (MainWindow *mw : wins) {
            if (mw) {
                mw->m_bypassSavePrompt = true;
            }
        }
        const QString exe = QCoreApplication::applicationFilePath();
        if (!QProcess::startDetached(exe, {})) {
            m_bodyLabel->setText(
                QStringLiteral("Installed %1, but could not relaunch %2 automatically. Please restart manually.")
                    .arg(m_info.tagName, exe));
            return;
        }
        QApplication::quit();
        return;
    }

    if (m_mode != ActionMode::PromptUpdate) {
        return;
    }

    if (GhosttyUnionUpdate::isPackagedBuild()) {
        redirectToPackagedCopyCommand();
        if (!m_copyCommand.isEmpty()) {
            if (QClipboard *cb = QApplication::clipboard()) {
                cb->setText(m_copyCommand);
            }
            m_bodyLabel->setText(
                QStringLiteral("Copied command to clipboard:\n%1").arg(m_copyCommand));
        }
        m_confirmBtn->setText(QStringLiteral("Copy Command"));
        m_confirmBtn->setEnabled(!m_copyCommand.isEmpty());
        return;
    }

    const QString scriptPath = GhosttyUnionUpdate::resolveUpdateScriptPath();
    if (scriptPath.isEmpty()) {
        m_bodyLabel->setText(
            QStringLiteral("Could not locate the update script next to Ghostty Union. Re-run the installer to update to %1.")
                .arg(m_info.tagName));
        return;
    }

#if defined(Q_OS_WIN)
    const QString psExe = GhosttyUnionUpdate::resolveWindowsPowerShellExecutable();
    if (psExe.isEmpty()) {
        m_bodyLabel->setText(
            QStringLiteral("Could not locate a working pwsh.exe or powershell.exe to run %1.")
                .arg(GhosttyUnionUpdate::normalizeWindowsPath(scriptPath)));
        return;
    }

    const QList<MainWindow *> wins = MainWindow::openWindows();
    if (m_owner) {
        static_cast<void>(m_owner->saveSessionLayout(wins.size() > 1));
    }

    const QStringList args = GhosttyUnionUpdate::buildWindowsUpdaterArguments(
        scriptPath,
        m_info.tagName,
        QCoreApplication::applicationDirPath(),
        QCoreApplication::applicationPid(),
        /*pauseOnError=*/true);

    // Ghostty Union is built with WIN32_EXECUTABLE TRUE (GetConsoleWindow() == nullptr),
    // so static QProcess::startDetached() injects CREATE_NO_WINDOW and runs PowerShell
    // completely invisibly. Explicitly allocate a visible console window with clean
    // standard handles and no inherited handles before exiting so the user sees progress
    // and any error messages.
    QProcess updaterProc;
    updaterProc.setProgram(psExe);
    updaterProc.setArguments(args);
    updaterProc.setWorkingDirectory(QDir::toNativeSeparators(QDir::homePath()));
    updaterProc.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *cpArgs) {
            cpArgs->flags = (cpArgs->flags & ~(CREATE_NO_WINDOW | DETACHED_PROCESS)) |
                            CREATE_NEW_CONSOLE;
            cpArgs->inheritHandles = false;
            if (cpArgs->startupInfo) {
                cpArgs->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
                cpArgs->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
                cpArgs->startupInfo->wShowWindow = static_cast<WORD>(SW_SHOWNORMAL);
                cpArgs->startupInfo->hStdInput = nullptr;
                cpArgs->startupInfo->hStdOutput = nullptr;
                cpArgs->startupInfo->hStdError = nullptr;
            }
        });
    if (!updaterProc.startDetached()) {
        m_bodyLabel->setText(
            QStringLiteral("Failed to launch Windows updater (%1).")
                .arg(GhosttyUnionUpdate::normalizeWindowsPath(scriptPath)));
        return;
    }
    for (MainWindow *mw : wins) {
        if (mw) {
            mw->m_bypassSavePrompt = true;
        }
    }
    QApplication::quit();
#else
    const QString prefix = GhosttyUnionUpdate::inferInstallPrefix();
    if (!GhosttyUnionUpdate::isDirectoryWritableForInstall(prefix)) {
        m_mode = ActionMode::CopyCommand;
        m_copyCommand = QStringLiteral("ghostty-union-update --ref %1").arg(m_info.tagName);
        m_bodyLabel->setText(QStringLiteral(
            "Install prefix %1 requires elevated permissions. Run this command in a terminal:\n%2")
                                 .arg(prefix, m_copyCommand));
        m_confirmBtn->setText(QStringLiteral("Copy Command"));
        return;
    }

    m_mode = ActionMode::Installing;
    m_titleLabel->setText(QStringLiteral("Installing Update..."));
    m_bodyLabel->setText(
        QStringLiteral("Pulling and installing Ghostty Union %1 into %2...")
            .arg(m_info.tagName, prefix));
    m_laterBtn->setEnabled(false);
    m_skipBtn->setEnabled(false);
    m_skipBtn->hide();
    m_confirmBtn->setEnabled(false);
    m_logOutput->clear();
    m_logOutput->show();

    auto *proc = new QProcess(this);
    m_proc = proc;
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        appendLogChunk(proc->readAllStandardOutput());
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart && m_proc == proc) {
            m_proc.clear();
            proc->deleteLater();
            m_mode = ActionMode::PromptUpdate;
            m_titleLabel->setText(QStringLiteral("Update Failed"));
            m_bodyLabel->setText(QStringLiteral("Failed to start updater process."));
            m_laterBtn->setEnabled(true);
            m_skipBtn->setEnabled(true);
            m_skipBtn->show();
            m_confirmBtn->setText(QStringLiteral("Update Now"));
            m_confirmBtn->setEnabled(true);
        }
    });
    connect(proc, &QProcess::finished, this,
            [this, proc](int exitCode, QProcess::ExitStatus exitStatus) {
                appendLogChunk(proc->readAllStandardOutput());
                if (m_proc == proc) {
                    m_proc.clear();
                }
                proc->deleteLater();

                if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                    m_mode = ActionMode::RestartReady;
                    m_titleLabel->setText(QStringLiteral("Update Installed"));
                    m_bodyLabel->setText(QStringLiteral(
                        "Ghostty Union %1 is installed. Restart now to switch to the updated version.")
                                             .arg(m_info.tagName));
                    m_laterBtn->setEnabled(true);
                    m_confirmBtn->setText(QStringLiteral("Restart Now"));
                    m_confirmBtn->setEnabled(true);
                    m_confirmBtn->setFocus(Qt::PopupFocusReason);
                } else {
                    m_mode = ActionMode::PromptUpdate;
                    m_titleLabel->setText(QStringLiteral("Update Failed"));
                    m_bodyLabel->setText(QStringLiteral(
                        "Update exited with code %1. Review the log below or run ghostty-union-update in a terminal.")
                                             .arg(exitCode));
                    m_laterBtn->setEnabled(true);
                    m_skipBtn->setEnabled(true);
                    m_skipBtn->show();
                    m_confirmBtn->setText(QStringLiteral("Update Now"));
                    m_confirmBtn->setEnabled(true);
                }
            });
    proc->start(scriptPath, {
        QStringLiteral("--yes"),
        QStringLiteral("--ref"),
        m_info.tagName,
        QStringLiteral("--prefix"),
        prefix,
    });
#endif
}

