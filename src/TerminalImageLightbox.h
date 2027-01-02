#pragma once

#include <QImage>
#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QWidget>

#include <cstdint>

class QKeyEvent;
class QLabel;
class QMouseEvent;
class QPaintEvent;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QWheelEvent;

class SolarForgeImageLightbox final : public QWidget {
public:
    SolarForgeImageLightbox(const QImage &image, uint32_t imageId, QWidget *returnFocus, QWidget *parentWindow);

    void dismiss();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

    void resizeEvent(QResizeEvent *event) override;

    void keyPressEvent(QKeyEvent *event) override;

    void wheelEvent(QWheelEvent *event) override;

    void mousePressEvent(QMouseEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void paintEvent(QPaintEvent * /*event*/) override;

private:
    void recomputeFitZoom();

    void stepZoom(qreal factor);

    void refreshHeader();

    QImage m_image;
    QImage m_exportImage;
    uint32_t m_imageId = 0;
    QPointer<QWidget> m_returnFocus;
    QWidget *m_card = nullptr;
    QWidget *m_canvas = nullptr;
    QLabel *m_titleLabel = nullptr;
    qreal m_zoom = 1.0;
    bool m_fitMode = true;
    bool m_checkerboard = true;
    QPointF m_panOffset{0.0, 0.0};
    bool m_panning = false;
    QPointF m_lastPanPos;
};
