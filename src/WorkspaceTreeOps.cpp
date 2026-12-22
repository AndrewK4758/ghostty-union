#include "WorkspaceTreeOps.h"

#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <limits>

namespace GhosttyUnionWorkspace {
namespace {

void logSeam(const char *type, const char *event, const char *key, const char *val) {
    QTextStream(stderr) << "ghostty-union: seam_type=" << type << " event_name=" << event
                        << " " << key << "=" << val << "\n";
}

TreeResult failResult(TreeMutationCode code, const WorkspaceSplitNode &root,
                      const char *reason, const QString &diagnostic) {
    logSeam("UNSOUND_CONDITION", "workspace.tree.mutation_rejected", "reason", reason);
    return {code, root, {}, false, diagnostic};
}

void logBranch(const char *b) { logSeam("RULE_DIVERGENCE", "workspace.tree.mutation_branch", "branch", b); }

QList<double> normalizeRatiosSafe(const QList<double> &raw, int count, bool *repairedOut) {
    QList<double> out;
    if (count <= 0) return out;
    auto eqFill = [&]() {
        if (repairedOut) *repairedOut = true;
        out.assign(count, 1.0 / static_cast<double>(count));
        return out;
    };
    if (raw.size() != count) return eqFill();
    double sum = 0.0;
    for (double r : raw) { if (!std::isfinite(r) || r <= 0.0) return eqFill(); sum += r; }
    if (!std::isfinite(sum) || sum <= 0.0) return eqFill();
    out.reserve(count);
    double running = 0.0;
    for (double r : raw) {
        const double norm = r / sum, next = running + norm;
        if (!std::isfinite(norm) || norm < 1e-12 || next == running) return eqFill();
        running = next; out.append(norm);
    }
    if (count >= 2 && (1.0 - (running - out.last())) <= 0.0) return eqFill();
    return out;
}

template <typename NodePtr>
NodePtr findNodeAtImpl(NodePtr root, const TreePath &path) {
    NodePtr cur = root;
    for (int idx : path) {
        if (cur->type != WorkspaceSplitNode::Type::Split || idx < 0 || idx >= cur->children.size()) return nullptr;
        cur = &cur->children[idx];
    }
    return cur;
}

struct WorkNode {
    WorkspaceSplitNode::Type type = WorkspaceSplitNode::Type::Pane;
    WorkspacePaneSpec pane;
    Qt::Orientation orientation = Qt::Horizontal;
    QList<double> ratios;
    QList<WorkNode> children;
    int tag = 0; // 1=source/removed, 2=target, 3=nearest-surviving
};

WorkNode toWorkNode(const WorkspaceSplitNode &src, const TreePath &path,
                    const TreePath &tag1, const std::optional<TreePath> &tag2) {
    WorkNode w{src.type, src.pane, src.orientation, src.ratios, {}, 0};
    if (src.type == WorkspaceSplitNode::Type::Pane) {
        if (path == tag1) w.tag = 1;
        else if (tag2 && path == *tag2) w.tag = 2;
        return w;
    }
    w.children.reserve(src.children.size());
    for (int i = 0; i < src.children.size(); ++i) {
        TreePath cp = path; cp.append(i);
        w.children.append(toWorkNode(src.children[i], cp, tag1, tag2));
    }
    return w;
}

void markFirstLeafTag(WorkNode &n, int tag) {
    if (n.type == WorkspaceSplitNode::Type::Pane) { n.tag = tag; return; }
    if (!n.children.isEmpty()) markFirstLeafTag(n.children.first(), tag);
}

bool removeTagged(WorkNode &n, int tag, WorkspacePaneSpec *removedOut, bool *collapsedOut, bool markNearest) {
    if (n.type == WorkspaceSplitNode::Type::Pane) {
        if (n.tag != tag) return false;
        if (removedOut) *removedOut = n.pane;
        return true;
    }
    QList<WorkNode> kept;
    QList<double> keptRatios;
    int removedAt = -1;
    for (qsizetype i = 0; i < n.children.size(); ++i) {
        if (!removeTagged(n.children[i], tag, removedOut, collapsedOut, markNearest)) {
            kept.append(std::move(n.children[i]));
            keptRatios.append(i < n.ratios.size() ? n.ratios[i] : 1.0);
        } else {
            removedAt = static_cast<int>(kept.size());
        }
    }
    if (kept.isEmpty()) return true;
    if (markNearest && removedAt >= 0) {
        markFirstLeafTag(kept[std::clamp(removedAt, 0, static_cast<int>(kept.size()) - 1)], 3);
    }
    if (kept.size() == 1) {
        if (collapsedOut) *collapsedOut = true;
        n = std::move(kept.first());
        return false;
    }
    n.children = std::move(kept);
    n.ratios = normalizeRatiosSafe(keptRatios, static_cast<int>(n.children.size()), nullptr);
    return false;
}

bool wrapTaggedTarget(WorkNode &n, int targetTag, const WorkspacePaneSpec &pane, int insTag, WorkspaceDropZone z) {
    if (n.type == WorkspaceSplitNode::Type::Pane) {
        if (n.tag != targetTag) return false;
        const bool horiz = (z == WorkspaceDropZone::Left || z == WorkspaceDropZone::Right);
        const bool first = (z == WorkspaceDropZone::Left || z == WorkspaceDropZone::Top);
        WorkNode ex = n, ins{WorkspaceSplitNode::Type::Pane, pane, Qt::Horizontal, {}, {}, insTag};
        n = WorkNode{WorkspaceSplitNode::Type::Split, {}, horiz ? Qt::Horizontal : Qt::Vertical,
                     {0.5, 0.5}, first ? QList<WorkNode>{ins, ex} : QList<WorkNode>{ex, ins}, 0};
        return true;
    }
    for (WorkNode &c : n.children) if (wrapTaggedTarget(c, targetTag, pane, insTag, z)) return true;
    return false;
}

WorkspaceSplitNode fromWorkNode(const WorkNode &w, const TreePath &path, int findTag, TreePath *foundOut) {
    WorkspaceSplitNode out{w.type, w.pane, w.orientation, w.ratios, {}};
    if (w.type == WorkspaceSplitNode::Type::Pane) {
        if (foundOut && w.tag == findTag) *foundOut = path;
        return out;
    }
    out.children.reserve(w.children.size());
    for (int i = 0; i < w.children.size(); ++i) {
        TreePath cp = path; cp.append(i);
        out.children.append(fromWorkNode(w.children[i], cp, findTag, foundOut));
    }
    return out;
}

void clearActiveRec(WorkspaceSplitNode &n) {
    if (n.type == WorkspaceSplitNode::Type::Pane) { n.pane.active = false; return; }
    for (WorkspaceSplitNode &c : n.children) clearActiveRec(c);
}

void equalizeRec(WorkspaceSplitNode &n) {
    if (n.type != WorkspaceSplitNode::Type::Split || n.children.isEmpty()) return;
    n.ratios.assign(n.children.size(), 1.0 / static_cast<double>(n.children.size()));
    for (WorkspaceSplitNode &c : n.children) equalizeRec(c);
}

void collectPathsRec(const WorkspaceSplitNode &n, TreePath path, QList<TreePath> &out) {
    if (n.type == WorkspaceSplitNode::Type::Pane) { out.append(std::move(path)); return; }
    for (int i = 0; i < n.children.size(); ++i) {
        TreePath cp = path; cp.append(i);
        collectPathsRec(n.children[i], std::move(cp), out);
    }
}

void computeGeomRec(const WorkspaceSplitNode &n, const TreePath &path, const QRectF &b,
                    qreal hitPx, QList<LayoutRectEntry> *rects, QList<DividerHandle> *divs) {
    if (b.width() <= 0.0 || b.height() <= 0.0) return;
    if (n.type == WorkspaceSplitNode::Type::Pane) { if (rects) rects->append({path, b, &n.pane}); return; }
    const int cnt = static_cast<int>(n.children.size());
    if (cnt == 0) return;
    const QList<double> norm = normalizeRatiosSafe(n.ratios, cnt, nullptr);
    const bool horiz = (n.orientation == Qt::Horizontal);
    const double span = horiz ? b.width() : b.height();
    double cur = horiz ? b.left() : b.top();
    const double endEdge = horiz ? b.right() : b.bottom();
    for (int i = 0; i < cnt; ++i) {
        const double rem = std::max(0.0, endEdge - cur);
        const double ext = (i + 1 == cnt) ? rem : std::min(span * norm[i], std::max(0.0, rem - span * 1e-12 * (cnt - 1 - i)));
        const QRectF cr = horiz ? QRectF(cur, b.top(), ext, b.height()) : QRectF(b.left(), cur, b.width(), ext);
        TreePath cp = path; cp.append(i);
        computeGeomRec(n.children[i], cp, cr, hitPx, rects, divs);
        cur += ext;
        if (divs && i + 1 < cnt && cur < endEdge) {
            const double half = std::max(1.0, hitPx * 0.5);
            const QRectF hit = (horiz ? QRectF(cur - half, b.top(), half * 2.0, b.height())
                                      : QRectF(b.left(), cur - half, b.width(), half * 2.0)).intersected(b);
            divs->append({path, i, n.orientation, hit, norm[i] + norm[i + 1], norm[i], span});
        }
    }
}

} // namespace

WorkspaceSplitNode collapseAndNormalize(WorkspaceSplitNode node, bool *normalizedOut, bool *collapsedOut) {
    if (node.type == WorkspaceSplitNode::Type::Pane) return node;
    const bool hadMismatch = (node.ratios.size() != node.children.size());
    QList<WorkspaceSplitNode> kept;
    QList<double> keptRatios;
    for (qsizetype i = 0; i < node.children.size(); ++i) {
        WorkspaceSplitNode c = collapseAndNormalize(std::move(node.children[i]), normalizedOut, collapsedOut);
        if (c.isValid()) { kept.append(std::move(c)); keptRatios.append(i < node.ratios.size() ? node.ratios[i] : 1.0); }
    }
    if (kept.size() == 1) { if (collapsedOut) *collapsedOut = true; return kept.first(); }
    if (hadMismatch && normalizedOut) *normalizedOut = true;
    node.children = std::move(kept);
    node.ratios = normalizeRatiosSafe(keptRatios, static_cast<int>(node.children.size()), normalizedOut);
    return node;
}

TreeResult dockPane(const WorkspaceSplitNode &root, const TreePath &src, const TreePath &tgt, WorkspaceDropZone z) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    if (z == WorkspaceDropZone::None || src == tgt) return failResult(TreeMutationCode::InvalidDropTarget, root, "invalid_drop_target", QStringLiteral("Cannot drop a pane onto itself."));
    if (!findPaneAt(root, src) || !findPaneAt(root, tgt)) return failResult(TreeMutationCode::InvalidPath, root, "invalid_path", QStringLiteral("Invalid source or target path."));
    if (z == WorkspaceDropZone::CenterSwap) {
        WorkspaceSplitNode next = root;
        std::swap(*findPaneAt(next, src), *findPaneAt(next, tgt));
        logBranch("center_swap");
        return {TreeMutationCode::Ok, std::move(next), tgt, false, {}};
    }
    WorkNode work = toWorkNode(root, {}, src, tgt);
    WorkspacePaneSpec moved;
    bool collapsed = false;
    removeTagged(work, 1, &moved, &collapsed, false);
    wrapTaggedTarget(work, 2, moved, 1, z);
    TreePath newSrc;
    WorkspaceSplitNode next = fromWorkNode(work, {}, 1, &newSrc);
    if (!next.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree_after_dock", QStringLiteral("Dock produced invalid tree."));
    if (collapsed) logBranch("collapse_single_child");
    logBranch("dock_split");
    return {TreeMutationCode::Ok, std::move(next), newSrc, false, {}};
}

TreeResult splitPane(const WorkspaceSplitNode &root, const TreePath &target, Qt::Orientation orient) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    WorkspaceSplitNode next = root;
    WorkspaceSplitNode *leaf = findNodeAtImpl(&next, target);
    if (!leaf || leaf->type != WorkspaceSplitNode::Type::Pane) return failResult(TreeMutationCode::InvalidPath, root, "invalid_path", QStringLiteral("Selected pane path is invalid."));
    WorkspaceSplitNode ex = *leaf, sib{WorkspaceSplitNode::Type::Pane, ex.pane, Qt::Horizontal, {}, {}};
    sib.pane.label.clear();
    sib.pane.active = false;
    *leaf = WorkspaceSplitNode{WorkspaceSplitNode::Type::Split, {}, orient, {0.5, 0.5}, {ex, sib}};
    TreePath sel = target; sel.append(1);
    logBranch("split_pane");
    return {TreeMutationCode::Ok, std::move(next), std::move(sel), false, {}};
}

TreeResult flipParentSplit(const WorkspaceSplitNode &root, const TreePath &target) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    if (!findPaneAt(root, target)) return failResult(TreeMutationCode::InvalidPath, root, "invalid_path", QStringLiteral("Selected pane path is invalid."));
    if (target.isEmpty()) return failResult(TreeMutationCode::GuardedSinglePane, root, "flip_single_pane", QStringLiteral("Single pane has no parent split to flip."));
    WorkspaceSplitNode next = root;
    WorkspaceSplitNode *p = findNodeAtImpl(&next, target.mid(0, target.size() - 1));
    if (!p || p->type != WorkspaceSplitNode::Type::Split) return failResult(TreeMutationCode::InvalidPath, root, "invalid_parent", QStringLiteral("Parent split container not found."));
    p->orientation = (p->orientation == Qt::Horizontal) ? Qt::Vertical : Qt::Horizontal;
    logBranch("flip_split");
    return {TreeMutationCode::Ok, std::move(next), target, false, {}};
}

TreeResult equalizeTree(const WorkspaceSplitNode &root, const TreePath &selected) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    WorkspaceSplitNode next = root;
    equalizeRec(next);
    logBranch("equalize");
    return {TreeMutationCode::Ok, std::move(next), findPaneAt(next, selected) ? selected : activeLeafPath(next), false, {}};
}

TreeResult setActivePane(const WorkspaceSplitNode &root, const TreePath &target) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    if (!findPaneAt(root, target)) return failResult(TreeMutationCode::InvalidPath, root, "invalid_path", QStringLiteral("Target pane path is invalid."));
    WorkspaceSplitNode next = root;
    clearActiveRec(next);
    findPaneAt(next, target)->active = true;
    logBranch("set_active");
    return {TreeMutationCode::Ok, std::move(next), target, false, {}};
}

TreeResult removePane(const WorkspaceSplitNode &root, const TreePath &target) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    if (!findPaneAt(root, target)) return failResult(TreeMutationCode::InvalidPath, root, "invalid_path", QStringLiteral("Target pane path is invalid."));
    if (root.paneCount() <= 1) return failResult(TreeMutationCode::GuardedSinglePane, root, "remove_last_pane", QStringLiteral("At least one pane must remain in a tab."));
    WorkNode work = toWorkNode(root, {}, target, std::nullopt);
    WorkspacePaneSpec removed;
    bool collapsed = false;
    removeTagged(work, 1, &removed, &collapsed, true);
    TreePath nearest;
    WorkspaceSplitNode next = fromWorkNode(work, {}, 3, &nearest);
    if (!findPaneAt(next, nearest)) nearest = firstLeafPath(next);
    if (removed.active) {
        clearActiveRec(next);
        if (WorkspacePaneSpec *p = findPaneAt(next, nearest)) p->active = true;
    }
    if (collapsed) logBranch("collapse_single_child");
    logBranch("remove_pane");
    return {TreeMutationCode::Ok, std::move(next), std::move(nearest), false, {}};
}

TreeResult updateSplitRatio(const WorkspaceSplitNode &root, const TreePath &parentPath, int childIdx, double newFirst) {
    if (!root.isValid()) return failResult(TreeMutationCode::InvalidTree, root, "invalid_tree", QStringLiteral("Invalid split tree."));
    WorkspaceSplitNode next = root;
    WorkspaceSplitNode *p = findNodeAtImpl(&next, parentPath);
    if (!p || p->type != WorkspaceSplitNode::Type::Split || childIdx < 0 ||
        childIdx + 1 >= p->children.size() || p->ratios.size() != p->children.size()) {
        return failResult(TreeMutationCode::InvalidPath, root, "invalid_divider", QStringLiteral("Invalid split divider."));
    }
    const double pairSum = p->ratios[childIdx] + p->ratios[childIdx + 1];
    if (!std::isfinite(pairSum) || pairSum <= 0.0 || !std::isfinite(newFirst)) {
        return failResult(TreeMutationCode::InvalidRatios, root, "invalid_ratios", QStringLiteral("Non-finite or non-positive split ratio."));
    }
    const double effMin = std::min(kMinSplitRatio, pairSum * 0.5);
    const double hi = std::max(effMin, pairSum - effMin);
    const double r1 = std::clamp(newFirst, effMin, hi);
    const double r2 = pairSum - r1;
    if (!std::isfinite(r1) || !std::isfinite(r2) || r1 <= 0.0 || r2 <= 0.0) {
        return failResult(TreeMutationCode::InvalidRatios, root, "invalid_post_clamp_ratios", QStringLiteral("Split ratios became invalid after clamping."));
    }
    const bool clamped = (r1 != newFirst);
    p->ratios[childIdx] = r1;
    p->ratios[childIdx + 1] = r2;
    if (clamped) logSeam("BOUNDARY_FAULT", "workspace.tree.ratio_clamped", "reason", "divider_clamped");
    logBranch("resize_ratio");
    return {TreeMutationCode::Ok, std::move(next), activeLeafPath(next), clamped, {}};
}

QList<LayoutRectEntry> computeLayoutRects(const WorkspaceSplitNode &root, const QRectF &bounds) {
    QList<LayoutRectEntry> out;
    computeGeomRec(root, {}, bounds, 0.0, &out, nullptr);
    return out;
}

QList<DividerHandle> computeDividerHandles(const WorkspaceSplitNode &root, const QRectF &bounds, qreal hitPx) {
    QList<DividerHandle> out;
    computeGeomRec(root, {}, bounds, hitPx, nullptr, &out);
    return out;
}

std::optional<DividerHandle> hitTestDivider(const QList<DividerHandle> &handles, const QPointF &pos) {
    std::optional<DividerHandle> best;
    double bestDist = std::numeric_limits<double>::max();
    for (const DividerHandle &h : handles) {
        if (!h.hitRect.contains(pos)) continue;
        const double d = (h.orientation == Qt::Horizontal) ? std::abs(pos.x() - h.hitRect.center().x())
                                                           : std::abs(pos.y() - h.hitRect.center().y());
        if (d < bestDist) { bestDist = d; best = h; }
    }
    return best;
}

std::optional<DropHit> hitTestDropZone(const QList<LayoutRectEntry> &rects, const TreePath &src, const QPointF &pos) {
    for (const LayoutRectEntry &e : rects) {
        if (!e.rect.contains(pos)) continue;
        if (e.path == src || e.rect.width() <= 0.0 || e.rect.height() <= 0.0) return std::nullopt;
        const double nx = (pos.x() - e.rect.left()) / e.rect.width();
        const double ny = (pos.y() - e.rect.top()) / e.rect.height();
        const double eL = nx, eR = 1.0 - nx, eT = ny, eB = 1.0 - ny;
        const double m = std::min({eL, eR, eT, eB});
        if (m >= 0.25) {
            const double pad = std::min({4.0, e.rect.width() * 0.2, e.rect.height() * 0.2});
            return DropHit{e.path, WorkspaceDropZone::CenterSwap, e.rect.adjusted(pad, pad, -pad, -pad), QStringLiteral("Swap Panes")};
        }
        if (m == eL) return DropHit{e.path, WorkspaceDropZone::Left, QRectF(e.rect.left(), e.rect.top(), e.rect.width() * 0.5, e.rect.height()), QStringLiteral("Dock Left")};
        if (m == eR) return DropHit{e.path, WorkspaceDropZone::Right, QRectF(e.rect.right() - e.rect.width() * 0.5, e.rect.top(), e.rect.width() * 0.5, e.rect.height()), QStringLiteral("Dock Right")};
        if (m == eT) return DropHit{e.path, WorkspaceDropZone::Top, QRectF(e.rect.left(), e.rect.top(), e.rect.width(), e.rect.height() * 0.5), QStringLiteral("Dock Top")};
        return DropHit{e.path, WorkspaceDropZone::Bottom, QRectF(e.rect.left(), e.rect.bottom() - e.rect.height() * 0.5, e.rect.width(), e.rect.height() * 0.5), QStringLiteral("Dock Bottom")};
    }
    return std::nullopt;
}

WorkspacePaneSpec *findPaneAt(WorkspaceSplitNode &root, const TreePath &path) {
    WorkspaceSplitNode *n = findNodeAtImpl(&root, path);
    return (n && n->type == WorkspaceSplitNode::Type::Pane) ? &n->pane : nullptr;
}

const WorkspacePaneSpec *findPaneAt(const WorkspaceSplitNode &root, const TreePath &path) {
    const WorkspaceSplitNode *n = findNodeAtImpl(&root, path);
    return (n && n->type == WorkspaceSplitNode::Type::Pane) ? &n->pane : nullptr;
}

TreePath firstLeafPath(const WorkspaceSplitNode &root) {
    TreePath path;
    const WorkspaceSplitNode *cur = &root;
    while (cur->type == WorkspaceSplitNode::Type::Split && !cur->children.isEmpty()) {
        path.append(0); cur = &cur->children.first();
    }
    return path;
}

TreePath activeLeafPath(const WorkspaceSplitNode &root) {
    const QList<TreePath> all = collectPanePaths(root);
    for (const TreePath &p : all) if (const auto *pane = findPaneAt(root, p); pane && pane->active) return p;
    return all.isEmpty() ? TreePath{} : all.first();
}

QList<TreePath> collectPanePaths(const WorkspaceSplitNode &root) {
    QList<TreePath> out; collectPathsRec(root, {}, out); return out;
}

} // namespace GhosttyUnionWorkspace
