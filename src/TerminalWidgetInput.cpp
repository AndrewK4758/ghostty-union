#include "TerminalWidget.h"
#include "CommandFilter.h"
#include "ContextMenuBuilder.h"
#include "GhosttyThemeLoader.h"
#include "KeyMap.h"
#include "MobileHandoffController.h"
#include "PaneCommandOverlay.h"
#include "TerminalBackend.h"
#include "TerminalGlyphPainter.h"
#include "TerminalSearchBar.h"
#include "Theme.h"
#include "WorkspaceRegistry.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEasingCurve>
#include <QEvent>
#include <QFileDialog>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace GhosttyUnionGlyphPainter;

namespace {

struct PasteContext {
    QByteArray text;
};

bool pasteMimeReader(void *userdata, GhosttyString /*mime*/, GhosttyWriter writer) {
    const auto *ctx = static_cast<PasteContext *>(userdata);
    if (!ctx || ctx->text.isEmpty()) {
        return true;
    }
    return writer.write(writer.userdata,
                        reinterpret_cast<const uint8_t *>(ctx->text.constData()),
                        static_cast<size_t>(ctx->text.size()));
}


Qt::CursorShape mapGhosttyMouseShape(GhosttyMouseShape shape) {
    switch (shape) {
    case GHOSTTY_MOUSE_SHAPE_DEFAULT:
    case GHOSTTY_MOUSE_SHAPE_CONTEXT_MENU:
    case GHOSTTY_MOUSE_SHAPE_ZOOM_IN:
    case GHOSTTY_MOUSE_SHAPE_ZOOM_OUT:
        return Qt::ArrowCursor;
    case GHOSTTY_MOUSE_SHAPE_HELP:
        return Qt::WhatsThisCursor;
    case GHOSTTY_MOUSE_SHAPE_POINTER:
        return Qt::PointingHandCursor;
    case GHOSTTY_MOUSE_SHAPE_PROGRESS:
        return Qt::BusyCursor;
    case GHOSTTY_MOUSE_SHAPE_WAIT:
        return Qt::WaitCursor;
    case GHOSTTY_MOUSE_SHAPE_CELL:
    case GHOSTTY_MOUSE_SHAPE_CROSSHAIR:
        return Qt::CrossCursor;
    case GHOSTTY_MOUSE_SHAPE_TEXT:
    case GHOSTTY_MOUSE_SHAPE_VERTICAL_TEXT:
        return Qt::IBeamCursor;
    case GHOSTTY_MOUSE_SHAPE_ALIAS:
        return Qt::DragLinkCursor;
    case GHOSTTY_MOUSE_SHAPE_COPY:
        return Qt::DragCopyCursor;
    case GHOSTTY_MOUSE_SHAPE_MOVE:
    case GHOSTTY_MOUSE_SHAPE_ALL_SCROLL:
        return Qt::SizeAllCursor;
    case GHOSTTY_MOUSE_SHAPE_NO_DROP:
    case GHOSTTY_MOUSE_SHAPE_NOT_ALLOWED:
        return Qt::ForbiddenCursor;
    case GHOSTTY_MOUSE_SHAPE_GRAB:
        return Qt::OpenHandCursor;
    case GHOSTTY_MOUSE_SHAPE_GRABBING:
        return Qt::ClosedHandCursor;
    case GHOSTTY_MOUSE_SHAPE_COL_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_E_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_W_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_EW_RESIZE:
        return Qt::SizeHorCursor;
    case GHOSTTY_MOUSE_SHAPE_ROW_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_N_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_S_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_NS_RESIZE:
        return Qt::SizeVerCursor;
    case GHOSTTY_MOUSE_SHAPE_NE_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_SW_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_NESW_RESIZE:
        return Qt::SizeBDiagCursor;
    case GHOSTTY_MOUSE_SHAPE_NW_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_SE_RESIZE:
    case GHOSTTY_MOUSE_SHAPE_NWSE_RESIZE:
        return Qt::SizeFDiagCursor;
    default:
        return Qt::IBeamCursor;
    }
}


} // namespace

void TerminalWidget::setBroadcastActive(bool active) {
    if (m_broadcastActive == active) {
        return;
    }
    m_broadcastActive = active;
    update();
}

void TerminalWidget::sendBroadcastBytes(const QByteArray &bytes) {
    if (isMobileLeased() || bytes.isEmpty()) {
        return;
    }
    ensureShellSpawned();
    flushPtyBytes(reinterpret_cast<const uint8_t *>(bytes.constData()), static_cast<size_t>(bytes.size()));
}

bool TerminalWidget::executeTerminalAction(GhosttyUnionKeybinds::ActionId action) {
    using A = GhosttyUnionKeybinds::ActionId;
    switch (action) {
    case A::Copy:
        copySelection();
        return true;
    case A::Paste:
        pasteClipboard(false);
        return true;
    case A::SoftResetTerminal:
        softResetTerminalModes();
        return true;
    case A::JumpPromptPrev:
    case A::JumpPromptNext:
        if (m_terminal) {
            const GhosttyTerminalScrollViewport sb{
                .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA_PROMPT,
                .value = {.delta_prompt = (action == A::JumpPromptPrev) ? -1 : 1},
            };
            ghostty_terminal_scroll_viewport(m_terminal, sb);
            updateRenderState(false);
            if (m_commandOverlay) {
                m_commandOverlay->updateHoverRow(std::nullopt, true);
                m_commandOverlay->syncGeometry();
            }
            update();
        }
        return true;
    case A::ScrollPageUp:
    case A::ScrollPageDown:
        if (m_terminal) {
            const intptr_t step = static_cast<intptr_t>(std::max<uint16_t>(1, m_rows / 2));
            const GhosttyTerminalScrollViewport sb{
                .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA,
                .value = {.delta = (action == A::ScrollPageUp) ? -step : step},
            };
            ghostty_terminal_scroll_viewport(m_terminal, sb);
            updateRenderState(false);
            if (m_commandOverlay) {
                m_commandOverlay->updateHoverRow(std::nullopt, true);
                m_commandOverlay->syncGeometry();
            }
            update();
        }
        return true;
    case A::ZoomIn:
        zoomIn();
        return true;
    case A::ZoomOut:
        zoomOut();
        return true;
    case A::ZoomReset:
        zoomReset();
        return true;
    case A::WordErase: {
        if (isMobileLeased()) {
            return true;
        }
        ensureShellSpawned();
        constexpr uint8_t wordErase = 0x17;
        flushPtyBytes(&wordErase, 1);
        Q_EMIT userInputProduced(QByteArray(1, static_cast<char>(wordErase)));
        return true;
    }
    case A::Find:
        openSearchBar();
        return true;
    default:
        return false;
    }
}

void TerminalWidget::keyPressEvent(QKeyEvent *event) {
    if (m_splitDragging && event->key() == Qt::Key_Escape) {
        m_splitDragArmed = false;
        m_splitDragging = false;
        refreshMouseCursor();
        update();
        Q_EMIT splitDragCancelled(this);
        event->accept();
        return;
    }

    // Standalone fallback when not hosted in MainWindow (which owns unified qApp dispatch).
    const QWidget *top = window();
    if (m_config && (!top || top->objectName() != QLatin1String("GhosttyUnionMainWindow"))) {
        if (const auto actionOpt = m_config->keybinds.matchKeyEvent(event)) {
            if (executeTerminalAction(*actionOpt)) {
                event->accept();
                return;
            }
        }
    }

    if (m_mouseInside) {
        Qt::KeyboardModifiers hoverMods = event->modifiers();
        if (event->key() == Qt::Key_Control) {
            hoverMods |= Qt::ControlModifier;
        } else if (event->key() == Qt::Key_Shift) {
            hoverMods |= Qt::ShiftModifier;
        } else if (event->key() == Qt::Key_Alt) {
            hoverMods |= Qt::AltModifier;
        } else if (event->key() == Qt::Key_Meta) {
            hoverMods |= Qt::MetaModifier;
        }
        updateHoveredLink(m_lastMousePos, hoverMods);
    }

    sendKeyToPty(event, event->isAutoRepeat() ? GHOSTTY_KEY_ACTION_REPEAT : GHOSTTY_KEY_ACTION_PRESS);
    event->accept();
}

void TerminalWidget::keyReleaseEvent(QKeyEvent *event) {
    if (m_mouseInside) {
        Qt::KeyboardModifiers hoverMods = event->modifiers();
        if (!event->isAutoRepeat()) {
            if (event->key() == Qt::Key_Control) {
                hoverMods &= ~Qt::ControlModifier;
            } else if (event->key() == Qt::Key_Shift) {
                hoverMods &= ~Qt::ShiftModifier;
            } else if (event->key() == Qt::Key_Alt) {
                hoverMods &= ~Qt::AltModifier;
            } else if (event->key() == Qt::Key_Meta) {
                hoverMods &= ~Qt::MetaModifier;
            }
        }
        updateHoveredLink(m_lastMousePos, hoverMods);
    }
    sendKeyToPty(event, GHOSTTY_KEY_ACTION_RELEASE);
    event->accept();
}

void TerminalWidget::sendKeyToPty(const QKeyEvent *event, GhosttyKeyAction action) {
    if (isMobileLeased()) {
        return;
    }
    ensureShellSpawned();
    if (!m_terminal || !m_keyEncoder || !m_keyEvent || (!hasActivePty() && !m_ptyOutputSpy)) {
        return;
    }

    // Snap viewport back to active area on key input (except pure modifiers)
    const GhosttyKey ghosttyKey = GhosttyUnionKeyMap::mapQtKey(event);
    if (action != GHOSTTY_KEY_ACTION_RELEASE && !GhosttyUnionKeyMap::isModifierKey(ghosttyKey)) {
        bool activeVp = true;
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_VIEWPORT_ACTIVE, &activeVp);
        if (!activeVp) {
            constexpr GhosttyTerminalScrollViewport bottom{.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM, .value = {}};
            ghostty_terminal_scroll_viewport(m_terminal, bottom);
            updateRenderState(false);
            update();
        }
    }

    ghostty_key_encoder_set_from_terminal(m_keyEncoder, m_terminal);

    QByteArray utf8Storage;
    GhosttyUnionKeyMap::populateGhosttyKeyEvent(m_keyEvent, event, action, utf8Storage);

    uint8_t outBuf[256];
    size_t written = 0;
    const GhosttyResult res = ghostty_key_encoder_encode(m_keyEncoder, m_keyEvent, outBuf, sizeof(outBuf), &written);
    if (res == GHOSTTY_SUCCESS && written > 0) {
        flushPtyBytes(outBuf, written);
        Q_EMIT userInputProduced(QByteArray(reinterpret_cast<const char *>(outBuf), static_cast<qsizetype>(written)));
    }
}

bool TerminalWidget::cellPointAt(const QPointF &pos, uint16_t &colOut, uint16_t &rowOut) const {
    if (m_cols == 0 || m_rows == 0) {
        return false;
    }
    const int xPx = static_cast<int>(pos.x()) - m_padX;
    const int yPx = static_cast<int>(pos.y()) - m_padY;
    colOut = static_cast<uint16_t>(std::clamp(xPx / m_cellWidth, 0, m_cols - 1));
    rowOut = static_cast<uint16_t>(std::clamp(yPx / m_cellHeight, 0, m_rows - 1));
    return true;
}

bool TerminalWidget::strictCellAt(const QPointF &pos, uint16_t &colOut, uint16_t &rowOut) const {
    if (m_cols == 0 || m_rows == 0 || m_cellWidth <= 0 || m_cellHeight <= 0) {
        return false;
    }
    const int xPx = static_cast<int>(std::floor(pos.x())) - m_padX;
    const int yPx = static_cast<int>(std::floor(pos.y())) - m_padY;
    if (xPx < 0 || yPx < 0 ||
        xPx >= static_cast<int>(m_cols) * m_cellWidth ||
        yPx >= static_cast<int>(m_rows) * m_cellHeight) {
        return false;
    }
    colOut = static_cast<uint16_t>(xPx / m_cellWidth);
    rowOut = static_cast<uint16_t>(yPx / m_cellHeight);
    return true;
}

bool TerminalWidget::hasScrollbar() const {
    return m_terminal != nullptr && m_scrollbar.total > m_scrollbar.len &&
           m_scrollbar.total > 0 && height() > 2 * kScrollbarMarginY;
}

bool TerminalWidget::isInScrollbarZone(const QPointF &pos) const {
    return hasScrollbar() &&
           pos.x() >= static_cast<qreal>(width() - kScrollbarHitWidth) &&
           pos.x() <= static_cast<qreal>(width()) &&
           pos.y() >= 0.0 &&
           pos.y() <= static_cast<qreal>(height());
}

QRectF TerminalWidget::splitGripRect() const {
    return {(static_cast<qreal>(width()) - 44.0) * 0.5, 3.0, 44.0, 7.0};
}

bool TerminalWidget::isInSplitGripZone(const QPointF &pos) const {
    if (!m_splitRearrangeable || width() < 96) {
        return false;
    }
    constexpr qreal half = 28.0;
    const qreal mid = static_cast<qreal>(width()) * 0.5;
    return pos.x() >= (mid - half) && pos.x() <= (mid + half) &&
           pos.y() >= 0.0 && pos.y() <= 14.0;
}

bool TerminalWidget::isNearSplitGripZone(const QPointF &pos) const {
    if (!m_splitRearrangeable || !m_mouseInside || width() < 96) {
        return false;
    }
    constexpr qreal half = 80.0;
    const qreal mid = static_cast<qreal>(width()) * 0.5;
    return pos.x() >= (mid - half) && pos.x() <= (mid + half) &&
           pos.y() >= 0.0 && pos.y() <= 32.0;
}

bool TerminalWidget::computeScrollbarGeometry(QRectF &trackRectOut, QRectF &thumbRectOut) const {
    if (!hasScrollbar()) {
        return false;
    }
    constexpr auto trackTop = static_cast<qreal>(kScrollbarMarginY);
    const qreal trackH = std::max(1.0, static_cast<qreal>(height() - 2 * kScrollbarMarginY));
    const uint64_t maxOffset = m_scrollbar.total - m_scrollbar.len;
    const qreal ratioLen = static_cast<qreal>(m_scrollbar.len) / static_cast<qreal>(m_scrollbar.total);
    const qreal minThumbH = std::min(trackH, 24.0);
    const qreal thumbH = std::clamp(trackH * ratioLen, minThumbH, trackH);
    const qreal travel = std::max(0.0, trackH - thumbH);
    const qreal frac = (maxOffset > 0)
                           ? std::clamp(static_cast<qreal>(m_scrollbar.offset) / static_cast<qreal>(maxOffset),
                                        0.0, 1.0)
                           : 0.0;
    const qreal thumbY = trackTop + travel * frac;

    const qreal hoverT = m_scrollbarDragging ? 1.0 : m_scrollbarHoverProgress;
    const qreal barW = 4.0 + 4.0 * hoverT;
    const qreal rightInset = 3.0 - 1.0 * hoverT;
    const qreal barX = static_cast<qreal>(width()) - rightInset - barW;

    trackRectOut = QRectF(static_cast<qreal>(width()) - 10.0, trackTop, 8.0, trackH);
    thumbRectOut = QRectF(barX, thumbY, barW, thumbH);
    return true;
}

void TerminalWidget::scrollViewportToThumbTop(qreal desiredThumbTop) {
    QRectF trackRect;
    QRectF thumbRect;
    if (!computeScrollbarGeometry(trackRect, thumbRect)) {
        return;
    }
    const uint64_t maxOffset = m_scrollbar.total - m_scrollbar.len;
    if (maxOffset == 0) {
        return;
    }

    const qreal travel = std::max(0.0, trackRect.height() - thumbRect.height());
    const uint64_t targetRow = [&]() -> uint64_t {
        if (travel <= 0.5) {
            return (desiredThumbTop <= trackRect.top()) ? 0 : maxOffset;
        }
        const qreal frac = std::clamp((desiredThumbTop - trackRect.top()) / travel, 0.0, 1.0);
        return static_cast<uint64_t>(std::llround(frac * static_cast<qreal>(maxOffset)));
    }();
    if (targetRow == m_scrollbar.offset) {
        return;
    }

    const GhosttyTerminalScrollViewport sb = [&]() {
        if (targetRow == 0) {
            return GhosttyTerminalScrollViewport{.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_TOP, .value = {}};
        }
        if (targetRow >= maxOffset) {
            return GhosttyTerminalScrollViewport{.tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM, .value = {}};
        }
        return GhosttyTerminalScrollViewport{
            .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_ROW,
            .value = {.row = static_cast<size_t>(targetRow)},
        };
    }();

    ghostty_terminal_scroll_viewport(m_terminal, sb);
    updateRenderState(false);
    if (m_commandOverlay) {
        m_commandOverlay->updateHoverRow(std::nullopt, true);
        m_commandOverlay->syncGeometry();
    }
    update();
}

void TerminalWidget::animateScrollbarHover(qreal target) {
    if (!m_scrollbarHoverAnim) {
        m_scrollbarHoverProgress = target;
        update();
        return;
    }
    m_scrollbarHoverAnim->stop();
    m_scrollbarHoverAnim->setStartValue(m_scrollbarHoverProgress);
    m_scrollbarHoverAnim->setEndValue(target);
    m_scrollbarHoverAnim->start();
}

void TerminalWidget::animateSplitGrip(qreal target) {
    if (!m_splitGripAnim) {
        m_splitGripProgress = target;
        update();
        return;
    }
    m_splitGripAnim->stop();
    m_splitGripAnim->setStartValue(m_splitGripProgress);
    m_splitGripAnim->setEndValue(target);
    m_splitGripAnim->start();
}

void TerminalWidget::updateScrollbarHoverState(const QPointF &pos) {
    const bool hovered = isInScrollbarZone(pos);
    if (hovered != m_scrollbarHovered) {
        m_scrollbarHovered = hovered;
        animateScrollbarHover((m_scrollbarHovered || m_scrollbarDragging) ? 1.0 : 0.0);
    }
    refreshMouseCursor();
}

void TerminalWidget::clearHoveredLink() {
    if (m_hoveredLink.isValid() || m_hoveredImage.isValid()) {
        m_hoveredLink = {};
        m_hoveredImage = {};
        refreshMouseCursor();
        update();
    }
}

void TerminalWidget::updateHoveredLink(const QPointF &pos, Qt::KeyboardModifiers mods) {
    const auto nonKeypadMods = mods & ~Qt::KeypadModifier;
    const bool ctrlOnly = (nonKeypadMods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::ControlModifier;

    GhosttyUnionLink::ResolvedLink resolved;
    HoveredImageInfo resolvedImg;
    uint16_t col = 0;
    uint16_t row = 0;
    if (m_terminal && m_mouseInside && ctrlOnly && !m_selecting && !m_scrollbarDragging &&
        !isInScrollbarZone(pos)) {
        if (strictCellAt(pos, col, row)) {
            resolved = GhosttyUnionLink::resolveAt(
                m_terminal, m_cols, m_rows, col, row, m_pwd, /*allowBareCwdFiles=*/true);
        }
        if (!resolved.isValid()) {
            resolvedImg = resolveImageAt(pos);
        }
    }

    bool linkChanged = (resolved.isValid() != m_hoveredLink.isValid());
    if (!linkChanged && resolved.isValid()) {
        linkChanged = !resolved.sameDestination(m_hoveredLink) ||
                      resolved.spans.size() != m_hoveredLink.spans.size() ||
                      (!resolved.spans.isEmpty() && !m_hoveredLink.spans.isEmpty() &&
                       (resolved.spans.first().row != m_hoveredLink.spans.first().row ||
                        resolved.spans.first().startCol != m_hoveredLink.spans.first().startCol));
    }
    const bool imgChanged = (resolvedImg.isValid() != m_hoveredImage.isValid()) ||
                            (resolvedImg.isValid() && !resolvedImg.sameTarget(m_hoveredImage));
    if (linkChanged || imgChanged) {
        m_hoveredLink = std::move(resolved);
        m_hoveredImage = resolvedImg;
        refreshMouseCursor();
        update();
    }
}

void TerminalWidget::refreshMouseCursor() {
    Qt::CursorShape desired = Qt::IBeamCursor;
    if (m_splitDragging) {
        desired = Qt::ClosedHandCursor;
    } else if (m_splitGripHovered) {
        desired = Qt::OpenHandCursor;
    } else if (m_scrollbarDragging || m_scrollbarHovered) {
        desired = Qt::ArrowCursor;
    } else if (m_hoveredLink.isValid() || m_hoveredImage.isValid()) {
        desired = Qt::PointingHandCursor;
    } else if (m_terminal) {
        GhosttyMouseShape shape = GHOSTTY_MOUSE_SHAPE_TEXT;
        if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_SHAPE, &shape) == GHOSTTY_SUCCESS) {
            desired = mapGhosttyMouseShape(shape);
        }
    }
    if (cursor().shape() != desired) {
        setCursor(desired);
    }
}

void TerminalWidget::activateLink(const GhosttyUnionLink::ResolvedLink &link) const {
    if (!link.isValid()) {
        return;
    }
    if (m_linkOpenHandler) {
        static_cast<void>(m_linkOpenHandler(link));
        return;
    }
    static_cast<void>(GhosttyUnionLink::openLink(link, m_config ? m_config->links : GhosttyUnionConfig::LinksConfig{}));
}

void TerminalWidget::setUnfocusedSplitDimmed(bool dimmed) {
    if (m_unfocusedSplitDimmed != dimmed) {
        m_unfocusedSplitDimmed = dimmed;
        update();
    }
}

void TerminalWidget::setActiveSplitAccent(bool active) {
    if (m_activeSplitAccent != active) {
        m_activeSplitAccent = active;
        update();
    }
}

void TerminalWidget::setSplitRearrangeable(bool rearrangeable) {
    if (m_splitRearrangeable == rearrangeable) {
        return;
    }
    m_splitRearrangeable = rearrangeable;
    if (!m_splitRearrangeable) {
        m_splitGripHovered = false;
        m_splitGripNear = false;
        m_splitDragArmed = false;
        m_splitDragging = false;
        animateSplitGrip(0.0);
        refreshMouseCursor();
    } else if (m_mouseInside) {
        m_splitGripHovered = isInSplitGripZone(m_lastMousePos);
        m_splitGripNear = isNearSplitGripZone(m_lastMousePos);
        animateSplitGrip((m_splitGripHovered || m_splitGripNear) ? 1.0 : 0.0);
        refreshMouseCursor();
    }
    update();
}

void TerminalWidget::setLinkOpenHandlerForTesting(LinkOpenHandler handler) {
    m_linkOpenHandler = std::move(handler);
}

void TerminalWidget::setPtyOutputSpyForTesting(std::function<void(const QByteArray &)> spy) {
    m_ptyOutputSpy = std::move(spy);
}

namespace {
QString formatTerminalPlainText(GhosttyTerminal terminal, const GhosttySelection *selection);

void restoreTerminalFocusAfterMenu(TerminalWidget *terminal) {
    if (!terminal) return;
    if (QWidget *win = terminal->window()) win->activateWindow();
    terminal->setFocus(Qt::OtherFocusReason);
    QTimer::singleShot(0, terminal, [self = QPointer<TerminalWidget>(terminal)]() {
        if (self) {
            if (QWidget *win = self->window()) win->activateWindow();
            self->setFocus(Qt::OtherFocusReason);
        }
    });
}
} // namespace

void TerminalWidget::showContextMenu(const QPointF &localPos, const QPoint &globalPos) {
    auto *menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("terminalContextMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    GhosttyUnionTheme::styleSolarForgeMenu(menu);

    const QColor goldCol(GhosttyUnionTheme::kGoldHex);
    const QColor cyanCol(GhosttyUnionTheme::kCyanHex);
    const QColor amberCol(GhosttyUnionTheme::kAmberHex);
    const QColor redCol(GhosttyUnionTheme::kRedOrangeHex);

    const HoveredImageInfo ctxImg = resolveImageAt(localPos);
    if (ctxImg.isValid()) {
        const uint32_t imgId = ctxImg.imageId;
        QAction *inspectImgAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::InspectImage, goldCol),
            QStringLiteral("Inspect Image (%1×%2)…\tCtrl+Click")
                .arg(ctxImg.sourcePixelWidth)
                .arg(ctxImg.sourcePixelHeight));
        connect(inspectImgAct, &QAction::triggered, this, [this, imgId]() {
            inspectKittyImage(imgId);
        });

        QAction *copyImgAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::CopyImage, cyanCol),
            QStringLiteral("Copy Image"));
        connect(copyImgAct, &QAction::triggered, this, [this, imgId]() {
            copyKittyImageToClipboard(imgId);
        });

        QAction *saveImgAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SaveImage, amberCol),
            QStringLiteral("Save Image As…"));
        connect(saveImgAct, &QAction::triggered, this, [this, imgId]() {
            const QString picturesDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
            const QString baseDir = picturesDir.isEmpty() ? m_pwd : picturesDir;
            const QString suggested = QDir(baseDir).filePath(
                QStringLiteral("ghostty-union-image-%1.png").arg(imgId));
            const QString target = QFileDialog::getSaveFileName(
                this,
                QStringLiteral("Save Terminal Image"),
                suggested,
                QStringLiteral("PNG Image (*.png);;WebP Image (*.webp);;JPEG Image (*.jpg *.jpeg)"));
            if (!target.isEmpty()) {
                saveKittyImageToFile(imgId, target);
            }
        });
        menu->addSeparator();
    }

    uint16_t col = 0;
    uint16_t row = 0;
    const bool hasCell = m_terminal && strictCellAt(localPos, col, row);
    GhosttyUnionLink::ResolvedLink ctxLink;
    if (hasCell) {
        ctxLink = GhosttyUnionLink::resolveAt(
            m_terminal, m_cols, m_rows, col, row, m_pwd, /*allowBareCwdFiles=*/true);
    }

    if (ctxLink.isValid()) {
        const QString openLabel = ctxLink.isLocalFile ? QStringLiteral("Open File") : QStringLiteral("Open Link");
        QAction *openAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::OpenLink, cyanCol),
            openLabel);
        connect(openAct, &QAction::triggered, this, [this, ctxLink]() {
            activateLink(ctxLink);
        });

        if (ctxLink.isLocalFile && m_handoffController &&
            m_handoffController->isCompiledWithHandoff() &&
            m_handoffController->isDaemonConnected()) {
            QAction *openOnPhoneAct = menu->addAction(
                GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::OpenLink, cyanCol),
                QStringLiteral("Open on Phone"));
            connect(openOnPhoneAct, &QAction::triggered, this, [this, ctxLink]() {
                if (m_handoffController) {
                    QString err;
                    (void)m_handoffController->sendFileToPhone(ctxLink.target, {}, &err);
                }
            });
        }

        const QString copyLabel = ctxLink.isLocalFile ? QStringLiteral("Copy File Path") : QStringLiteral("Copy Link Address");
        QAction *copyLinkAct = menu->addAction(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Copy, cyanCol),
            copyLabel);
        connect(copyLinkAct, &QAction::triggered, this, [ctxLink]() {
            if (QClipboard *cb = QApplication::clipboard()) {
                cb->setText(ctxLink.target, QClipboard::Clipboard);
            }
        });
        menu->addSeparator();
    }

    GhosttySelection activeSel{};
    const bool hasSelection = m_terminal &&
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_SELECTION, &activeSel) == GHOSTTY_SUCCESS;

    auto kbLabel = [this](const QString &base, GhosttyUnionKeybinds::ActionId act) {
        return m_config ? m_config->keybinds.formatMenuLabel(base, act) : base;
    };

    QAction *copyAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Copy, goldCol),
        kbLabel(QStringLiteral("Copy"), GhosttyUnionKeybinds::ActionId::Copy));
    copyAct->setEnabled(hasSelection);
    connect(copyAct, &QAction::triggered, this, &TerminalWidget::copySelection);

    const QClipboard *cb = QApplication::clipboard();
    const bool hasClipboardText = cb && !cb->text(QClipboard::Clipboard).isEmpty();
    QAction *pasteAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Paste, goldCol),
        kbLabel(QStringLiteral("Paste"), GhosttyUnionKeybinds::ActionId::Paste));
    pasteAct->setEnabled(hasClipboardText);
    connect(pasteAct, &QAction::triggered, this, [this]() { pasteClipboard(false); });

    auto logSelectionSaveDecision = [](const char *branch) {
        QTextStream(stderr) << "ghostty-union: seam_type=RULE_DIVERGENCE"
                            << " event_name=workspace.selection.save_decision"
                            << " branch_taken=" << branch << "\n";
    };
    if (hasSelection && m_workspaceRegistry && m_commandOverlay) {
        GhosttyPointCoordinate pStart{};
        GhosttyPointCoordinate pEnd{};
        const bool coordsOk =
            ghostty_terminal_point_from_grid_ref(
                m_terminal, &activeSel.start, GHOSTTY_POINT_TAG_SCREEN, &pStart) == GHOSTTY_SUCCESS &&
            ghostty_terminal_point_from_grid_ref(
                m_terminal, &activeSel.end, GHOSTTY_POINT_TAG_SCREEN, &pEnd) == GHOSTTY_SUCCESS;
        const uint32_t maxSingleLineRows = std::max<uint32_t>(
            32u,
            static_cast<uint32_t>(GhosttyUnionWorkspace::kMaxCommandLength) /
                    std::max<uint32_t>(1u, static_cast<uint32_t>(m_cols)) +
                4u);
        if (!coordsOk) {
            logSelectionSaveDecision("rejected_span_limit");
        } else {
            const uint32_t minY = std::min(pStart.y, pEnd.y);
            const uint32_t maxY = std::max(pStart.y, pEnd.y);
            const uint32_t rowSpan = (maxY - minY) + 1u;
            if ((activeSel.rectangle && pStart.y != pEnd.y) || rowSpan > maxSingleLineRows) {
                logSelectionSaveDecision("rejected_span_limit");
            } else {
                const QString rawSel = formatTerminalPlainText(m_terminal, &activeSel);
                bool rejectedSensitive = false;
                const auto val = GhosttyUnionWorkspace::validateSelectionForQuickSave(rawSel, &rejectedSensitive);
                if (!val.valid) {
                    logSelectionSaveDecision(rejectedSensitive ? "rejected_sensitive"
                                                               : "rejected_invalid_or_multiline");
                } else {
                    const bool alreadySaved = m_workspaceRegistry->isCommandSaved(
                        val.normalized, m_presetId, m_paneLabel);
                    logSelectionSaveDecision(alreadySaved ? "eligible_already_saved" : "eligible_unsaved");
                    QAction *saveSelAct = menu->addAction(
                        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Bookmark, goldCol),
                        alreadySaved ? QStringLiteral("Selection Already Saved")
                                     : QStringLiteral("Save Selection to Common Commands"));
                    saveSelAct->setObjectName(QStringLiteral("terminalSaveSelectionAction"));
                    saveSelAct->setEnabled(!alreadySaved);
                    if (!alreadySaved) {
                        connect(saveSelAct, &QAction::triggered, this, [this, cmd = val.normalized]() {
                            if (m_commandOverlay) {
                                m_commandOverlay->saveCommandToGlobal(cmd);
                            }
                            restoreTerminalFocusAfterMenu(this);
                        });
                    }
                }
            }
        }
    } else if (!hasSelection && hasCell && m_commandTracker && m_workspaceRegistry && m_commandOverlay) {
        GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
        const bool isPrimary =
            ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) == GHOSTTY_SUCCESS &&
            screen == GHOSTTY_TERMINAL_SCREEN_PRIMARY;
        if (isPrimary) {
            if (const auto match = m_commandTracker->trackedCommandAtViewportRow(row); match.has_value()) {
                const bool alreadySaved = m_workspaceRegistry->isCommandSaved(
                    match->normalizedCommand, m_presetId, m_paneLabel);
                QAction *saveRowAct = menu->addAction(
                    GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Bookmark, goldCol),
                    alreadySaved ? QStringLiteral("Already in Common Commands")
                                 : QStringLiteral("Save Command to Common Commands"));
                saveRowAct->setObjectName(QStringLiteral("terminalSaveTrackedCommandAction"));
                saveRowAct->setEnabled(!alreadySaved);
                if (!alreadySaved) {
                    connect(saveRowAct, &QAction::triggered, this, [this, cmd = match->normalizedCommand]() {
                        if (m_commandOverlay) {
                            m_commandOverlay->saveCommandToGlobal(cmd);
                        }
                        restoreTerminalFocusAfterMenu(this);
                    });
                }
            }
        }
    }

    menu->addSeparator();

    QAction *splitRightAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SplitRight, amberCol),
        kbLabel(QStringLiteral("Split Right"), GhosttyUnionKeybinds::ActionId::SplitRight));
    connect(splitRightAct, &QAction::triggered, this, [this]() {
        Q_EMIT splitRequested(Qt::Horizontal);
    });
    QAction *splitDownAct = menu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::SplitDown, amberCol),
        kbLabel(QStringLiteral("Split Down"), GhosttyUnionKeybinds::ActionId::SplitDown));
    connect(splitDownAct, &QAction::triggered, this, [this]() {
        Q_EMIT splitRequested(Qt::Vertical);
    });

    menu->addSeparator();

    QMenu *paneSplitsMenu = menu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rearrange, amberCol),
        QStringLiteral("Pane & Splits"));
    paneSplitsMenu->setObjectName(QStringLiteral("paneSplitsSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(paneSplitsMenu);

    const auto shellCatalog = GhosttyUnionShell::discoverProfiles(
        m_config ? GhosttyUnionConfig::buildShellDiscoveryContext(*m_config)
                 : GhosttyUnionShell::ShellDiscoveryContext{});
    const bool hasShellProfiles = !shellCatalog.visibleProfiles.isEmpty();
    if (hasShellProfiles) {
        QMenu *switchShellMenu = paneSplitsMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::NewTab, goldCol),
            QStringLiteral("Switch Pane Shell"));
        switchShellMenu->setObjectName(QStringLiteral("switchShellMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(switchShellMenu);
        auto *switchGroup = new QActionGroup(switchShellMenu);
        switchGroup->setExclusive(true);
        for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
            QAction *act = switchShellMenu->addAction(prof.displayName);
            act->setCheckable(true);
            act->setChecked(prof.id.compare(m_shellProfile.id, Qt::CaseInsensitive) == 0);
            act->setData(prof.id);
            switchGroup->addAction(act);
            connect(act, &QAction::triggered, this, [this, prof]() {
                if (m_shellProfile.id.compare(prof.id, Qt::CaseInsensitive) == 0 &&
                    m_shellProfile.program == prof.program &&
                    m_shellProfile.args == prof.args) {
                    return;
                }
                switchShellProfile(prof);
                setFocus();
            });
        }

        auto addSplitShellMenu = [&](const QString &title,
                                     const QString &objName,
                                     GhosttyUnionTheme::MenuIcon icon,
                                     Qt::Orientation orient) {
            QMenu *sub = paneSplitsMenu->addMenu(GhosttyUnionTheme::makeSolarForgeMenuIcon(icon, amberCol), title);
            sub->setObjectName(objName);
            GhosttyUnionTheme::styleSolarForgeMenu(sub);
            for (const GhosttyUnionShell::ShellProfile &prof : shellCatalog.visibleProfiles) {
                QAction *act = sub->addAction(prof.displayName);
                act->setData(prof.id);
                connect(act, &QAction::triggered, this, [this, orient, prof]() {
                    Q_EMIT splitWithProfileRequested(orient, prof);
                });
            }
        };
        addSplitShellMenu(QStringLiteral("Split Right With Shell"),
                          QStringLiteral("splitRightWithShellMenu"),
                          GhosttyUnionTheme::MenuIcon::SplitRight,
                          Qt::Horizontal);
        addSplitShellMenu(QStringLiteral("Split Down With Shell"),
                          QStringLiteral("splitDownWithShellMenu"),
                          GhosttyUnionTheme::MenuIcon::SplitDown,
                          Qt::Vertical);
    }

    if (m_splitRearrangeable) {
        if (hasShellProfiles) {
            paneSplitsMenu->addSeparator();
        }
        QMenu *rearrangeMenu = paneSplitsMenu->addMenu(
            GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rearrange, amberCol),
            QStringLiteral("Rearrange Split"));
        rearrangeMenu->setObjectName(QStringLiteral("rearrangeSplitMenu"));
        GhosttyUnionTheme::styleSolarForgeMenu(rearrangeMenu);
        QAction *mvLeft = rearrangeMenu->addAction(kbLabel(QStringLiteral("Move / Swap Left"), GhosttyUnionKeybinds::ActionId::MoveSplitLeft));
        connect(mvLeft, &QAction::triggered, this, [this]() { Q_EMIT moveSplitRequested(-1, 0); });
        QAction *mvRight = rearrangeMenu->addAction(kbLabel(QStringLiteral("Move / Swap Right"), GhosttyUnionKeybinds::ActionId::MoveSplitRight));
        connect(mvRight, &QAction::triggered, this, [this]() { Q_EMIT moveSplitRequested(1, 0); });
        QAction *mvUp = rearrangeMenu->addAction(kbLabel(QStringLiteral("Move / Swap Up"), GhosttyUnionKeybinds::ActionId::MoveSplitUp));
        connect(mvUp, &QAction::triggered, this, [this]() { Q_EMIT moveSplitRequested(0, -1); });
        QAction *mvDown = rearrangeMenu->addAction(kbLabel(QStringLiteral("Move / Swap Down"), GhosttyUnionKeybinds::ActionId::MoveSplitDown));
        connect(mvDown, &QAction::triggered, this, [this]() { Q_EMIT moveSplitRequested(0, 1); });

        rearrangeMenu->addSeparator();
        QAction *rotAct = rearrangeMenu->addAction(kbLabel(QStringLiteral("Rotate Split Orientation"), GhosttyUnionKeybinds::ActionId::RotateSplit));
        connect(rotAct, &QAction::triggered, this, &TerminalWidget::rotateSplitRequested);
        QAction *eqAct = rearrangeMenu->addAction(kbLabel(QStringLiteral("Equalize Splits"), GhosttyUnionKeybinds::ActionId::EqualizeSplits));
        connect(eqAct, &QAction::triggered, this, &TerminalWidget::equalizeSplitsRequested);
        QAction *detachAct = rearrangeMenu->addAction(QStringLiteral("Move Split to New Tab"));
        connect(detachAct, &QAction::triggered, this, &TerminalWidget::moveToNewTabRequested);

        rearrangeMenu->addSeparator();
        QAction *bcastAct = rearrangeMenu->addAction(
            kbLabel(QStringLiteral("Broadcast Input to All Panes"),
                    GhosttyUnionKeybinds::ActionId::ToggleBroadcastInput));
        bcastAct->setObjectName(QStringLiteral("broadcastInputAction"));
        bcastAct->setCheckable(true);
        bcastAct->setChecked(m_broadcastActive);
        connect(bcastAct, &QAction::triggered, this, &TerminalWidget::broadcastInputToggleRequested);
    }

    if (hasShellProfiles || m_splitRearrangeable) {
        paneSplitsMenu->addSeparator();
    }
    QAction *renameTabAct = paneSplitsMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Rename, goldCol),
        kbLabel(QStringLiteral("Rename Tab…"), GhosttyUnionKeybinds::ActionId::RenameTab));
    connect(renameTabAct, &QAction::triggered, this, &TerminalWidget::renameTabRequested);

    QMenu *terminalMenu = menu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, goldCol),
        QStringLiteral("Terminal"));
    terminalMenu->setObjectName(QStringLiteral("terminalSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(terminalMenu);

    QMenu *themeMenu = terminalMenu->addMenu(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::Palette, goldCol),
        QStringLiteral("Terminal Theme"));
    themeMenu->setObjectName(QStringLiteral("terminalThemeMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(themeMenu);
    auto *themeGroup = new QActionGroup(themeMenu);
    themeGroup->setExclusive(true);
    for (const auto *pal : GhosttyUnionTheme::kAllTerminalPalettes) {
        QAction *themeAct = themeMenu->addAction(QString::fromLatin1(pal->displayName));
        themeAct->setCheckable(true);
        themeAct->setChecked(m_customThemeName.isEmpty() && pal->id == m_themeId);
        themeGroup->addAction(themeAct);
        const auto targetId = pal->id;
        connect(themeAct, &QAction::triggered, this, [this, targetId]() {
            setTerminalTheme(targetId);
            Q_EMIT terminalThemeRequested(targetId);
        });
    }
    const QList<GhosttyUnionTheme::CustomThemeEntry> customThemes =
        GhosttyUnionTheme::discoverCustomThemes();
    if (!customThemes.isEmpty()) {
        themeMenu->addSeparator();
        for (const auto &entry : customThemes) {
            QAction *themeAct = themeMenu->addAction(entry.name);
            themeAct->setCheckable(true);
            themeAct->setChecked(!m_customThemeName.isEmpty() &&
                               m_customThemeName.compare(entry.name, Qt::CaseInsensitive) == 0);
            themeGroup->addAction(themeAct);
            connect(themeAct, &QAction::triggered, this, [this, entry]() {
                setCustomTerminalTheme(entry.name, entry.palette);
                Q_EMIT customTerminalThemeRequested(entry.name, entry.palette);
            });
        }
    }

    terminalMenu->addSeparator();

    QAction *findAct = terminalMenu->addAction(
        kbLabel(QStringLiteral("Find in Scrollback\u2026"), GhosttyUnionKeybinds::ActionId::Find));
    connect(findAct, &QAction::triggered, this, &TerminalWidget::openSearchBar);

    QAction *softResetAct = terminalMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetName, cyanCol),
        kbLabel(QStringLiteral("Reset Input Modes"), GhosttyUnionKeybinds::ActionId::SoftResetTerminal));
    connect(softResetAct, &QAction::triggered, this, &TerminalWidget::softResetTerminalModes);

    QAction *resetAct = terminalMenu->addAction(
        GhosttyUnionTheme::makeSolarForgeMenuIcon(GhosttyUnionTheme::MenuIcon::ResetTerminal, redCol),
        QStringLiteral("Clear / Reset Terminal"));
    connect(resetAct, &QAction::triggered, this, &TerminalWidget::resetTerminal);

    terminalMenu->addSeparator();
    QMenu *mobileMenu = terminalMenu->addMenu(QStringLiteral("Mobile Handoff"));
    mobileMenu->setObjectName(QStringLiteral("mobileHandoffSubMenu"));
    GhosttyUnionTheme::styleSolarForgeMenu(mobileMenu);
    if (isDaemonBacked() && isMobileLeased()) {
        QAction *pullAct = mobileMenu->addAction(QStringLiteral("Pull Back from Mobile"));
        connect(pullAct, &QAction::triggered, this, &TerminalWidget::requestPullBack);
    } else {
        QAction *sendAct = mobileMenu->addAction(
            isDaemonBacked() ? QStringLiteral("Send to Mobile")
                             : QStringLiteral("Send to Mobile\u2026"));
        connect(sendAct, &QAction::triggered, this, &TerminalWidget::requestSendToMobile);
    }
    QAction *pairAct = mobileMenu->addAction(QStringLiteral("Pair Mobile\u2026"));
    connect(pairAct, &QAction::triggered, this, &TerminalWidget::pairMobileRequested);

    const QPointer<TerminalWidget> selfGuard(this);
    GhosttyUnionMenus::SharedMenuCallbacks sharedCbs;
    sharedCbs.onOpenConfig = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->openConfigRequested(); };
    sharedCbs.onReloadConfig = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->reloadConfigRequested(); };
    sharedCbs.onCopyConfigPath = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->copyConfigPathRequested(); };
    sharedCbs.onOpenHelpGuide = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->openHelpGuideRequested(); };
    sharedCbs.onDockHelpGuide = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->dockHelpGuideRequested(); };
    sharedCbs.onCheckForUpdates = [selfGuard]() { if (selfGuard) Q_EMIT selfGuard->checkForUpdatesRequested(); };

    GhosttyUnionMenus::addConfigSubmenu(menu, m_config ? &m_config->keybinds : nullptr, sharedCbs);
    GhosttyUnionMenus::addHelpSubmenu(menu, sharedCbs);

    GhosttyUnionTheme::popupSolarForgeMenuAnimated(menu, globalPos);
}

void TerminalWidget::mousePressEvent(QMouseEvent *event) {
    setFocus(Qt::MouseFocusReason);
    Q_EMIT focused(this);

    m_lastMousePos = event->position();
    m_mouseInside = true;
    if (m_commandOverlay) {
        m_commandOverlay->updateHoverRow(std::nullopt, true);
    }

    if (isInScrollbarZone(event->position())) {
        if (event->button() == Qt::LeftButton) {
            QRectF trackRect;
            QRectF thumbRect;
            if (computeScrollbarGeometry(trackRect, thumbRect)) {
                const qreal py = event->position().y();
                m_scrollbarDragging = true;
                if (py >= thumbRect.top() - 2.0 && py <= thumbRect.bottom() + 2.0) {
                    m_scrollbarDragGrabOffset = py - thumbRect.top();
                } else {
                    m_scrollbarDragGrabOffset = thumbRect.height() * 0.5;
                    scrollViewportToThumbTop(py - m_scrollbarDragGrabOffset);
                }
                updateScrollbarHoverState(event->position());
                update();
            }
        }
        event->accept();
        return;
    }

    const auto nonKeypadMods = event->modifiers() & ~Qt::KeypadModifier;
    const bool ctrlAltDrag = (nonKeypadMods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) ==
                             (Qt::ControlModifier | Qt::AltModifier);
    if (m_splitRearrangeable && event->button() == Qt::LeftButton &&
        (isInSplitGripZone(event->position()) || ctrlAltDrag)) {
        m_splitDragArmed = true;
        m_splitDragging = false;
        m_splitDragStartPos = event->position();
        event->accept();
        return;
    }

    const bool ctrlOnly = (nonKeypadMods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::ControlModifier;
    if (event->button() == Qt::LeftButton && ctrlOnly && m_terminal) {
        uint16_t col = 0;
        uint16_t row = 0;
        if (strictCellAt(event->position(), col, row)) {
            const auto link = GhosttyUnionLink::resolveAt(
                m_terminal, m_cols, m_rows, col, row, m_pwd, /*allowBareCwdFiles=*/true);
            if (link.isValid()) {
                m_linkClickPending = true;
                m_pressedLink = link;
                m_pressPos = event->position();
                m_hoveredLink = link;
                m_hoveredImage = {};
                refreshMouseCursor();
                update();
                event->accept();
                return;
            }
        }
        const HoveredImageInfo imgHit = resolveImageAt(event->position());
        if (imgHit.isValid()) {
            m_imageClickPending = true;
            m_pressedImage = imgHit;
            m_pressPos = event->position();
            m_hoveredImage = imgHit;
            refreshMouseCursor();
            update();
            event->accept();
            return;
        }
    }

    const bool shiftBypass = event->modifiers().testFlag(Qt::ShiftModifier);
    bool tracking = false;
    if (!shiftBypass && m_terminal) {
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    }

    if (event->button() == Qt::RightButton && (!tracking || shiftBypass)) {
        showContextMenu(event->position(), event->globalPosition().toPoint());
        event->accept();
        return;
    }

    if (tracking && sendMouseToPty(event, GHOSTTY_MOUSE_ACTION_PRESS, event->button())) {
        return;
    }

    if (event->button() == Qt::MiddleButton) {
        pasteClipboard(true);
        return;
    }

    if (event->button() == Qt::LeftButton) {
        handleSelectionMousePress(event);
    }
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent *event) {
    m_lastMousePos = event->position();

    if (m_splitDragArmed && event->button() == Qt::LeftButton) {
        const bool wasDragging = m_splitDragging;
        m_splitDragArmed = false;
        m_splitDragging = false;
        m_splitGripHovered = isInSplitGripZone(event->position());
        m_splitGripNear = isNearSplitGripZone(event->position());
        animateSplitGrip((m_splitGripHovered || m_splitGripNear) ? 1.0 : 0.0);
        refreshMouseCursor();
        update();
        if (wasDragging) {
            Q_EMIT splitDragReleased(this, event->globalPosition().toPoint());
        }
        event->accept();
        return;
    }

    if (m_scrollbarDragging && event->button() == Qt::LeftButton) {
        m_scrollbarDragging = false;
        updateScrollbarHoverState(event->position());
        animateScrollbarHover(m_scrollbarHovered ? 1.0 : 0.0);
        update();
        event->accept();
        return;
    }

    if (m_imageClickPending && event->button() == Qt::LeftButton) {
        const HoveredImageInfo pressed = m_pressedImage;
        m_imageClickPending = false;
        m_pressedImage = {};
        const HoveredImageInfo released = resolveImageAt(event->position());
        if (released.isValid() && released.imageId == pressed.imageId) {
            inspectKittyImage(pressed.imageId);
        }
        updateHoveredLink(event->position(), event->modifiers());
        event->accept();
        return;
    }

    if (m_linkClickPending && event->button() == Qt::LeftButton) {
        const auto pressed = m_pressedLink;
        m_linkClickPending = false;
        m_pressedLink = {};

        uint16_t col = 0;
        uint16_t row = 0;
        if (m_terminal && strictCellAt(event->position(), col, row)) {
            const auto released = GhosttyUnionLink::resolveAt(
                m_terminal, m_cols, m_rows, col, row, m_pwd, /*allowBareCwdFiles=*/true);
            if (released.sameDestination(pressed)) {
                activateLink(pressed);
            }
        }
        updateHoveredLink(event->position(), event->modifiers());
        event->accept();
        return;
    }

    const bool shiftBypass = event->modifiers().testFlag(Qt::ShiftModifier);
    bool tracking = false;
    if (!shiftBypass && m_terminal) {
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    }

    if (tracking && !m_selecting && sendMouseToPty(event, GHOSTTY_MOUSE_ACTION_RELEASE, event->button())) {
        return;
    }

    if (event->button() == Qt::LeftButton && m_selecting) {
        handleSelectionMouseRelease(event);
    }
}

void TerminalWidget::mouseMoveEvent(QMouseEvent *event) {
    m_lastMousePos = event->position();
    m_mouseInside = true;

    if (m_splitDragArmed) {
        if (!event->buttons().testFlag(Qt::LeftButton)) {
            const bool wasDragging = m_splitDragging;
            m_splitDragArmed = false;
            m_splitDragging = false;
            m_splitGripHovered = isInSplitGripZone(event->position());
            m_splitGripNear = isNearSplitGripZone(event->position());
            refreshMouseCursor();
            update();
            if (wasDragging) {
                Q_EMIT splitDragCancelled(this);
            }
            return;
        }
        if (!m_splitDragging && (event->position() - m_splitDragStartPos).manhattanLength() > 5.0) {
            m_splitDragging = true;
            clearHoveredLink();
            refreshMouseCursor();
            update();
        }
        if (m_splitDragging) {
            Q_EMIT splitDragMoved(this, event->globalPosition().toPoint());
        }
        event->accept();
        return;
    }

    const bool gripHovered = isInSplitGripZone(event->position());
    const bool gripNear = isNearSplitGripZone(event->position());
    if (gripHovered != m_splitGripHovered || gripNear != m_splitGripNear) {
        m_splitGripHovered = gripHovered;
        m_splitGripNear = gripNear;
        animateSplitGrip((m_splitGripHovered || m_splitGripNear || m_splitDragging) ? 1.0 : 0.0);
        refreshMouseCursor();
        update();
    }

    if (m_scrollbarDragging) {
        if (!event->buttons().testFlag(Qt::LeftButton)) {
            m_scrollbarDragging = false;
            updateScrollbarHoverState(event->position());
            update();
            return;
        }
        scrollViewportToThumbTop(event->position().y() - m_scrollbarDragGrabOffset);
        event->accept();
        return;
    }

    if (m_imageClickPending) {
        if ((event->position() - m_pressPos).manhattanLength() > 6.0) {
            m_imageClickPending = false;
            m_pressedImage = {};
        } else {
            event->accept();
            return;
        }
    }

    if (m_linkClickPending) {
        if ((event->position() - m_pressPos).manhattanLength() > 6.0) {
            m_linkClickPending = false;
            m_pressedLink = {};
        } else {
            event->accept();
            return;
        }
    }

    updateScrollbarHoverState(event->position());
    if (m_scrollbarHovered && !m_selecting && event->buttons() == Qt::NoButton) {
        clearHoveredLink();
        if (m_commandOverlay) {
            m_commandOverlay->updateHoverRow(std::nullopt, true);
        }
        event->accept();
        return;
    }

    updateHoveredLink(event->position(), event->modifiers());

    const bool shiftBypass = event->modifiers().testFlag(Qt::ShiftModifier);
    bool tracking = false;
    if (!shiftBypass && m_terminal) {
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    }

    if (m_commandOverlay && m_commandTracker) {
        GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
        const bool isPrimary =
            m_terminal &&
            ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) == GHOSTTY_SUCCESS &&
            screen == GHOSTTY_TERMINAL_SCREEN_PRIMARY;
        const bool suppress = m_selecting || m_scrollbarDragging || m_splitDragging ||
                              m_scrollbarHovered || tracking || !isPrimary;
        std::optional<GhosttyUnionWorkspace::TrackedRowMatch> match;
        uint16_t hoverCol = 0;
        uint16_t hoverRow = 0;
        if (!suppress && strictCellAt(event->position(), hoverCol, hoverRow)) {
            match = m_commandTracker->trackedCommandAtViewportRow(hoverRow);
        }
        m_commandOverlay->updateHoverRow(std::move(match), suppress);
    }

    if (tracking && !m_selecting) {
        Qt::MouseButton pressedBtn = Qt::NoButton;
        if (event->buttons().testFlag(Qt::LeftButton)) {
            pressedBtn = Qt::LeftButton;
        } else if (event->buttons().testFlag(Qt::MiddleButton)) {
            pressedBtn = Qt::MiddleButton;
        } else if (event->buttons().testFlag(Qt::RightButton)) {
            pressedBtn = Qt::RightButton;
        }
        static_cast<void>(sendMouseToPty(event, GHOSTTY_MOUSE_ACTION_MOTION, pressedBtn));
        return;
    }

    if (m_selecting && event->buttons().testFlag(Qt::LeftButton)) {
        handleSelectionMouseMove(event);
    }
}

void TerminalWidget::leaveEvent(QEvent *event) {
    m_mouseInside = false;
    if (m_scrollbarHovered) {
        m_scrollbarHovered = false;
        animateScrollbarHover(m_scrollbarDragging ? 1.0 : 0.0);
    }
    if (m_splitGripHovered || m_splitGripNear) {
        m_splitGripHovered = false;
        m_splitGripNear = false;
        animateSplitGrip(m_splitDragging ? 1.0 : 0.0);
    }
    clearHoveredLink();
    if (m_commandOverlay && !rect().contains(mapFromGlobal(QCursor::pos()))) {
        m_commandOverlay->updateHoverRow(std::nullopt, true);
    }
    refreshMouseCursor();
    QWidget::leaveEvent(event);
}

void TerminalWidget::wheelEvent(QWheelEvent *event) {
    const int deltaY = event->angleDelta().y();
    if (deltaY == 0 || !m_terminal) {
        return;
    }

    bool tracking = false;
    if (!event->modifiers().testFlag(Qt::ShiftModifier)) {
        ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking);
    }

    if (tracking && !isMobileLeased() && m_mouseEncoder && m_mouseEvent) {
        ghostty_mouse_encoder_set_from_terminal(m_mouseEncoder, m_terminal);
        constexpr bool anyBtn = false;
        ghostty_mouse_encoder_set(m_mouseEncoder, GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &anyBtn);
        ghostty_mouse_event_set_action(m_mouseEvent, GHOSTTY_MOUSE_ACTION_PRESS);
        ghostty_mouse_event_set_button(m_mouseEvent, deltaY > 0 ? GHOSTTY_MOUSE_BUTTON_FOUR : GHOSTTY_MOUSE_BUTTON_FIVE);
        ghostty_mouse_event_set_mods(m_mouseEvent, GhosttyUnionKeyMap::mapQtModifiers(event->modifiers()));
        const QPointF p = event->position();
        ghostty_mouse_event_set_position(m_mouseEvent, GhosttyMousePosition{static_cast<float>(p.x()), static_cast<float>(p.y())});
        uint8_t buf[64];
        size_t len = 0;
        if (ghostty_mouse_encoder_encode(m_mouseEncoder, m_mouseEvent, buf, sizeof(buf), &len) == GHOSTTY_SUCCESS && len > 0) {
            flushPtyBytes(buf, len);
        }
        return;
    }

    const int lines = std::max(1, std::abs(deltaY) / 40);
    const GhosttyTerminalScrollViewport sb{
        .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA,
        .value = {.delta = deltaY > 0 ? -lines : lines},
    };
    ghostty_terminal_scroll_viewport(m_terminal, sb);
    updateRenderState(false);
    if (m_commandOverlay) {
        m_commandOverlay->updateHoverRow(std::nullopt, true);
        m_commandOverlay->syncGeometry();
    }
    update();
}

bool TerminalWidget::sendMouseToPty(const QMouseEvent *event, GhosttyMouseAction action, Qt::MouseButton qtBtn) const {
    if (isMobileLeased() || !m_terminal || !m_mouseEncoder || !m_mouseEvent) {
        return false;
    }

    ghostty_mouse_encoder_set_from_terminal(m_mouseEncoder, m_terminal);
    const bool anyPressed = event->buttons() != Qt::NoButton;
    ghostty_mouse_encoder_set(m_mouseEncoder, GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &anyPressed);

    ghostty_mouse_event_set_action(m_mouseEvent, action);
    const GhosttyMouseButton gb = GhosttyUnionKeyMap::mapQtMouseButton(qtBtn);
    if (gb != GHOSTTY_MOUSE_BUTTON_UNKNOWN) {
        ghostty_mouse_event_set_button(m_mouseEvent, gb);
    } else {
        ghostty_mouse_event_clear_button(m_mouseEvent);
    }
    ghostty_mouse_event_set_mods(m_mouseEvent, GhosttyUnionKeyMap::mapQtModifiers(event->modifiers()));
    ghostty_mouse_event_set_position(m_mouseEvent, GhosttyMousePosition{
                                                       static_cast<float>(event->position().x()),
                                                       static_cast<float>(event->position().y())});

    uint8_t buf[64];
    size_t written = 0;
    if (ghostty_mouse_encoder_encode(m_mouseEncoder, m_mouseEvent, buf, sizeof(buf), &written) == GHOSTTY_SUCCESS && written > 0) {
        flushPtyBytes(buf, written);
        return true;
    }
    return false;
}

void TerminalWidget::handleSelectionMousePress(const QMouseEvent *event) {
    uint16_t col = 0;
    uint16_t row = 0;
    if (!cellPointAt(event->position(), col, row)) {
        return;
    }

    const GhosttyPoint pt{
        .tag = GHOSTTY_POINT_TAG_VIEWPORT,
        .value = {.coordinate = {.x = col, .y = row}},
    };

    GhosttyGridRef ref{};
    if (ghostty_terminal_grid_ref(m_terminal, pt, &ref) != GHOSTTY_SUCCESS) {
        clearSelection();
        return;
    }

    const GhosttySurfacePosition pos{event->position().x(), event->position().y()};
    const auto timeNs = static_cast<uint64_t>(m_clock.nsecsElapsed());
    const uint64_t repeatNs = static_cast<uint64_t>(QApplication::doubleClickInterval()) * 1000000ULL;
    constexpr double repeatDist = 6.0;

    ghostty_selection_gesture_event_set(m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
    ghostty_selection_gesture_event_set(m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &pos);
    ghostty_selection_gesture_event_set(m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_TIME_NS, &timeNs);
    ghostty_selection_gesture_event_set(m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_INTERVAL_NS, &repeatNs);
    ghostty_selection_gesture_event_set(m_pressEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REPEAT_DISTANCE, &repeatDist);

    GhosttySelection sel{};
    if (ghostty_selection_gesture_event(m_gesture, m_terminal, m_pressEvent, &sel) == GHOSTTY_SUCCESS) {
        ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SELECTION, &sel);
    } else {
        clearSelection();
    }

    m_selecting = true;
    updateRenderState(false);
    update();
}

void TerminalWidget::handleSelectionMouseMove(const QMouseEvent *event) {
    uint16_t col = 0;
    uint16_t row = 0;
    if (!cellPointAt(event->position(), col, row)) {
        return;
    }

    const GhosttyPoint pt{
        .tag = GHOSTTY_POINT_TAG_VIEWPORT,
        .value = {.coordinate = {.x = col, .y = row}},
    };

    GhosttyGridRef ref{};
    if (ghostty_terminal_grid_ref(m_terminal, pt, &ref) != GHOSTTY_SUCCESS) {
        return;
    }

    const GhosttySurfacePosition pos{event->position().x(), event->position().y()};
    const GhosttySelectionGestureGeometry geom{
        static_cast<uint32_t>(m_cols),
        static_cast<uint32_t>(m_cellWidth),
        static_cast<uint32_t>(m_padX),
        static_cast<uint32_t>(std::max(1, height()))};
    const bool rectSel = event->modifiers().testFlag(Qt::AltModifier);

    ghostty_selection_gesture_event_set(m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
    ghostty_selection_gesture_event_set(m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_POSITION, &pos);
    ghostty_selection_gesture_event_set(m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_GEOMETRY, &geom);
    ghostty_selection_gesture_event_set(m_dragEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_RECTANGLE, &rectSel);

    GhosttySelection sel{};
    if (ghostty_selection_gesture_event(m_gesture, m_terminal, m_dragEvent, &sel) == GHOSTTY_SUCCESS) {
        ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SELECTION, &sel);
        updateRenderState(false);
        update();
    }
}

void TerminalWidget::handleSelectionMouseRelease(const QMouseEvent *event) {
    m_selecting = false;
    uint16_t col = 0;
    uint16_t row = 0;
    if (cellPointAt(event->position(), col, row)) {
        const GhosttyPoint pt{
            .tag = GHOSTTY_POINT_TAG_VIEWPORT,
            .value = {.coordinate = {.x = col, .y = row}},
        };
        GhosttyGridRef ref{};
        if (ghostty_terminal_grid_ref(m_terminal, pt, &ref) == GHOSTTY_SUCCESS) {
            ghostty_selection_gesture_event_set(m_releaseEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, &ref);
        } else {
            ghostty_selection_gesture_event_set(m_releaseEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, nullptr);
        }
    } else {
        ghostty_selection_gesture_event_set(m_releaseEvent, GHOSTTY_SELECTION_GESTURE_EVENT_OPT_REF, nullptr);
    }

    ghostty_selection_gesture_event(m_gesture, m_terminal, m_releaseEvent, nullptr);

    uint8_t clicks = 0;
    bool dragged = false;
    ghostty_selection_gesture_get(m_gesture, m_terminal, GHOSTTY_SELECTION_GESTURE_DATA_CLICK_COUNT, &clicks);
    ghostty_selection_gesture_get(m_gesture, m_terminal, GHOSTTY_SELECTION_GESTURE_DATA_DRAGGED, &dragged);

    if (clicks <= 1 && !dragged) {
        clearSelection();
        if (event->modifiers() == Qt::NoModifier) {
            static_cast<void>(tryClickToMovePromptCursor(event->position()));
        }
    } else {
        updatePrimaryClipboardFromSelection();
    }
    updateRenderState(false);
    update();
}

bool TerminalWidget::tryClickToMovePromptCursor(const QPointF &pos) const {
    if (isMobileLeased() || !m_terminal || !m_keyEncoder || !m_keyEvent || (!hasActivePty() && !m_ptyOutputSpy)) {
        return false;
    }
    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) != GHOSTTY_SUCCESS ||
        screen != GHOSTTY_TERMINAL_SCREEN_PRIMARY) {
        return false;
    }
    bool tracking = true;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING, &tracking) != GHOSTTY_SUCCESS || tracking) {
        return false;
    }
    bool activeVp = false;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_VIEWPORT_ACTIVE, &activeVp) != GHOSTTY_SUCCESS || !activeVp) {
        return false;
    }
    bool atPrompt = false;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_CURSOR_AT_PROMPT, &atPrompt) != GHOSTTY_SUCCESS || !atPrompt) {
        return false;
    }
    if (!m_cursor.viewport_has_value) {
        return false;
    }

    uint16_t clickCol = 0;
    uint16_t clickRow = 0;
    if (!strictCellAt(pos, clickCol, clickRow)) {
        return false;
    }

    const uint16_t curCol = m_cursor.viewport_x;
    const uint16_t curRow = m_cursor.viewport_y;
    if (curCol >= m_cols || curRow >= m_rows) {
        return false;
    }

    auto rowWrapFlag = [&](uint16_t r, GhosttyRowData key) -> bool {
        const GhosttyPoint pt{
            .tag = GHOSTTY_POINT_TAG_VIEWPORT,
            .value = {.coordinate = {.x = 0, .y = r}},
        };
        GhosttyGridRef ref{};
        if (ghostty_terminal_grid_ref(m_terminal, pt, &ref) != GHOSTTY_SUCCESS) {
            return false;
        }
        GhosttyRow grow{};
        if (ghostty_grid_ref_row(&ref, &grow) != GHOSTTY_SUCCESS) {
            return false;
        }
        bool flag = false;
        ghostty_row_get(grow, key, &flag);
        return flag;
    };
    auto rowsWrapped = [&](uint16_t upper, uint16_t lower) -> bool {
        return lower == upper + 1 &&
               (rowWrapFlag(upper, GHOSTTY_ROW_DATA_WRAP) || rowWrapFlag(lower, GHOSTTY_ROW_DATA_WRAP_CONTINUATION));
    };

    uint16_t clusterStart = curRow;
    while (clusterStart > 0 && rowsWrapped(static_cast<uint16_t>(clusterStart - 1), clusterStart)) {
        --clusterStart;
    }
    uint16_t clusterEnd = curRow;
    while (clusterEnd + 1 < m_rows && rowsWrapped(clusterEnd, static_cast<uint16_t>(clusterEnd + 1))) {
        ++clusterEnd;
    }
    if (clickRow < clusterStart || clickRow > clusterEnd) {
        return false;
    }

    struct PromptCellInfo {
        bool isInput = false;
        bool hasText = false;
    };
    std::vector<PromptCellInfo> cells;
    cells.reserve(static_cast<size_t>(clusterEnd - clusterStart + 1) * m_cols);
    int cursorIdx = -1;
    int clickIdx = -1;

    for (uint16_t r = clusterStart; r <= clusterEnd; ++r) {
        for (uint16_t c = 0; c < m_cols; ++c) {
            const GhosttyPoint pt{
                .tag = GHOSTTY_POINT_TAG_VIEWPORT,
                .value = {.coordinate = {.x = c, .y = r}},
            };
            GhosttyGridRef ref{};
            if (ghostty_terminal_grid_ref(m_terminal, pt, &ref) != GHOSTTY_SUCCESS) {
                continue;
            }
            GhosttyCell cell{};
            if (ghostty_grid_ref_cell(&ref, &cell) != GHOSTTY_SUCCESS) {
                continue;
            }
            GhosttyCellWide wide = GHOSTTY_CELL_WIDE_NARROW;
            ghostty_cell_get(cell, GHOSTTY_CELL_DATA_WIDE, &wide);
            if (wide == GHOSTTY_CELL_WIDE_SPACER_TAIL) {
                if (r == curRow && c == curCol && !cells.empty()) {
                    cursorIdx = static_cast<int>(cells.size()) - 1;
                }
                if (r == clickRow && c == clickCol && !cells.empty()) {
                    clickIdx = static_cast<int>(cells.size()) - 1;
                }
                continue;
            }
            if (wide == GHOSTTY_CELL_WIDE_SPACER_HEAD) {
                continue;
            }

            GhosttyCellSemanticContent semantic = GHOSTTY_CELL_SEMANTIC_OUTPUT;
            ghostty_cell_get(cell, GHOSTTY_CELL_DATA_SEMANTIC_CONTENT, &semantic);
            bool hasText = false;
            ghostty_cell_get(cell, GHOSTTY_CELL_DATA_HAS_TEXT, &hasText);

            const int idx = static_cast<int>(cells.size());
            if (r == curRow && c == curCol) {
                cursorIdx = idx;
            }
            if (r == clickRow && c == clickCol) {
                clickIdx = idx;
            }
            cells.push_back(PromptCellInfo{semantic == GHOSTTY_CELL_SEMANTIC_INPUT, hasText});
        }
    }

    if (cursorIdx < 0 || clickIdx < 0 || cursorIdx == clickIdx) {
        return false;
    }

    const int lo = std::min(cursorIdx, clickIdx);
    const int hi = std::max(cursorIdx, clickIdx);
    for (int i = lo; i < hi; ++i) {
        if (!cells[static_cast<size_t>(i)].isInput) {
            return false;
        }
    }
    const PromptCellInfo &hiCell = cells[static_cast<size_t>(hi)];
    if (!hiCell.isInput) {
        if (hiCell.hasText || hi == 0 || !cells[static_cast<size_t>(hi - 1)].isInput) {
            return false;
        }
    }

    const bool goLeft = (clickIdx < cursorIdx);
    const int steps = hi - lo;
    ghostty_key_encoder_set_from_terminal(m_keyEncoder, m_terminal);

    const int qtArrow = goLeft ? Qt::Key_Left : Qt::Key_Right;
    const QKeyEvent pressEv(QEvent::KeyPress, qtArrow, Qt::NoModifier);
    QByteArray utf8Storage;
    GhosttyUnionKeyMap::populateGhosttyKeyEvent(m_keyEvent, &pressEv, GHOSTTY_KEY_ACTION_PRESS, utf8Storage);

    uint8_t seqBuf[64];
    size_t seqLen = 0;
    if (ghostty_key_encoder_encode(m_keyEncoder, m_keyEvent, seqBuf, sizeof(seqBuf), &seqLen) != GHOSTTY_SUCCESS || seqLen == 0) {
        return false;
    }

    QByteArray out;
    out.reserve(steps * static_cast<int>(seqLen));
    for (int i = 0; i < steps; ++i) {
        out.append(reinterpret_cast<const char *>(seqBuf), static_cast<qsizetype>(seqLen));
    }
    flushPtyBytes(reinterpret_cast<const uint8_t *>(out.constData()), static_cast<size_t>(out.size()));
    return true;
}

void TerminalWidget::clearSelection() const {
    if (m_terminal) {
        ghostty_terminal_set(m_terminal, GHOSTTY_TERMINAL_OPT_SELECTION, nullptr);
    }
}

namespace {

bool isKittyPlaceholderMark(uint32_t cp) {
    return QChar::isMark(cp) ||
           (cp >= 0x0300U && cp <= 0x036FU) ||
           (cp >= 0x1AB0U && cp <= 0x1AFFU) ||
           (cp >= 0x1DC0U && cp <= 0x1DFFU) ||
           (cp >= 0x20D0U && cp <= 0x20FFU) ||
           (cp >= 0xFE20U && cp <= 0xFE2FU);
}

QString sanitizeKittyPlaceholdersFromPlainText(const QString &raw) {
    const char16_t hi = QChar::highSurrogate(kKittyUnicodePlaceholder);
    if (!raw.contains(QChar(hi))) {
        return raw;
    }
    const QList<uint> ucs4 = raw.toUcs4();
    std::vector<char32_t> cleaned;
    cleaned.reserve(static_cast<size_t>(ucs4.size()));
    bool lineHadPlaceholder = false;

    auto trimTrailingSpaces = [&]() {
        if (!lineHadPlaceholder) {
            return;
        }
        while (!cleaned.empty() && cleaned.back() == U' ') {
            cleaned.pop_back();
        }
        lineHadPlaceholder = false;
    };

    for (qsizetype i = 0; i < ucs4.size(); ++i) {
        const uint32_t cp = ucs4[i];
        if (cp == kKittyUnicodePlaceholder) {
            lineHadPlaceholder = true;
            cleaned.push_back(U' ');
            while (i + 1 < ucs4.size() && isKittyPlaceholderMark(ucs4[i + 1])) {
                ++i;
            }
            continue;
        }
        if (cp == U'\n') {
            trimTrailingSpaces();
            cleaned.push_back(U'\n');
            continue;
        }
        cleaned.push_back(static_cast<char32_t>(cp));
    }
    trimTrailingSpaces();
    return cleaned.empty()
               ? QString()
               : QString::fromUcs4(cleaned.data(), static_cast<qsizetype>(cleaned.size()));
}

QString formatTerminalPlainText(GhosttyTerminal terminal, const GhosttySelection *selection) {
    if (!terminal) {
        return {};
    }
    GhosttyFormatter formatter = nullptr;
    if (ghostty_formatter_terminal_new(nullptr, &formatter, terminal) != GHOSTTY_SUCCESS || !formatter) {
        return {};
    }
    constexpr GhosttyFormatterFormat emitFmt = GHOSTTY_FORMATTER_FORMAT_PLAIN;
    constexpr bool unwrap = true;
    constexpr bool trim = true;
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_EMIT, &emitFmt);
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_UNWRAP, &unwrap);
    ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_TRIM, &trim);
    if (selection) {
        ghostty_formatter_set(formatter, GHOSTTY_FORMATTER_OPT_SELECTION, selection);
    }

    uint8_t *ptr = nullptr;
    size_t len = 0;
    QString out;
    if (ghostty_formatter_format_alloc(formatter, nullptr, &ptr, &len) == GHOSTTY_SUCCESS && ptr && len > 0) {
        out = sanitizeKittyPlaceholdersFromPlainText(
            QString::fromUtf8(reinterpret_cast<const char *>(ptr), static_cast<qsizetype>(len)));
    }
    if (ptr) {
        ghostty_free(nullptr, ptr, len);
    }
    ghostty_formatter_free(formatter);
    return out;
}

void copySelectionToClipboard(GhosttyTerminal terminal, QClipboard::Mode mode) {
    if (!terminal) {
        return;
    }
    GhosttySelection activeSel{};
    if (ghostty_terminal_get(terminal, GHOSTTY_TERMINAL_DATA_SELECTION, &activeSel) != GHOSTTY_SUCCESS) {
        return;
    }
    const QString text = formatTerminalPlainText(terminal, &activeSel);
    if (!text.isEmpty()) {
        if (QClipboard *cb = QApplication::clipboard()) {
            cb->setText(text, mode);
        }
    }
}

} // namespace

void TerminalWidget::updatePrimaryClipboardFromSelection() const {
    copySelectionToClipboard(m_terminal, QClipboard::Selection);
}

void TerminalWidget::copySelection() const {
    copySelectionToClipboard(m_terminal, QClipboard::Clipboard);
}

QString TerminalWidget::plainTextSnapshot() const {
    if (!m_terminal) {
        return {};
    }
    GhosttySelection sel{};
    if (ghostty_terminal_select_all(m_terminal, &sel) != GHOSTTY_SUCCESS) {
        return {};
    }
    return formatTerminalPlainText(m_terminal, &sel);
}

void TerminalWidget::pasteClipboard(bool selectionOnly) {
    ensureShellSpawned();
    const QClipboard *cb = QApplication::clipboard();
    if (!cb) {
        return;
    }
    const QString text = cb->text(selectionOnly ? QClipboard::Selection : QClipboard::Clipboard);
    pasteText(text,
              selectionOnly ? GHOSTTY_CLIPBOARD_LOCATION_SELECTION : GHOSTTY_CLIPBOARD_LOCATION_STANDARD,
              GHOSTTY_PASTE_SOURCE_CLIPBOARD);
}

void TerminalWidget::pasteText(const QString &text,
                               GhosttyClipboardLocation location,
                               GhosttyPasteSource source) {
    if (isMobileLeased()) {
        return;
    }
    ensureShellSpawned();
    if (!m_terminal || text.isEmpty()) {
        return;
    }
    m_inPasteText = true;
    struct PasteFlagReset {
        bool &flag;
        ~PasteFlagReset() { flag = false; }
    } resetPaste{m_inPasteText};

    PasteContext ctx{text.toUtf8()};
    const char *mimeStr = "text/plain";
    const GhosttyString mime{reinterpret_cast<const uint8_t *>(mimeStr), std::strlen(mimeStr)};

    GhosttyPaste req = GHOSTTY_INIT_SIZED(GhosttyPaste);
    req.location = location;
    req.source = source;
    req.mimes = &mime;
    req.mimes_len = 1;
    req.reader = GhosttyMimeReader{&pasteMimeReader, &ctx};
    req.allow_unsafe = (m_config && !m_config->terminal.confirmUnsafePaste);

    bool written = false;
    const GhosttyResult res = ghostty_terminal_paste(m_terminal, &req, &written);
    if (res == GHOSTTY_REJECTED) {
        const auto choice = QMessageBox::warning(
            this,
            QStringLiteral("Confirm Multi-Line Paste"),
            QStringLiteral("The clipboard contains newlines or control sequences that could execute commands immediately.\n\nPaste anyway?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (choice == QMessageBox::Yes) {
            req.allow_unsafe = true;
            ghostty_terminal_paste(m_terminal, &req, &written);
        }
    }
}

void TerminalWidget::setWorkspaceRegistry(GhosttyUnionWorkspace::WorkspaceRegistry *registry) {
    m_workspaceRegistry = registry;
    if (m_commandOverlay) {
        m_commandOverlay->setWorkspaceRegistry(registry);
    }
}

void TerminalWidget::setPresetMetadata(const QString &presetId, const QString &paneLabel) {
    m_presetId = presetId.trimmed();
    m_paneLabel = paneLabel.trimmed();
    if (m_commandOverlay) {
        m_commandOverlay->syncGeometry();
    }
}

bool TerminalWidget::insertSavedCommand(const QString &command, QString *rejectReasonOut) {
    auto fail = [&](const char *seamReason, const QString &userMsg) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                            << " event_name=workspace.command.insert_blocked"
                            << " reason=" << seamReason << "\n";
        if (rejectReasonOut) {
            *rejectReasonOut = userMsg;
        }
        Q_EMIT commandInsertionBlocked(userMsg);
        return false;
    };

    if (isMobileLeased()) {
        return fail("mobile_leased",
                    QStringLiteral("Pane is currently handed off to a mobile device. Pull Back first."));
    }
    if (m_startShellPending) {
        ensureShellSpawned();
    }
    if (!m_terminal) {
        return fail("no_terminal", QStringLiteral("Terminal session is not initialized."));
    }
    if (!hasActivePty() && !m_ptyOutputSpy) {
        return fail("inactive_pty", QStringLiteral("No active shell is running in this pane."));
    }

    GhosttyTerminalScreen screen = GHOSTTY_TERMINAL_SCREEN_ALTERNATE;
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN, &screen) != GHOSTTY_SUCCESS ||
        screen != GHOSTTY_TERMINAL_SCREEN_PRIMARY) {
        return fail("alternate_screen",
                    QStringLiteral("Cannot insert a saved command while a full-screen application is active."));
    }

    const auto valid = GhosttyUnionWorkspace::validateSavedCommandInput(command);
    if (!valid.valid) {
        return fail("invalid_command", valid.reason);
    }

    constexpr GhosttyTerminalScrollViewport bottom{
        .tag = GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM,
        .value = {},
    };
    ghostty_terminal_scroll_viewport(m_terminal, bottom);

    PasteContext ctx{valid.normalized.toUtf8()};
    const char *mimeStr = "text/plain";
    const GhosttyString mime{reinterpret_cast<const uint8_t *>(mimeStr), std::strlen(mimeStr)};

    m_inPasteText = true;
    struct PasteFlagReset {
        bool &flag;
        ~PasteFlagReset() { flag = false; }
    } resetPaste{m_inPasteText};

    GhosttyPaste req = GHOSTTY_INIT_SIZED(GhosttyPaste);
    req.location = GHOSTTY_CLIPBOARD_LOCATION_STANDARD;
    req.source = GHOSTTY_PASTE_SOURCE_TEXT;
    req.mimes = &mime;
    req.mimes_len = 1;
    req.reader = GhosttyMimeReader{&pasteMimeReader, &ctx};
    req.allow_unsafe = false;

    bool written = false;
    const GhosttyResult res = ghostty_terminal_paste(m_terminal, &req, &written);
    if (res != GHOSTTY_SUCCESS || !written) {
        return fail("paste_rejected", QStringLiteral("Command insertion was rejected by the terminal."));
    }
    updateRenderState(false);
    update();
    return true;
}

void TerminalWidget::sendFocusEventToPty(GhosttyFocusEvent ev) const {
    if (isMobileLeased() || !m_terminal || (!hasActivePty() && !m_ptyOutputSpy)) {
        return;
    }
    GhosttyTerminalModeConfig cfg{
        .mode = GHOSTTY_MODE_FOCUS_EVENT,
        .value = false,
    };
    if (ghostty_terminal_get(m_terminal, GHOSTTY_TERMINAL_DATA_MODE, &cfg) != GHOSTTY_SUCCESS || !cfg.value) {
        return;
    }
    uint8_t buf[16];
    size_t written = 0;
    if (ghostty_focus_encode(ev, buf, sizeof(buf), &written) == GHOSTTY_SUCCESS && written > 0) {
        flushPtyBytes(buf, written);
    }
}

void TerminalWidget::focusInEvent(QFocusEvent *event) {
    QWidget::focusInEvent(event);
    m_blinkVisible = true;
    sendFocusEventToPty(GHOSTTY_FOCUS_GAINED);
    Q_EMIT focused(this);
    update();
}

void TerminalWidget::focusOutEvent(QFocusEvent *event) {
    QWidget::focusOutEvent(event);
    m_linkClickPending = false;
    m_imageClickPending = false;
    m_pressedLink = {};
    m_pressedImage = {};
    if (m_splitDragArmed) {
        const bool wasDragging = m_splitDragging;
        m_splitDragArmed = false;
        m_splitDragging = false;
        if (wasDragging) {
            Q_EMIT splitDragCancelled(this);
        }
        refreshMouseCursor();
    }
    clearHoveredLink();
    sendFocusEventToPty(GHOSTTY_FOCUS_LOST);
    update();
}

void TerminalWidget::dragEnterEvent(QDragEnterEvent *event) {
    if (isMobileLeased()) {
        event->ignore();
        return;
    }
    if (event->mimeData() && (event->mimeData()->hasUrls() || event->mimeData()->hasText())) {
        event->acceptProposedAction();
    } else {
        QWidget::dragEnterEvent(event);
    }
}

void TerminalWidget::dropEvent(QDropEvent *event) {
    if (isMobileLeased()) {
        event->ignore();
        return;
    }
    const QMimeData *mime = event->mimeData();
    if (!mime) {
        QWidget::dropEvent(event);
        return;
    }
    QString payload;
    if (mime->hasUrls()) {
        payload = GhosttyUnionLink::shellQuotePaths(mime->urls());
    }
    if (payload.isEmpty() && mime->hasText()) {
        payload = mime->text();
    }
    if (!payload.isEmpty()) {
        pasteText(payload, GHOSTTY_CLIPBOARD_LOCATION_STANDARD, GHOSTTY_PASTE_SOURCE_TEXT);
        event->acceptProposedAction();
        return;
    }
    QWidget::dropEvent(event);
}

bool TerminalWidget::focusNextPrevChild(bool /*next*/) {
    return false;
}

