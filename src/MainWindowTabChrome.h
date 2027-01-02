#pragma once

#include <QAbstractButton>
#include <QList>
#include <QPixmap>
#include <QPoint>
#include <QTabBar>
#include <QTabWidget>

#include <functional>

class QEnterEvent;
class QEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QVariantAnimation;
class QWheelEvent;

class SolarForgeTabCloseButton final : public QAbstractButton {
public:
    explicit SolarForgeTabCloseButton(QWidget *parent = nullptr);

    [[nodiscard]] QSize sizeHint() const override;

protected:
    void enterEvent(QEnterEvent *event) override;

    void leaveEvent(QEvent *event) override;

    void paintEvent(QPaintEvent * /*event*/) override;

private:
    QVariantAnimation *m_hoverAnim = nullptr;
    qreal m_hoverProgress = 0.0;
};

class AdaptiveTabBar final : public QTabBar {
public:
    static constexpr int kPreferredTabWidth = 200;
    static constexpr int kMinTabWidth = 90;

    explicit AdaptiveTabBar(QWidget *parent = nullptr);

    void setOnTabContextMenu(std::function<void(int, const QPoint &)> cb);

    void setOnTabDoubleClicked(std::function<void(int)> cb);

    void refreshTabGeometry();

protected:
    [[nodiscard]] QSize tabSizeHint(int index) const override;

    [[nodiscard]] QSize minimumTabSizeHint(int index) const override;

    void tabInserted(int index) override;

    void tabRemoved(int index) override;

    void tabLayoutChange() override;

    void resizeEvent(QResizeEvent *event) override;

    void contextMenuEvent(QContextMenuEvent *event) override;

    void mouseDoubleClickEvent(QMouseEvent *event) override;

    void paintEvent(QPaintEvent *event) override;

private:
    void installCloseButton(int index);

    void alignCloseButtonsInsideTabs();

    void snapIndicatorToCurrent();

    void animateIndicatorToTab(int idx);

    [[nodiscard]] int availableContainerWidth() const;

    [[nodiscard]] int targetTabWidth() const;

    QVariantAnimation *m_indicatorAnim = nullptr;
    bool m_hasIndicator = false;
    qreal m_indicatorLeft = 0.0;
    qreal m_indicatorWidth = 0.0;
    qreal m_animStartLeft = 0.0;
    qreal m_animStartWidth = 0.0;
    qreal m_animEndLeft = 0.0;
    qreal m_animEndWidth = 0.0;
    std::function<void(int, const QPoint &)> m_onContextMenu;
    std::function<void(int)> m_onDoubleClicked;
};

class TerminalTabWidget final : public QTabWidget {
public:
    explicit TerminalTabWidget(QWidget *parent = nullptr);

    [[nodiscard]] AdaptiveTabBar *adaptiveTabBar() const;

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    AdaptiveTabBar *m_adaptiveTabBar = nullptr;
};

QPixmap createFrostedBackdrop(const QPixmap &source);
