#pragma once

#include "ThemePalette.h"
#include "VpnTypes.h"

#include <QColor>
#include <QFont>
#include <QLayout>
#include <QList>
#include <QPoint>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <deque>
#include <functional>

class QEnterEvent;
class QEvent;
class QHideEvent;
class QMouseEvent;
class QPainter;
class QPaintEvent;
class QRectF;
class QShowEvent;
class QVariantAnimation;

namespace GhosttyUnionStatsUi {

inline constexpr size_t kMaxSamples = 40;
inline constexpr int kBarHeightPx = 74;
inline constexpr int kCardHeightPx = 64;
inline constexpr int kMinItemWidthPx = 72;
inline constexpr int kMinCardPreferredWidthPx = 128;
inline constexpr int kMinClockPreferredWidthPx = 126;
inline constexpr int kMinSparkWidthPx = 18;
inline constexpr int kNetRowSplitY = 16;

void pushBoundedSample(std::deque<double> &buf, double value);

} // namespace GhosttyUnionStatsUi

/**
 * Horizontal row layout that distributes surplus or deficit width equally (`±Δpx`)
 * across all visible items relative to their `sizeHint().width()`, clamping at
 * each item's `minimumSize().width()` when shrinking unless the row is narrower
 * than the combined floor.
 */
class EvenDeltaRowLayout final : public QLayout {
public:
    explicit EvenDeltaRowLayout(QWidget *parent = nullptr);

    ~EvenDeltaRowLayout() override;

    void addItem(QLayoutItem *item) override;

    [[nodiscard]] int count() const override;

    [[nodiscard]] QLayoutItem *itemAt(int index) const override;

    QLayoutItem *takeAt(int index) override;

    void insertWidget(int index, QWidget *w);

    [[nodiscard]] QSize sizeHint() const override;

    [[nodiscard]] QSize minimumSize() const override;

    void setGeometry(const QRect &rect) override;

private:
    QList<QLayoutItem *> m_items;
};

/**
 * Custom-painted Solar Forge stacked obsidian-glass cockpit chronometer
 * with luminous hover glow and 1-second pulse bloom.
 */
class ClockPillWidget final : public QWidget {
public:
    ClockPillWidget(QFont dateFont, QFont timeFont, QWidget *parent = nullptr);

    void setDateTimeText(const QString &dateText, const QString &timeText);

    [[nodiscard]] QSize sizeHint() const override;

    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void enterEvent(QEnterEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void paintEvent(QPaintEvent * /*event*/) override;

private:
    QFont m_dateFont;
    QFont m_timeFont;
    QString m_dateText;
    QString m_timeText;
    int m_preferredWidth = GhosttyUnionStatsUi::kMinClockPreferredWidthPx;
    QVariantAnimation *m_hoverAnim = nullptr;
    QVariantAnimation *m_tickAnim = nullptr;
    qreal m_hoverProgress = 0.0;
    qreal m_tickGlow = 0.0;
};

/**
 * Custom-painted Solar Forge obsidian-glass cockpit card with recessed
 * full-width oscilloscope sparklines, neon bloom curves, thermal thresholds,
 * animated progress gauges, copy shimmer, and live VPN beacon.
 */
class StatsCardWidget final : public QWidget {
public:
    enum class Mode {
        GaugeSpark,
        NetDualSpark,
        VpnStatus,
    };

    StatsCardWidget(Mode mode, QString tag, const QFont &valueFont,
                    QFont tagFont, QWidget *parent = nullptr);

    void setOnClick(std::function<QString(const QPoint &)> cb);

    void setWidthSample(const QString &sampleValueText);

    void setTag(const QString &tag);

    void setNetWidthSample(const QString &ipSample, const QString &rateSample);

    [[nodiscard]] QSize sizeHint() const override;

    [[nodiscard]] QSize minimumSizeHint() const override;

    void setGaugeData(const QString &valueText, double percent, const QColor &accent);

    void setNetData(const QString &privateIpText, const QString &publicIpText,
                    const QString &downText, const QString &upText);

    void setVpnData(const QString &valueText, bool online, const QColor &accent,
                    const QString &interfaceName = QString());

    void setVpnTunnels(const QList<VpnCardTunnelRow> &tunnels);

    void pushGaugeSample(double pct);

    void pushNetSamples(double downBytesPerSec, double upBytesPerSec);

    [[nodiscard]] QString summaryText() const;

    [[nodiscard]] int sampleCount() const;

protected:
    void showEvent(QShowEvent *event) override;

    void hideEvent(QHideEvent *event) override;

    void enterEvent(QEnterEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void mouseMoveEvent(QMouseEvent *event) override;

    void mouseReleaseEvent(QMouseEvent *event) override;

    void paintEvent(QPaintEvent * /*event*/) override;

private:
    void syncVpnPulseState();

    static void drawChartWell(QPainter &p, const QRectF &well, const QColor &accent);

    static void drawSparkSeries(QPainter &p, const QRectF &well, const std::deque<double> &samples,
                                double maxScale, const QColor &lineColor, bool fillUnder,
                                bool secondarySeries = false);

    void paintGaugeSpark(QPainter &p) const;

    void paintNetDualSpark(QPainter &p) const;

    void paintVpnStatus(QPainter &p) const;

    Mode m_mode;
    QString m_tag;
    QFont m_valueFont;
    QFont m_compactFont;
    QFont m_microFont;
    QFont m_tagFont;

    QString m_valueText;
    QString m_vpnInterface;
    QString m_sampleValueText;
    QString m_privateIpText;
    QString m_publicIpText;
    QString m_downText;
    QString m_upText;
    int m_sampleValWidth = 0;
    int m_ipColWidth = 0;
    int m_rateColWidth = 0;
    int m_preferredWidth = GhosttyUnionStatsUi::kMinCardPreferredWidthPx;
    double m_percent = 0.0;
    double m_displayPercent = 0.0;
    bool m_online = false;
    QColor m_accent{GhosttyUnionTheme::kGoldHex};

    bool m_hovered = false;
    QPoint m_hoverPos;
    qreal m_hoverProgress = 0.0;
    qreal m_copiedGlow = 0.0;
    qreal m_vpnPulsePhase = 0.0;
    bool m_copiedFlash = false;
    QString m_copiedMessage;
    QTimer m_copiedTimer;
    QVariantAnimation *m_hoverAnim = nullptr;
    QVariantAnimation *m_gaugeAnim = nullptr;
    QVariantAnimation *m_copiedAnim = nullptr;
    QVariantAnimation *m_vpnPulseAnim = nullptr;
    std::function<QString(const QPoint &)> m_onClick;

    std::deque<double> m_primaryHistory;
    std::deque<double> m_secondaryHistory;
    QList<VpnCardTunnelRow> m_vpnTunnels;
};
