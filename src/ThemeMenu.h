#pragma once

#include "ThemePalette.h"

#include <QEasingCurve>
#include <QGraphicsOpacityEffect>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPropertyAnimation>
#include <QTimer>

namespace GhosttyUnionTheme {

enum class MenuIcon {
    Copy,
    Paste,
    OpenLink,
    InspectImage,
    CopyImage,
    SaveImage,
    Rename,
    ResetName,
    NewTab,
    Duplicate,
    SplitRight,
    SplitDown,
    Rearrange,
    Palette,
    Config,
    Help,
    DockPane,
    Update,
    ResetTerminal,
    CloseTab,
    WorkspaceSetup,
    SavedCommands,
    Bookmark,
    Launch,
};

inline QIcon makeSolarForgeMenuIcon(MenuIcon kind, const QColor &accent = QColor(kGoldHex)) {
    constexpr int logical = 16;
    constexpr qreal dpr = 2.0;
    QPixmap pm(static_cast<int>(logical * dpr), static_cast<int>(logical * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPen pen(accent, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case MenuIcon::Copy:
        p.drawRoundedRect(QRectF(5.5, 4.5, 7.5, 8.5), 1.6, 1.6);
        p.drawLine(QPointF(3.0, 10.5), QPointF(3.0, 3.0));
        p.drawLine(QPointF(3.0, 3.0), QPointF(9.5, 3.0));
        break;
    case MenuIcon::Paste:
        p.drawRoundedRect(QRectF(3.5, 3.5, 9.0, 10.0), 1.8, 1.8);
        p.drawRoundedRect(QRectF(6.0, 2.0, 4.0, 2.4), 0.9, 0.9);
        p.drawLine(QPointF(6.0, 8.0), QPointF(10.0, 8.0));
        p.drawLine(QPointF(6.0, 10.8), QPointF(9.0, 10.8));
        break;
    case MenuIcon::OpenLink:
        p.drawRoundedRect(QRectF(2.5, 5.0, 8.0, 8.5), 1.6, 1.6);
        p.drawLine(QPointF(7.5, 8.5), QPointF(13.5, 2.5));
        p.drawLine(QPointF(9.5, 2.5), QPointF(13.5, 2.5));
        p.drawLine(QPointF(13.5, 2.5), QPointF(13.5, 6.5));
        break;
    case MenuIcon::InspectImage: {
        p.drawRoundedRect(QRectF(2.2, 2.8, 9.6, 8.4), 1.6, 1.6);
        p.drawEllipse(QPointF(5.2, 5.6), 1.0, 1.0);
        QPainterPath mtn;
        mtn.moveTo(3.2, 9.8);
        mtn.lineTo(6.0, 7.2);
        mtn.lineTo(8.0, 9.0);
        mtn.lineTo(9.6, 7.6);
        mtn.lineTo(10.8, 9.8);
        p.drawPath(mtn);
        p.drawEllipse(QPointF(11.2, 11.2), 2.1, 2.1);
        p.drawLine(QPointF(12.7, 12.7), QPointF(14.2, 14.2));
        break;
    }
    case MenuIcon::CopyImage: {
        p.drawRoundedRect(QRectF(4.8, 4.2, 8.6, 9.0), 1.6, 1.6);
        p.drawLine(QPointF(2.6, 10.6), QPointF(2.6, 2.8));
        p.drawLine(QPointF(2.6, 2.8), QPointF(10.0, 2.8));
        p.drawEllipse(QPointF(7.4, 6.8), 0.9, 0.9);
        QPainterPath mtn;
        mtn.moveTo(5.8, 11.6);
        mtn.lineTo(8.2, 8.8);
        mtn.lineTo(10.0, 10.6);
        mtn.lineTo(11.3, 9.3);
        mtn.lineTo(12.4, 11.6);
        p.drawPath(mtn);
        break;
    }
    case MenuIcon::SaveImage:
        p.drawLine(QPointF(8.0, 2.6), QPointF(8.0, 10.2));
        p.drawLine(QPointF(5.2, 7.6), QPointF(8.0, 10.4));
        p.drawLine(QPointF(10.8, 7.6), QPointF(8.0, 10.4));
        p.drawLine(QPointF(3.0, 11.2), QPointF(3.0, 13.4));
        p.drawLine(QPointF(3.0, 13.4), QPointF(13.0, 13.4));
        p.drawLine(QPointF(13.0, 13.4), QPointF(13.0, 11.2));
        break;
    case MenuIcon::Rename: {
        QPainterPath path;
        path.moveTo(3.0, 13.0);
        path.lineTo(5.6, 12.2);
        path.lineTo(12.6, 5.2);
        path.lineTo(10.8, 3.4);
        path.lineTo(3.8, 10.4);
        path.closeSubpath();
        p.drawPath(path);
        p.drawLine(QPointF(9.2, 5.0), QPointF(11.0, 6.8));
        break;
    }
    case MenuIcon::ResetName:
        p.drawArc(QRectF(3.0, 3.0, 10.0, 10.0), 40 * 16, 290 * 16);
        p.drawLine(QPointF(12.2, 3.2), QPointF(12.5, 6.5));
        p.drawLine(QPointF(9.4, 6.0), QPointF(12.5, 6.5));
        break;
    case MenuIcon::NewTab:
        p.drawRoundedRect(QRectF(2.5, 3.0, 11.0, 10.0), 2.0, 2.0);
        p.drawLine(QPointF(8.0, 5.5), QPointF(8.0, 10.5));
        p.drawLine(QPointF(5.5, 8.0), QPointF(10.5, 8.0));
        break;
    case MenuIcon::Duplicate:
        p.drawRoundedRect(QRectF(2.5, 4.5, 8.0, 8.5), 1.6, 1.6);
        p.drawRoundedRect(QRectF(5.5, 2.5, 8.0, 8.5), 1.6, 1.6);
        break;
    case MenuIcon::SplitRight:
        p.drawRoundedRect(QRectF(2.2, 2.8, 11.6, 10.4), 1.8, 1.8);
        p.drawLine(QPointF(8.0, 2.8), QPointF(8.0, 13.2));
        break;
    case MenuIcon::SplitDown:
        p.drawRoundedRect(QRectF(2.2, 2.8, 11.6, 10.4), 1.8, 1.8);
        p.drawLine(QPointF(2.2, 8.0), QPointF(13.8, 8.0));
        break;
    case MenuIcon::Rearrange:
        p.drawRoundedRect(QRectF(2.5, 2.5, 4.5, 4.5), 1.0, 1.0);
        p.drawRoundedRect(QRectF(9.0, 2.5, 4.5, 4.5), 1.0, 1.0);
        p.drawRoundedRect(QRectF(2.5, 9.0, 4.5, 4.5), 1.0, 1.0);
        p.drawRoundedRect(QRectF(9.0, 9.0, 4.5, 4.5), 1.0, 1.0);
        break;
    case MenuIcon::Palette:
        p.drawEllipse(QRectF(2.4, 2.4, 11.2, 11.2));
        p.setBrush(accent);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(6.2, 6.0), 1.15, 1.15);
        p.drawEllipse(QPointF(9.8, 5.8), 1.15, 1.15);
        p.drawEllipse(QPointF(5.8, 9.6), 1.15, 1.15);
        p.drawEllipse(QPointF(10.0, 9.8), 1.15, 1.15);
        break;
    case MenuIcon::Config:
        p.drawLine(QPointF(2.5, 4.5), QPointF(13.5, 4.5));
        p.drawLine(QPointF(2.5, 8.0), QPointF(13.5, 8.0));
        p.drawLine(QPointF(2.5, 11.5), QPointF(13.5, 11.5));
        p.setBrush(accent);
        p.drawEllipse(QPointF(6.0, 4.5), 1.3, 1.3);
        p.drawEllipse(QPointF(10.5, 8.0), 1.3, 1.3);
        p.drawEllipse(QPointF(5.5, 11.5), 1.3, 1.3);
        break;
    case MenuIcon::Help:
        p.drawEllipse(QPointF(8.0, 8.0), 5.6, 5.6);
        p.drawArc(QRectF(6.1, 4.6, 3.8, 3.2), 180 * 16, -210 * 16);
        p.drawLine(QPointF(8.0, 8.1), QPointF(8.0, 9.3));
        p.setBrush(accent);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(8.0, 11.4), 0.95, 0.95);
        break;
    case MenuIcon::DockPane:
        p.drawRoundedRect(QRectF(2.2, 2.8, 11.6, 10.4), 1.8, 1.8);
        p.drawLine(QPointF(9.4, 2.8), QPointF(9.4, 13.2));
        p.drawLine(QPointF(10.9, 5.6), QPointF(12.3, 5.6));
        p.drawLine(QPointF(10.9, 8.0), QPointF(12.3, 8.0));
        p.drawLine(QPointF(10.9, 10.4), QPointF(12.3, 10.4));
        break;
    case MenuIcon::Update:
        p.drawArc(QRectF(2.6, 2.6, 10.8, 10.8), 40 * 16, 280 * 16);
        p.drawLine(QPointF(12.0, 2.8), QPointF(12.6, 5.8));
        p.drawLine(QPointF(9.6, 5.4), QPointF(12.6, 5.8));
        p.drawLine(QPointF(8.0, 5.4), QPointF(8.0, 10.4));
        p.drawLine(QPointF(6.2, 8.6), QPointF(8.0, 10.6));
        p.drawLine(QPointF(9.8, 8.6), QPointF(8.0, 10.6));
        break;
    case MenuIcon::ResetTerminal:
        p.drawArc(QRectF(2.8, 2.8, 10.4, 10.4), 60 * 16, 260 * 16);
        p.drawLine(QPointF(8.0, 2.0), QPointF(8.0, 5.2));
        p.drawLine(QPointF(8.0, 2.0), QPointF(11.0, 3.4));
        break;
    case MenuIcon::CloseTab:
        p.drawRoundedRect(QRectF(2.5, 2.5, 11.0, 11.0), 2.4, 2.4);
        p.drawLine(QPointF(5.6, 5.6), QPointF(10.4, 10.4));
        p.drawLine(QPointF(10.4, 5.6), QPointF(5.6, 10.4));
        break;
    case MenuIcon::WorkspaceSetup:
        p.drawRoundedRect(QRectF(2.2, 2.6, 11.6, 10.8), 1.8, 1.8);
        p.drawLine(QPointF(7.2, 2.6), QPointF(7.2, 13.4));
        p.drawLine(QPointF(7.2, 8.2), QPointF(13.8, 8.2));
        break;
    case MenuIcon::SavedCommands:
        p.drawRoundedRect(QRectF(2.2, 2.8, 11.6, 10.4), 1.8, 1.8);
        p.drawLine(QPointF(4.8, 6.2), QPointF(7.2, 8.0));
        p.drawLine(QPointF(7.2, 8.0), QPointF(4.8, 9.8));
        p.drawLine(QPointF(8.4, 9.8), QPointF(11.4, 9.8));
        break;
    case MenuIcon::Bookmark: {
        QPainterPath bm;
        bm.moveTo(4.4, 2.6);
        bm.lineTo(11.6, 2.6);
        bm.lineTo(11.6, 13.4);
        bm.lineTo(8.0, 10.4);
        bm.lineTo(4.4, 13.4);
        bm.closeSubpath();
        p.drawPath(bm);
        break;
    }
    case MenuIcon::Launch: {
        QPainterPath tri;
        tri.moveTo(4.4, 3.2);
        tri.lineTo(12.6, 8.0);
        tri.lineTo(4.4, 12.8);
        tri.closeSubpath();
        p.drawPath(tri);
        break;
    }
    }

    return QIcon(pm);
}

inline QString solarForgeMenuStyleSheet() {
    return QStringLiteral(
        "QMenu {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2A2832, stop:1 #1C1B22);"
        "  color: #F0EFF6;"
        "  border: 1px solid #49453E;"
        "  border-top: 2px solid %1;"
        "  border-radius: 10px;"
        "  padding: 6px 5px;"
        "  font-size: 12.5px;"
        "}"
        "QMenu::item {"
        "  padding: 6px 26px 6px 12px;"
        "  margin: 1px 2px;"
        "  border-radius: 7px;"
        "  border: 1px solid transparent;"
        "  background: transparent;"
        "}"
        "QMenu::item:selected {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
        "    stop:0 rgba(255, 211, 0, 48), stop:0.65 rgba(255, 152, 0, 34), stop:1 rgba(255, 61, 0, 24));"
        "  color: %1;"
        "  border: 1px solid rgba(255, 211, 0, 120);"
        "}"
        "QMenu::item:disabled {"
        "  color: #676A7C;"
        "}"
        "QMenu::icon {"
        "  padding-left: 6px;"
        "}"
        "QMenu::indicator {"
        "  width: 10px;"
        "  height: 10px;"
        "  margin-left: 6px;"
        "  border-radius: 5px;"
        "  border: 1px solid #57524B;"
        "  background: transparent;"
        "}"
        "QMenu::indicator:checked {"
        "  background: %1;"
        "  border: 1px solid %1;"
        "}"
        "QMenu::separator {"
        "  height: 1px;"
        "  margin: 5px 10px;"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0,"
        "    stop:0 transparent, stop:0.25 rgba(255, 211, 0, 58), stop:0.75 rgba(255, 152, 0, 48), stop:1 transparent);"
        "}"
        "QMenu::right-arrow {"
        "  width: 10px;"
        "  height: 10px;"
        "  right: 8px;"
        "}"
    ).arg(QString::fromLatin1(kGoldHex));
}

inline void styleSolarForgeMenu(QMenu *menu) {
    if (!menu) {
        return;
    }
    menu->setAttribute(Qt::WA_TranslucentBackground);
    menu->setWindowFlags(menu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    menu->setStyleSheet(solarForgeMenuStyleSheet());
}

inline void popupSolarForgeMenuAnimated(QMenu *menu, const QPoint &globalPos) {
    if (!menu) {
        return;
    }
#if defined(Q_OS_WIN)
    // Native windowOpacity avoids QGraphicsOpacityEffect crashes on Win32 layered QMenu popups
    menu->setWindowOpacity(0.0);
    menu->popup(globalPos);

    auto *fade = new QPropertyAnimation(menu, "windowOpacity", menu);
    fade->setDuration(115);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
#else
    auto *fx = new QGraphicsOpacityEffect(menu);
    fx->setOpacity(0.0);
    menu->setGraphicsEffect(fx);
    menu->popup(globalPos);

    auto *fade = new QPropertyAnimation(fx, "opacity", menu);
    fade->setDuration(115);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    const QPointer<QMenu> guard(menu);
    QObject::connect(fade, &QPropertyAnimation::finished, menu, [guard]() {
        if (guard) {
            // Defer removal so QPropertyAnimation finishes unwinding before fx is destroyed
            QTimer::singleShot(0, guard.data(), [guard]() {
                if (guard) {
                    guard->setGraphicsEffect(nullptr);
                }
            });
        }
    });
    fade->start(QAbstractAnimation::DeleteWhenStopped);
#endif
}

} // namespace GhosttyUnionTheme
