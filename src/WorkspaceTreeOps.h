#pragma once

#include "WorkspaceModel.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <Qt>

#include <optional>

namespace GhosttyUnionWorkspace {

using TreePath = QList<int>;

enum class WorkspaceDropZone {
    None,
    CenterSwap,
    Left,
    Right,
    Top,
    Bottom,
};

enum class TreeMutationCode {
    Ok,
    InvalidPath,
    GuardedSinglePane,
    InvalidDropTarget,
    InvalidRatios,
    InvalidTree,
};

struct TreeResult {
    TreeMutationCode code = TreeMutationCode::Ok;
    WorkspaceSplitNode root;
    TreePath selectedPath;
    bool ratioClamped = false;
    QString diagnostic;

    [[nodiscard]] bool ok() const { return code == TreeMutationCode::Ok; }
};

struct LayoutRectEntry {
    TreePath path;
    QRectF rect;
    const WorkspacePaneSpec *pane = nullptr;
};

struct DividerHandle {
    TreePath parentPath;
    int childIndex = 0;
    Qt::Orientation orientation = Qt::Horizontal;
    QRectF hitRect;
    double ratioPairSum = 1.0;
    double firstRatio = 0.5;
    double parentSpanPx = 0.0;
};

struct DropHit {
    TreePath targetPath;
    WorkspaceDropZone zone = WorkspaceDropZone::None;
    QRectF previewRect;
    QString label;
};

inline constexpr double kMinSplitRatio = 0.08;

[[nodiscard]] WorkspaceSplitNode collapseAndNormalize(WorkspaceSplitNode node,
                                                      bool *normalizedOut = nullptr,
                                                      bool *collapsedOut = nullptr);
[[nodiscard]] TreeResult dockPane(const WorkspaceSplitNode &root,
                                  const TreePath &source,
                                  const TreePath &target,
                                  WorkspaceDropZone zone);
[[nodiscard]] TreeResult splitPane(const WorkspaceSplitNode &root,
                                   const TreePath &target,
                                   Qt::Orientation orientation);
[[nodiscard]] TreeResult flipParentSplit(const WorkspaceSplitNode &root, const TreePath &target);
[[nodiscard]] TreeResult equalizeTree(const WorkspaceSplitNode &root, const TreePath &selected);
[[nodiscard]] TreeResult setActivePane(const WorkspaceSplitNode &root, const TreePath &target);
[[nodiscard]] TreeResult removePane(const WorkspaceSplitNode &root, const TreePath &target);
[[nodiscard]] TreeResult updateSplitRatio(const WorkspaceSplitNode &root,
                                          const TreePath &parentPath,
                                          int childIndex,
                                          double newFirstRatio);
[[nodiscard]] QList<LayoutRectEntry> computeLayoutRects(const WorkspaceSplitNode &root,
                                                        const QRectF &bounds);
[[nodiscard]] QList<DividerHandle> computeDividerHandles(const WorkspaceSplitNode &root,
                                                         const QRectF &bounds,
                                                         qreal hitThicknessPx = 8.0);
[[nodiscard]] std::optional<DividerHandle> hitTestDivider(const QList<DividerHandle> &handles,
                                                          const QPointF &pos);
[[nodiscard]] std::optional<DropHit> hitTestDropZone(const QList<LayoutRectEntry> &rects,
                                                     const TreePath &source,
                                                     const QPointF &pos);
[[nodiscard]] WorkspacePaneSpec *findPaneAt(WorkspaceSplitNode &root, const TreePath &path);
[[nodiscard]] const WorkspacePaneSpec *findPaneAt(const WorkspaceSplitNode &root,
                                                  const TreePath &path);
[[nodiscard]] TreePath firstLeafPath(const WorkspaceSplitNode &root);
[[nodiscard]] TreePath activeLeafPath(const WorkspaceSplitNode &root);
[[nodiscard]] QList<TreePath> collectPanePaths(const WorkspaceSplitNode &root);

} // namespace GhosttyUnionWorkspace
