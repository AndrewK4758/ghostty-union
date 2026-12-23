#include "WorkspaceLayoutCanvas.h"

#include "Theme.h"
#include "WorkspaceModalTheme.h"

#include <QApplication>
#include <QFocusEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QTextDocument>
#include <QTextStream>
#include <QToolTip>

#include <algorithm>

using namespace GhosttyUnionWorkspace;

namespace {

QString summarizeProfile(const WorkspacePaneSpec &pane) {
    if (!pane.shellProfileId.trimmed().isEmpty()) return pane.shellProfileId.trimmed();
    if (!pane.shellProgram.trimmed().isEmpty()) return extractCrossOsBaseName(pane.shellProgram);
    return QStringLiteral("Default Shell");
}

} // namespace

WorkspaceLayoutCanvas::WorkspaceLayoutCanvas(QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("workspaceLayoutCanvas"));
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(280, 150);
    setAccessibleName(QStringLiteral("Workspace Layout Canvas"));
    setAccessibleDescription(QStringLiteral(
        "Proportional preview of panes and splits. Drag a pane to dock or swap, drag dividers to resize, "
        "use Arrow keys or brackets to cycle panes, H/V to split, F to flip, E to equalize, Enter to set active, Delete to remove."));
}

QRectF WorkspaceLayoutCanvas::canvasBounds() const {
    if (width() <= 12 || height() <= 12) return {};
    return QRectF(rect()).adjusted(6.0, 6.0, -6.0, -6.0);
}

void WorkspaceLayoutCanvas::recomputeGeometry() {
    const QRectF bounds = canvasBounds();
    if (bounds.isEmpty() || !m_root.isValid()) {
        m_rects.clear();
        m_dividers.clear();
        return;
    }
    m_rects = computeLayoutRects(m_root, bounds);
    m_dividers = computeDividerHandles(m_root, bounds, 8.0);
}

void WorkspaceLayoutCanvas::clearDragState() {
    m_draggingDivider = false;
    m_draggingPane = false;
    m_pressPanePath.clear();
    m_hoverDropHit.reset();
    unsetCursor();
}

void WorkspaceLayoutCanvas::setTabTree(const WorkspaceSplitNode &root, const TreePath &selectedPath) {
    clearDragState();
    m_hoverDivider.reset();
    m_root = root;
    if (!m_root.isValid()) {
        m_selectedPath.clear();
        recomputeGeometry();
        update();
        return;
    }
    m_root = collapseAndNormalize(std::move(m_root));
    if (!selectedPath.isEmpty() && !findPaneAt(m_root, selectedPath)) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                            << " event_name=workspace.tree.mutation_rejected"
                            << " reason=stale_selection_fallback\n";
        m_selectedPath = activeLeafPath(m_root);
    } else if (selectedPath.isEmpty() && m_root.type == WorkspaceSplitNode::Type::Split) {
        m_selectedPath = activeLeafPath(m_root);
    } else {
        m_selectedPath = selectedPath;
    }
    recomputeGeometry();
    update();
}

bool WorkspaceLayoutCanvas::cancelActiveDrag() {
    if (!m_draggingDivider && !m_draggingPane && m_pressPanePath.isEmpty()) {
        return false;
    }
    const bool wasDivider = m_draggingDivider;
    const WorkspaceSplitNode baseRoot = m_dragBaseRoot;
    clearDragState();
    if (wasDivider && baseRoot.isValid()) {
        m_root = baseRoot;
        recomputeGeometry();
        Q_EMIT treeMutated(m_root, m_selectedPath);
    }
    update();
    return true;
}

QString WorkspaceLayoutCanvas::paneTooltipText(const LayoutRectEntry &entry, int displayIndex) const {
    if (!entry.pane) return {};
    const QString label = entry.pane->label.trimmed();
    QString tip = label.isEmpty() ? QStringLiteral("Pane %1").arg(displayIndex + 1) : label;
    tip += QStringLiteral("\nProfile: %1").arg(summarizeProfile(*entry.pane));
    if (!entry.pane->cwd.trimmed().isEmpty()) {
        tip += QStringLiteral("\nDir: %1").arg(entry.pane->cwd.trimmed());
    }
    if (entry.pane->active) {
        tip += QStringLiteral("\nStartup active pane");
    }
    return tip;
}

bool WorkspaceLayoutCanvas::event(QEvent *ev) {
    if (ev->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(ev);
        const QPointF pos(help->pos());
        for (int i = 0; i < m_rects.size(); ++i) {
            if (m_rects[i].rect.contains(pos)) {
                QToolTip::showText(help->globalPos(), Qt::convertFromPlainText(paneTooltipText(m_rects[i], i)), this);
                return true;
            }
        }
        QToolTip::hideText();
        return true;
    }
    return QWidget::event(ev);
}

void WorkspaceLayoutCanvas::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor gold(GhosttyUnionTheme::kGoldHex);
    const QColor cyan(GhosttyUnionTheme::kCyanHex);
    p.setPen(QPen(hasFocus() ? gold : QColor(GhosttyUnionTheme::kChromeBorderHex), hasFocus() ? 1.5 : 1.0));
    p.setBrush(QColor(GhosttyUnionTheme::kChromeDeepHex));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 8.0, 8.0);

    for (int i = 0; i < m_rects.size(); ++i) {
        const LayoutRectEntry &entry = m_rects[i];
        if (!entry.pane) continue;
        const bool isSelected = (entry.path == m_selectedPath);
        const bool isActive = entry.pane->active;
        const bool isDragSrc = m_draggingPane && (entry.path == m_pressPanePath);
        const QRectF card = entry.rect.adjusted(2.5, 2.5, -2.5, -2.5);
        if (card.width() < 4.0 || card.height() < 4.0) continue;

        p.setBrush(isDragSrc ? QColor(QStringLiteral("#18171E"))
                             : (isSelected ? QColor(QStringLiteral("#2D2A3A")) : QColor(QStringLiteral("#22202B"))));
        p.setPen(QPen(isSelected ? gold : (isActive ? cyan : QColor(QStringLiteral("#464256"))),
                      isSelected ? 2.0 : (isActive ? 1.4 : 1.0)));
        p.drawRoundedRect(card, 6.0, 6.0);

        const QRectF inner = card.adjusted(7.0, 5.0, -7.0, -5.0);
        if (inner.width() < 12.0 || inner.height() < 12.0) continue;

        const QString title = entry.pane->label.trimmed().isEmpty()
                                  ? QStringLiteral("Pane %1").arg(i + 1)
                                  : entry.pane->label.trimmed();
        QFont f = font(); f.setBold(true); const QFontMetrics titleFm(f);
        const qreal titleH = std::max(16.0, static_cast<qreal>(titleFm.height() + 2));
        p.setFont(f); qreal titleRight = inner.right();
        if (isActive) {
            const QFont pf = makeScaledUiFont(font(), 0.78, 7.0, 8, true);
            const QFontMetrics pfFm(pf);
            const QString pillText = QStringLiteral("ACTIVE");
            const qreal pillW = static_cast<qreal>(pfFm.horizontalAdvance(pillText) + 10);
            const qreal pillH = std::max(14.0, static_cast<qreal>(pfFm.height() + 2));
            if (inner.width() > pillW + 20.0) {
                const QRectF pill(inner.right() - pillW, inner.top() + (titleH - pillH) * 0.5, pillW, pillH);
                p.setPen(Qt::NoPen); p.setBrush(QColor(137, 221, 247, 45)); p.drawRoundedRect(pill, 4.0, 4.0);
                p.setFont(pf); p.setPen(cyan); p.drawText(pill, Qt::AlignCenter, pillText);
                titleRight = pill.left() - 4.0; p.setFont(f);
            }
        }
        p.setPen(isSelected ? gold : QColor(GhosttyUnionTheme::kChromeTextHex));
        const QRectF titleRect(inner.left(), inner.top(), std::max(8.0, titleRight - inner.left()), titleH);
        p.drawText(titleRect, Qt::AlignVCenter | Qt::AlignLeft,
                   titleFm.elidedText(title, Qt::ElideRight, static_cast<int>(titleRect.width())));

        const QFont sub = makeScaledUiFont(font(), 0.85, 7.5, 9, false);
        const QFontMetrics subFm(sub);
        const qreal subH = std::max(14.0, static_cast<qreal>(subFm.height() + 2));
        p.setFont(sub); p.setPen(QColor(GhosttyUnionTheme::kDimTextHex));
        const qreal profY = inner.top() + titleH + 2.0;
        if (profY + subH <= inner.bottom() + 0.5) {
            const QString prof = summarizeProfile(*entry.pane);
            const QRectF profRect(inner.left(), profY, inner.width(), subH);
            p.drawText(profRect, Qt::AlignVCenter | Qt::AlignLeft,
                       subFm.elidedText(prof, Qt::ElideRight, static_cast<int>(profRect.width())));
        }
        const qreal cwdY = profY + subH + 1.0;
        if (cwdY + subH <= inner.bottom() + 0.5 && !entry.pane->cwd.trimmed().isEmpty()) {
            const QRectF cwdRect(inner.left(), cwdY, inner.width(), subH);
            p.drawText(cwdRect, Qt::AlignVCenter | Qt::AlignLeft,
                       subFm.elidedText(entry.pane->cwd.trimmed(), Qt::ElideMiddle, static_cast<int>(cwdRect.width())));
        }
    }

    for (const DividerHandle &d : m_dividers) {
        const bool hi = (m_draggingDivider && d.parentPath == m_dragDivider.parentPath && d.childIndex == m_dragDivider.childIndex) ||
                        (!m_draggingDivider && m_hoverDivider && d.parentPath == m_hoverDivider->parentPath && d.childIndex == m_hoverDivider->childIndex);
        p.setPen(QPen(hi ? gold : QColor(GhosttyUnionTheme::kDividerHex), hi ? 2.6 : 1.4, Qt::SolidLine, Qt::RoundCap));
        const QPointF c = d.hitRect.center();
        if (d.orientation == Qt::Horizontal) {
            p.drawLine(QPointF(c.x(), d.hitRect.top() + 6.0), QPointF(c.x(), d.hitRect.bottom() - 6.0));
        } else {
            p.drawLine(QPointF(d.hitRect.left() + 6.0, c.y()), QPointF(d.hitRect.right() - 6.0, c.y()));
        }
    }

    if (m_draggingPane && m_hoverDropHit.has_value()) {
        p.setBrush(QColor(255, 211, 0, 56));
        p.setPen(QPen(gold, 2.0));
        p.drawRoundedRect(m_hoverDropHit->previewRect.adjusted(1.5, 1.5, -1.5, -1.5), 6.0, 6.0);
        const QString &lbl = m_hoverDropHit->label;
        const int lw = fontMetrics().horizontalAdvance(lbl) + 18;
        const qreal lh = std::max(22.0, static_cast<qreal>(fontMetrics().height() + 8));
        const QRectF pill(m_hoverDropHit->previewRect.center().x() - lw * 0.5,
                          m_hoverDropHit->previewRect.center().y() - lh * 0.5, lw, lh);
        p.setBrush(QColor(QStringLiteral("#1A1822")));
        p.setPen(QPen(gold, 1.2));
        p.drawRoundedRect(pill, 6.0, 6.0);
        p.setPen(gold);
        p.setFont(font());
        p.drawText(pill, Qt::AlignCenter, lbl);
    }
}

void WorkspaceLayoutCanvas::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    recomputeGeometry();
}

void WorkspaceLayoutCanvas::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    setFocus(Qt::MouseFocusReason);
    const QPointF pos = event->position();
    if (const auto div = hitTestDivider(m_dividers, pos)) {
        m_draggingDivider = true;
        m_dragDivider = *div;
        m_dragBaseRoot = m_root;
        m_dragStartPos = pos;
        setCursor(div->orientation == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
        update();
        return;
    }
    for (const LayoutRectEntry &entry : m_rects) {
        if (entry.rect.contains(pos)) {
            m_selectedPath = entry.path;
            m_pressPanePath = entry.path;
            m_dragStartPos = pos;
            m_draggingPane = false;
            Q_EMIT paneSelected(m_selectedPath);
            update();
            return;
        }
    }
}

void WorkspaceLayoutCanvas::mouseMoveEvent(QMouseEvent *event) {
    if ((m_draggingDivider || !m_pressPanePath.isEmpty()) && !(event->buttons() & Qt::LeftButton)) {
        static_cast<void>(cancelActiveDrag());
        return;
    }
    const QPointF pos = event->position();
    if (m_draggingDivider) {
        const double deltaPx = (m_dragDivider.orientation == Qt::Horizontal)
                                   ? (pos.x() - m_dragStartPos.x())
                                   : (pos.y() - m_dragStartPos.y());
        const double deltaRatio = (m_dragDivider.parentSpanPx > 0.0) ? (deltaPx / m_dragDivider.parentSpanPx) : 0.0;
        const TreeResult res = updateSplitRatio(m_dragBaseRoot, m_dragDivider.parentPath,
                                                m_dragDivider.childIndex, m_dragDivider.firstRatio + deltaRatio);
        if (res.ok()) {
            m_root = res.root;
            recomputeGeometry();
            Q_EMIT treeMutated(m_root, m_selectedPath);
            update();
        }
        return;
    }
    if (!m_pressPanePath.isEmpty()) {
        if (!m_draggingPane && QLineF(m_dragStartPos, pos).length() >= QApplication::startDragDistance()) {
            m_draggingPane = true;
        }
        if (m_draggingPane) {
            m_hoverDropHit = QRectF(rect()).contains(pos) ? hitTestDropZone(m_rects, m_pressPanePath, pos) : std::nullopt;
            update();
        }
        return;
    }
    const auto prev = m_hoverDivider;
    m_hoverDivider = hitTestDivider(m_dividers, pos);
    if (m_hoverDivider) {
        setCursor(m_hoverDivider->orientation == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
    } else {
        unsetCursor();
    }
    const bool changed = (prev.has_value() != m_hoverDivider.has_value()) ||
                         (prev && m_hoverDivider &&
                          (prev->parentPath != m_hoverDivider->parentPath || prev->childIndex != m_hoverDivider->childIndex));
    if (changed) update();
}

void WorkspaceLayoutCanvas::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    if (m_draggingDivider) {
        clearDragState();
        Q_EMIT treeMutated(m_root, m_selectedPath);
        update();
        return;
    }
    if (m_draggingPane) {
        const TreePath src = m_pressPanePath;
        const QPointF pos = event->position();
        const auto hit = QRectF(rect()).contains(pos) ? hitTestDropZone(m_rects, src, pos) : std::nullopt;
        clearDragState();
        if (hit.has_value()) {
            const TreeResult res = dockPane(m_root, src, hit->targetPath, hit->zone);
            if (res.ok()) {
                m_root = res.root;
                m_selectedPath = res.selectedPath;
                recomputeGeometry();
                Q_EMIT treeMutated(m_root, m_selectedPath);
            }
        }
        update();
        return;
    }
    clearDragState();
}

void WorkspaceLayoutCanvas::cycleSelection(int delta) {
    const QList<TreePath> all = collectPanePaths(m_root);
    if (all.isEmpty()) return;
    const int idx = static_cast<int>(all.indexOf(m_selectedPath));
    const int base = (idx >= 0) ? idx : 0;
    const int next = (base + delta + static_cast<int>(all.size())) % static_cast<int>(all.size());
    m_selectedPath = all[next];
    Q_EMIT paneSelected(m_selectedPath);
    update();
}

void WorkspaceLayoutCanvas::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) {
        if (cancelActiveDrag()) { event->accept(); return; }
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
        QWidget::keyPressEvent(event);
        return;
    }
    switch (event->key()) {
    case Qt::Key_H: Q_EMIT actionRequested(QStringLiteral("split_right")); event->accept(); return;
    case Qt::Key_V: Q_EMIT actionRequested(QStringLiteral("split_down")); event->accept(); return;
    case Qt::Key_F: Q_EMIT actionRequested(QStringLiteral("flip_split")); event->accept(); return;
    case Qt::Key_E: Q_EMIT actionRequested(QStringLiteral("equalize")); event->accept(); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space: Q_EMIT actionRequested(QStringLiteral("set_active")); event->accept(); return;
    case Qt::Key_Delete:
    case Qt::Key_Backspace: Q_EMIT actionRequested(QStringLiteral("remove_pane")); event->accept(); return;
    case Qt::Key_Left:
    case Qt::Key_Up:
    case Qt::Key_BracketLeft: cycleSelection(-1); event->accept(); return;
    case Qt::Key_Right:
    case Qt::Key_Down:
    case Qt::Key_BracketRight: cycleSelection(1); event->accept(); return;
    default: break;
    }
    QWidget::keyPressEvent(event);
}

void WorkspaceLayoutCanvas::focusOutEvent(QFocusEvent *event) {
    static_cast<void>(cancelActiveDrag());
    QWidget::focusOutEvent(event);
}
