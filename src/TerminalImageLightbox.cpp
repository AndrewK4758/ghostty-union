#include "TerminalImageLightbox.h"
#include "ThemePalette.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

SolarForgeImageLightbox::SolarForgeImageLightbox(const QImage &image, uint32_t imageId, QWidget *returnFocus, QWidget *parentWindow)
    : QWidget(parentWindow)
    , m_image(image.convertToFormat(QImage::Format_RGBA8888_Premultiplied))
    , m_exportImage(image.convertToFormat(QImage::Format_RGBA8888))
    , m_imageId(imageId)
    , m_returnFocus(returnFocus) {
    setObjectName(QStringLiteral("imagePreviewLightbox"));
    setAttribute(Qt::WA_DeleteOnClose, true);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    if (parentWindow) {
        setGeometry(parentWindow->rect());
        parentWindow->installEventFilter(this);
    }

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(28, 28, 28, 28);

    m_card = new QWidget(this);
    m_card->setObjectName(QStringLiteral("imagePreviewCard"));
    auto *cardLayout = new QVBoxLayout(m_card);
    cardLayout->setContentsMargins(16, 14, 16, 14);
    cardLayout->setSpacing(10);

    auto *headerRow = new QHBoxLayout();
    headerRow->setSpacing(8);

    m_titleLabel = new QLabel(m_card);
    m_titleLabel->setStyleSheet(QStringLiteral(
        "color: #F1F0F6; font-weight: 700; font-size: 13px; background: transparent;"));
    headerRow->addWidget(m_titleLabel);
    headerRow->addStretch(1);

    auto makeToolBtn = [this](const QString &text, const QString &objName, bool accent = false) {
        auto *btn = new QPushButton(text, m_card);
        btn->setObjectName(objName);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setStyleSheet(accent
            ? QStringLiteral(
                  "QPushButton { background: rgba(255, 211, 0, 36); color: #FFD300;"
                  " border: 1px solid rgba(255, 211, 0, 130); border-radius: 6px;"
                  " padding: 4px 10px; font-size: 12px; font-weight: 600; }"
                  "QPushButton:hover { background: rgba(255, 211, 0, 68); }")
            : QStringLiteral(
                  "QPushButton { background: rgba(255, 255, 255, 16); color: #E5E4EE;"
                  " border: 1px solid #45413B; border-radius: 6px;"
                  " padding: 4px 9px; font-size: 12px; }"
                  "QPushButton:hover { border-color: #FFD300; color: #FFD300; }"));
        return btn;
    };

    auto *zoomOutBtn = makeToolBtn(QStringLiteral("−"), QStringLiteral("lightboxZoomOutButton"));
    auto *zoomResetBtn = makeToolBtn(QStringLiteral("1:1"), QStringLiteral("lightboxResetZoomButton"));
    auto *fitBtn = makeToolBtn(QStringLiteral("Fit"), QStringLiteral("lightboxFitButton"));
    auto *zoomInBtn = makeToolBtn(QStringLiteral("+"), QStringLiteral("lightboxZoomInButton"));
    auto *gridBtn = makeToolBtn(QStringLiteral("Alpha Grid"), QStringLiteral("lightboxGridButton"));
    auto *copyBtn = makeToolBtn(QStringLiteral("Copy"), QStringLiteral("lightboxCopyButton"), true);
    auto *saveBtn = makeToolBtn(QStringLiteral("Save As…"), QStringLiteral("lightboxSaveButton"));
    auto *closeBtn = makeToolBtn(QStringLiteral("Close"), QStringLiteral("lightboxCloseButton"));

    connect(zoomOutBtn, &QPushButton::clicked, this, [this]() { stepZoom(1.0 / 1.25); });
    connect(zoomResetBtn, &QPushButton::clicked, this, [this]() {
        m_fitMode = false;
        m_zoom = 1.0;
        m_panOffset = {0.0, 0.0};
        refreshHeader();
        update();
    });
    connect(fitBtn, &QPushButton::clicked, this, [this]() {
        m_fitMode = true;
        m_panOffset = {0.0, 0.0};
        recomputeFitZoom();
        refreshHeader();
        update();
    });
    connect(zoomInBtn, &QPushButton::clicked, this, [this]() { stepZoom(1.25); });
    connect(gridBtn, &QPushButton::clicked, this, [this]() {
        m_checkerboard = !m_checkerboard;
        update();
    });
    connect(copyBtn, &QPushButton::clicked, this, [this, copyBtn]() {
        if (QClipboard *cb = QApplication::clipboard()) {
            cb->setImage(m_exportImage, QClipboard::Clipboard);
            copyBtn->setText(QStringLiteral("Copied"));
        }
    });
    connect(saveBtn, &QPushButton::clicked, this, [this]() {
        const QString picturesDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        const QString baseDir = picturesDir.isEmpty() ? QDir::homePath() : picturesDir;
        const QString suggested = QDir(baseDir).filePath(
            QStringLiteral("ghostty-union-image-%1.png").arg(m_imageId));
        const QString target = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("Save Terminal Image"),
            suggested,
            QStringLiteral("PNG Image (*.png);;WebP Image (*.webp);;JPEG Image (*.jpg *.jpeg)"));
        if (!target.isEmpty()) {
            m_exportImage.save(target);
        }
    });
    connect(closeBtn, &QPushButton::clicked, this, &SolarForgeImageLightbox::dismiss);

    headerRow->addWidget(zoomOutBtn);
    headerRow->addWidget(zoomResetBtn);
    headerRow->addWidget(fitBtn);
    headerRow->addWidget(zoomInBtn);
    headerRow->addWidget(gridBtn);
    headerRow->addWidget(copyBtn);
    headerRow->addWidget(saveBtn);
    headerRow->addWidget(closeBtn);
    cardLayout->addLayout(headerRow);

    m_canvas = new QWidget(m_card);
    m_canvas->setObjectName(QStringLiteral("imagePreviewCanvas"));
    m_canvas->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_canvas->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    cardLayout->addWidget(m_canvas, 1);

    rootLayout->addWidget(m_card, 1);
    recomputeFitZoom();
    refreshHeader();
}

void SolarForgeImageLightbox::dismiss() {
    const QPointer<QWidget> target = m_returnFocus;
    close();
    if (target) {
        target->setFocus(Qt::OtherFocusReason);
    }
}

bool SolarForgeImageLightbox::eventFilter(QObject *watched, QEvent *event)  {
    if (watched == parentWidget() && event->type() == QEvent::Resize && parentWidget()) {
        setGeometry(parentWidget()->rect());
        if (m_fitMode) {
            recomputeFitZoom();
            refreshHeader();
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SolarForgeImageLightbox::resizeEvent(QResizeEvent *event)  {
    QWidget::resizeEvent(event);
    if (m_fitMode) {
        recomputeFitZoom();
        refreshHeader();
    }
}

void SolarForgeImageLightbox::keyPressEvent(QKeyEvent *event)  {
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Q) {
        dismiss();
        event->accept();
        return;
    }
    if (event->modifiers().testFlag(Qt::ControlModifier) && event->key() == Qt::Key_C) {
        if (QClipboard *cb = QApplication::clipboard()) {
            cb->setImage(m_exportImage, QClipboard::Clipboard);
        }
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
        stepZoom(1.25);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Minus) {
        stepZoom(1.0 / 1.25);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_0 || event->key() == Qt::Key_1) {
        m_fitMode = false;
        m_zoom = 1.0;
        m_panOffset = {0.0, 0.0};
        refreshHeader();
        update();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F) {
        m_fitMode = true;
        m_panOffset = {0.0, 0.0};
        recomputeFitZoom();
        refreshHeader();
        update();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_G) {
        m_checkerboard = !m_checkerboard;
        update();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void SolarForgeImageLightbox::wheelEvent(QWheelEvent *event)  {
    const int dy = event->angleDelta().y();
    if (dy != 0) {
        stepZoom(dy > 0 ? 1.18 : (1.0 / 1.18));
        event->accept();
        return;
    }
    QWidget::wheelEvent(event);
}

void SolarForgeImageLightbox::mousePressEvent(QMouseEvent *event)  {
    if (event->button() == Qt::LeftButton) {
        if (m_card && !m_card->geometry().contains(event->position().toPoint())) {
            dismiss();
            event->accept();
            return;
        }
        m_panning = true;
        m_lastPanPos = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void SolarForgeImageLightbox::mouseMoveEvent(QMouseEvent *event)  {
    if (m_panning) {
        const QPointF delta = event->position() - m_lastPanPos;
        m_lastPanPos = event->position();
        m_panOffset += delta;
        update();
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void SolarForgeImageLightbox::mouseReleaseEvent(QMouseEvent *event)  {
    if (event->button() == Qt::LeftButton && m_panning) {
        m_panning = false;
        unsetCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void SolarForgeImageLightbox::paintEvent(QPaintEvent * /*event*/)  {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(15, 14, 19, 224));

    if (!m_card || !m_canvas) {
        return;
    }

    const QRectF cardRect = QRectF(m_card->geometry()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath cardClip;
    cardClip.addRoundedRect(cardRect, 14.0, 14.0);
    p.save();
    p.setClipPath(cardClip);

    QLinearGradient cardBg(cardRect.topLeft(), cardRect.bottomLeft());
    cardBg.setColorAt(0.0, QColor(0x2B, 0x29, 0x33, 250));
    cardBg.setColorAt(1.0, QColor(0x1B, 0x1A, 0x21, 252));
    p.fillRect(cardRect, cardBg);

    QLinearGradient topBar(cardRect.topLeft(), cardRect.topRight());
    topBar.setColorAt(0.0, QColor(GhosttyUnionTheme::kGoldHex));
    topBar.setColorAt(0.6, QColor(GhosttyUnionTheme::kAmberHex));
    topBar.setColorAt(1.0, QColor(GhosttyUnionTheme::kRedOrangeHex));
    p.fillRect(QRectF(cardRect.left(), cardRect.top(), cardRect.width(), 2.5), topBar);
    p.restore();

    p.setPen(QPen(QColor(GhosttyUnionTheme::kChromeBorderHex), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(cardRect, 14.0, 14.0);

    const QRect canvasInSelf = m_canvas->geometry().translated(m_card->pos());
    const QRectF viewRect = QRectF(canvasInSelf).adjusted(2.0, 2.0, -2.0, -2.0);
    if (viewRect.width() <= 4.0 || viewRect.height() <= 4.0 || m_image.isNull()) {
        return;
    }

    p.save();
    QPainterPath viewClip;
    viewClip.addRoundedRect(viewRect, 8.0, 8.0);
    p.setClipPath(viewClip);
    p.fillRect(viewRect, QColor(0x14, 0x13, 0x18));

    const qreal drawW = m_image.width() * m_zoom;
    const qreal drawH = m_image.height() * m_zoom;
    const QPointF center = viewRect.center() + m_panOffset;
    const QRectF imgRect(center.x() - drawW * 0.5, center.y() - drawH * 0.5, drawW, drawH);

    if (m_checkerboard) {
        const QRectF visImg = imgRect.intersected(viewRect);
        constexpr int tile = 10;
        const int x0 = static_cast<int>(std::floor(visImg.left() / tile)) * tile;
        const int y0 = static_cast<int>(std::floor(visImg.top() / tile)) * tile;
        p.save();
        p.setClipRect(visImg);
        p.setRenderHint(QPainter::Antialiasing, false);
        for (int cy = y0; cy < visImg.bottom(); cy += tile) {
            for (int cx = x0; cx < visImg.right(); cx += tile) {
                const bool dark = (((cx / tile) + (cy / tile)) & 1) == 0;
                p.fillRect(cx, cy, tile, tile, dark ? QColor(0x22, 0x21, 0x28) : QColor(0x2E, 0x2C, 0x36));
            }
        }
        p.restore();
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, m_zoom < 2.0);
    p.drawImage(imgRect, m_image);

    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(255, 211, 0, 90), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRect(imgRect);
    p.restore();
}

void SolarForgeImageLightbox::recomputeFitZoom() {
    if (m_image.isNull()) {
        m_zoom = 1.0;
        return;
    }
    const QSize avail = (m_canvas && m_canvas->width() > 32 && m_canvas->height() > 32)
                            ? m_canvas->size() - QSize(24, 24)
                            : QSize(std::max(120, width() - 120), std::max(100, height() - 140));
    const qreal sx = static_cast<qreal>(avail.width()) / static_cast<qreal>(m_image.width());
    const qreal sy = static_cast<qreal>(avail.height()) / static_cast<qreal>(m_image.height());
    m_zoom = std::clamp(std::min({sx, sy, 4.0}), 0.10, 16.0);
}

void SolarForgeImageLightbox::stepZoom(qreal factor) {
    m_fitMode = false;
    m_zoom = std::clamp(m_zoom * factor, 0.10, 16.0);
    refreshHeader();
    update();
}

void SolarForgeImageLightbox::refreshHeader() {
    if (!m_titleLabel) {
        return;
    }
    const int pct = static_cast<int>(std::lround(m_zoom * 100.0));
    m_titleLabel->setText(QStringLiteral("IMAGE INSPECTOR  ·  #%1  ·  %2 × %3 px  ·  %4%")
                              .arg(m_imageId)
                              .arg(m_image.width())
                              .arg(m_image.height())
                              .arg(pct));
}

