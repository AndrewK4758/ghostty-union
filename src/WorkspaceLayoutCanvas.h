#pragma once

#include "WorkspaceModel.h"
#include "WorkspaceTreeOps.h"

#include <QList>
#include <QPointF>
#include <QWidget>

#include <optional>

class QEvent;
class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;

class WorkspaceLayoutCanvas final : public QWidget {
    Q_OBJECT

public:
    explicit WorkspaceLayoutCanvas(QWidget *parent = nullptr);

    void setTabTree(const GhosttyUnionWorkspace::WorkspaceSplitNode &root,
                    const GhosttyUnionWorkspace::TreePath &selectedPath);
    [[nodiscard]] GhosttyUnionWorkspace::TreePath selectedPath() const { return m_selectedPath; }
    [[nodiscard]] bool isDragging() const { return m_draggingDivider || m_draggingPane; }
    [[nodiscard]] bool cancelActiveDrag();

    [[nodiscard]] QList<GhosttyUnionWorkspace::LayoutRectEntry> layoutRectsForTesting() const { return m_rects; }
    [[nodiscard]] QList<GhosttyUnionWorkspace::DividerHandle> dividerHandlesForTesting() const { return m_dividers; }
    [[nodiscard]] QString activeDropPreviewLabelForTesting() const {
        return m_hoverDropHit ? m_hoverDropHit->label : QString();
    }

Q_SIGNALS:
    void paneSelected(const GhosttyUnionWorkspace::TreePath &path);
    void treeMutated(const GhosttyUnionWorkspace::WorkspaceSplitNode &nextRoot,
                     const GhosttyUnionWorkspace::TreePath &nextSelectedPath);
    void actionRequested(const QString &actionName);

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    [[nodiscard]] QRectF canvasBounds() const;
    void recomputeGeometry();
    void clearDragState();
    [[nodiscard]] QString paneTooltipText(const GhosttyUnionWorkspace::LayoutRectEntry &entry,
                                          int displayIndex) const;
    void cycleSelection(int delta);

    GhosttyUnionWorkspace::WorkspaceSplitNode m_root;
    GhosttyUnionWorkspace::TreePath m_selectedPath;
    QList<GhosttyUnionWorkspace::LayoutRectEntry> m_rects;
    QList<GhosttyUnionWorkspace::DividerHandle> m_dividers;

    bool m_draggingDivider = false;
    bool m_draggingPane = false;
    GhosttyUnionWorkspace::DividerHandle m_dragDivider;
    GhosttyUnionWorkspace::WorkspaceSplitNode m_dragBaseRoot;
    GhosttyUnionWorkspace::TreePath m_pressPanePath;
    QPointF m_dragStartPos;
    std::optional<GhosttyUnionWorkspace::DropHit> m_hoverDropHit;
    std::optional<GhosttyUnionWorkspace::DividerHandle> m_hoverDivider;
};
