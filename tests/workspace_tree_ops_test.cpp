#include <QFont>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "TestStderrCapture.h"
#include "WorkspaceModalTheme.h"
#include "WorkspaceModel.h"
#include "WorkspaceRegistry.h"
#include "WorkspaceStore.h"
#include "WorkspaceTreeOps.h"

#include <cmath>
#include <limits>
#include <numeric>

using namespace GhosttyUnionWorkspace;
using GhosttyUnionTest::captureStderr;

namespace {
constexpr double kEps = 1e-6;

WorkspaceSplitNode leaf(const QString &lbl, bool act = false, const QString &cwd = {}, const QString &prof = {}) {
    WorkspaceSplitNode n;
    n.pane = {lbl, cwd, prof, {}, {}, act};
    return n;
}

WorkspaceSplitNode split(Qt::Orientation o, QList<double> r, QList<WorkspaceSplitNode> c) {
    return {WorkspaceSplitNode::Type::Split, {}, o, std::move(r), std::move(c)};
}

double sumOf(const QList<double> &r) { return std::accumulate(r.cbegin(), r.cend(), 0.0); }

int activeCount(const WorkspaceSplitNode &root) {
    int n = 0;
    for (const TreePath &p : collectPanePaths(root)) {
        if (const auto *pane = findPaneAt(root, p); pane && pane->active) ++n;
    }
    return n;
}

bool hasJsonKey(const QJsonValue &val, const QString &key) {
    if (val.isObject()) {
        const QJsonObject obj = val.toObject();
        if (obj.contains(key)) return true;
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (hasJsonKey(it.value(), key)) return true;
        }
    } else if (val.isArray()) {
        for (const QJsonValue &el : val.toArray()) if (hasJsonKey(el, key)) return true;
    }
    return false;
}
} // namespace

class WorkspaceTreeOpsTest final : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void testLayoutRectsDividersAndSixPaneBounds() {
        const WorkspaceSplitNode nested = split(Qt::Horizontal, {0.30, 0.70}, {
            leaf(QStringLiteral("A"), true),
            split(Qt::Vertical, {0.40, 0.60}, {leaf(QStringLiteral("B")), leaf(QStringLiteral("C"))})});
        const QRectF b(0.0, 0.0, 500.0, 300.0);
        const auto rects = computeLayoutRects(nested, b);
        QCOMPARE(rects.size(), 3);
        QVERIFY(qAbs(rects[0].rect.width() - 150.0) < 0.01 && qAbs(rects[0].rect.height() - 300.0) < 0.01);
        QVERIFY(qAbs(rects[1].rect.x() - 150.0) < 0.01 && qAbs(rects[1].rect.height() - 120.0) < 0.01);
        QVERIFY(qAbs(rects[2].rect.y() - 120.0) < 0.01 && qAbs(rects[2].rect.height() - 180.0) < 0.01);
        const auto divs = computeDividerHandles(nested, b, 8.0);
        QCOMPARE(divs.size(), 2);
        const auto hit = hitTestDivider(divs, QPointF(150.0, 150.0));
        QVERIFY(hit.has_value() && hit->parentPath.isEmpty() && hit->childIndex == 0);
        QVERIFY(qAbs(hit->parentSpanPx - 500.0) < 0.01);

        const WorkspaceSplitNode six = split(Qt::Horizontal, {0.25, 0.35, 0.40}, {
            split(Qt::Vertical, {0.5, 0.5}, {leaf(QStringLiteral("1"), true), leaf(QStringLiteral("2"))}),
            split(Qt::Vertical, {0.3, 0.7}, {leaf(QStringLiteral("3")),
                split(Qt::Horizontal, {0.5, 0.5}, {leaf(QStringLiteral("4")), leaf(QStringLiteral("5"))})}),
            leaf(QStringLiteral("6"))});
        const QRectF sb(0.0, 0.0, 620.0, 260.0);
        const auto srects = computeLayoutRects(six, sb);
        QCOMPARE(srects.size(), 6);
        for (int i = 0; i < srects.size(); ++i) {
            QVERIFY(srects[i].rect.width() > 0.0 && srects[i].rect.height() > 0.0);
            QVERIFY(sb.contains(srects[i].rect.adjusted(0.01, 0.01, -0.01, -0.01)));
            for (int j = i + 1; j < srects.size(); ++j) {
                const QRectF inter = srects[i].rect.intersected(srects[j].rect);
                QVERIFY(inter.width() < 0.01 || inter.height() < 0.01);
            }
        }
    }

    void testDockZonesTargetTrackingAndCollapse() {
        const WorkspaceSplitNode two = split(Qt::Horizontal, {0.35, 0.65}, {
            leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B"))});
        const auto rects = computeLayoutRects(two, QRectF(0.0, 0.0, 400.0, 200.0));
        QVERIFY(!hitTestDropZone(rects, {0}, QPointF(50.0, 100.0)).has_value());
        const auto zC = hitTestDropZone(rects, {0}, QPointF(270.0, 100.0));
        const auto zL = hitTestDropZone(rects, {0}, QPointF(150.0, 100.0));
        const auto zR = hitTestDropZone(rects, {0}, QPointF(390.0, 100.0));
        const auto zT = hitTestDropZone(rects, {0}, QPointF(270.0, 10.0));
        const auto zB = hitTestDropZone(rects, {0}, QPointF(270.0, 190.0));
        QVERIFY(zC && zL && zR && zT && zB);
        QCOMPARE(zC->zone, WorkspaceDropZone::CenterSwap);
        QCOMPARE(zL->zone, WorkspaceDropZone::Left);
        QCOMPARE(zR->zone, WorkspaceDropZone::Right);
        QCOMPARE(zT->zone, WorkspaceDropZone::Top);
        QCOMPARE(zB->zone, WorkspaceDropZone::Bottom);

        TreeResult sw;
        const QString swLog = captureStderr([&]() { sw = dockPane(two, {0}, {1}, WorkspaceDropZone::CenterSwap); });
        QVERIFY(sw.ok() && sw.root.isValid());
        QCOMPARE(findPaneAt(sw.root, {0})->label, QStringLiteral("B"));
        QCOMPARE(findPaneAt(sw.root, {1})->label, QStringLiteral("A"));
        QVERIFY(qAbs(sw.root.ratios[0] - 0.35) < kEps);
        QVERIFY(swLog.contains(QStringLiteral("branch=center_swap")));

        for (const auto &[z, o, a, bLbl] : QList<std::tuple<WorkspaceDropZone, Qt::Orientation, QString, QString>>{
                 {WorkspaceDropZone::Left, Qt::Horizontal, QStringLiteral("A"), QStringLiteral("B")},
                 {WorkspaceDropZone::Right, Qt::Horizontal, QStringLiteral("B"), QStringLiteral("A")},
                 {WorkspaceDropZone::Top, Qt::Vertical, QStringLiteral("A"), QStringLiteral("B")},
                 {WorkspaceDropZone::Bottom, Qt::Vertical, QStringLiteral("B"), QStringLiteral("A")}}) {
            const TreeResult r = dockPane(two, {0}, {1}, z);
            QVERIFY(r.ok() && r.root.isValid() && r.root.orientation == o && r.root.children.size() == 2);
            QCOMPARE(findPaneAt(r.root, {0})->label, a);
            QCOMPARE(findPaneAt(r.root, {1})->label, bLbl);
            QVERIFY(qAbs(r.root.ratios[0] - 0.5) < kEps && qAbs(r.root.ratios[1] - 0.5) < kEps);
        }

        // Index-shift regression: source=[0], target=[2] in 3-child split
        const WorkspaceSplitNode three = split(Qt::Horizontal, {0.2, 0.3, 0.5}, {
            leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B")), leaf(QStringLiteral("C"))});
        const TreeResult shifted = dockPane(three, {0}, {2}, WorkspaceDropZone::Top);
        QVERIFY(shifted.ok() && shifted.root.isValid());
        QCOMPARE(findPaneAt(shifted.root, {0})->label, QStringLiteral("B"));
        QCOMPARE(shifted.root.children[1].orientation, Qt::Vertical);
        QCOMPARE(findPaneAt(shifted.root, {1, 0})->label, QStringLiteral("A"));
        QCOMPARE(findPaneAt(shifted.root, {1, 1})->label, QStringLiteral("C"));
        QCOMPARE(findPaneAt(shifted.root, shifted.selectedPath)->label, QStringLiteral("A"));

        // Single-child collapse when dragging out of nested split
        const WorkspaceSplitNode nested = split(Qt::Horizontal, {0.5, 0.5}, {
            leaf(QStringLiteral("A"), true),
            split(Qt::Vertical, {0.5, 0.5}, {leaf(QStringLiteral("B")), leaf(QStringLiteral("C"))})});
        TreeResult col;
        const QString colLog = captureStderr([&]() { col = dockPane(nested, {1, 0}, {0}, WorkspaceDropZone::Top); });
        QVERIFY(col.ok() && col.root.isValid() && col.root.children[1].type == WorkspaceSplitNode::Type::Pane);
        QCOMPARE(findPaneAt(col.root, {1})->label, QStringLiteral("C"));
        QVERIFY(colLog.contains(QStringLiteral("branch=collapse_single_child")));
        QVERIFY(colLog.contains(QStringLiteral("branch=dock_split")));
    }

    void testUpdateSplitRatioClampingAndFailClosed() {
        const WorkspaceSplitNode two = split(Qt::Horizontal, {0.5, 0.5}, {
            leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B"))});
        TreeResult low;
        const QString lowLog = captureStderr([&]() { low = updateSplitRatio(two, {}, 0, 0.01); });
        QVERIFY(low.ok() && low.ratioClamped && low.root.isValid());
        QVERIFY(qAbs(low.root.ratios[0] - kMinSplitRatio) < kEps && qAbs(sumOf(low.root.ratios) - 1.0) < kEps);
        QVERIFY(lowLog.contains(QStringLiteral("event_name=workspace.tree.ratio_clamped")));
        QVERIFY(lowLog.contains(QStringLiteral("branch=resize_ratio")));

        const TreeResult high = updateSplitRatio(two, {}, 0, 0.99);
        QVERIFY(high.ok() && high.ratioClamped && high.root.isValid());
        QVERIFY(qAbs(high.root.ratios[1] - kMinSplitRatio) < kEps && qAbs(sumOf(high.root.ratios) - 1.0) < kEps);

        // Asymmetric 3-pane and 13-pane non-inverting clamps
        for (const auto &[ratios, target] : QList<std::pair<QList<double>, double>>{
                 {{0.05, 0.05, 0.90}, 0.01},
                 {{0.03, 0.03, 0.94}, 0.05},
                 {{0.01, 0.01, 0.08, 0.09, 0.09, 0.09, 0.09, 0.09, 0.09, 0.09, 0.09, 0.09, 0.09}, 0.001}}) {
            QList<WorkspaceSplitNode> cs;
            for (int i = 0; i < ratios.size(); ++i) cs.append(leaf(QString::number(i), i == 0));
            const TreeResult r = updateSplitRatio(split(Qt::Horizontal, ratios, cs), {}, 0, target);
            QVERIFY(r.ok() && r.root.isValid() && r.root.ratios[0] > 0.0 && r.root.ratios[1] > 0.0);
            QVERIFY(qAbs((r.root.ratios[0] + r.root.ratios[1]) - (ratios[0] + ratios[1])) < kEps);
            QVERIFY(qAbs(sumOf(r.root.ratios) - 1.0) < kEps);
        }

        const double inf = std::numeric_limits<double>::infinity();
        const double nan = std::numeric_limits<double>::quiet_NaN();
        for (double bad : {nan, inf, -inf}) {
            TreeResult r;
            const QString log = captureStderr([&]() { r = updateSplitRatio(two, {}, 0, bad); });
            QCOMPARE(r.code, TreeMutationCode::InvalidRatios);
            QVERIFY(log.contains(QStringLiteral("event_name=workspace.tree.mutation_rejected")));
        }

        const double dm = std::numeric_limits<double>::denorm_min();
        const TreeResult dmRes = updateSplitRatio(split(Qt::Horizontal, {dm, dm}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), {}, 0, dm);
        QVERIFY(dmRes.ok() && dmRes.root.isValid() && dmRes.root.ratios[0] > 0.0 && dmRes.root.ratios[1] > 0.0);

        TreeResult hugeRes;
        const QString hugeLog = captureStderr([&]() {
            hugeRes = updateSplitRatio(split(Qt::Horizontal, {1e16, 1e16}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), {}, 0, 2e16);
        });
        QCOMPARE(hugeRes.code, TreeMutationCode::InvalidRatios);
        QVERIFY(hugeLog.contains(QStringLiteral("event_name=workspace.tree.mutation_rejected")));

        const double mx = std::numeric_limits<double>::max();
        QCOMPARE(updateSplitRatio(split(Qt::Horizontal, {mx, mx}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), {}, 0, 1.0).code,
                 TreeMutationCode::InvalidRatios);
        TreeResult zeroRes;
        const QString zeroLog = captureStderr([&]() {
            zeroRes = updateSplitRatio(split(Qt::Horizontal, {0.0, 0.0}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), {}, 0, 0.5);
        });
        QCOMPARE(zeroRes.code, TreeMutationCode::InvalidTree);
        QVERIFY(zeroLog.contains(QStringLiteral("event_name=workspace.tree.mutation_rejected")));
    }

    void testSplitFlipEqualizeActiveRemoveAndGuards() {
        const WorkspaceSplitNode single = leaf(QStringLiteral("API"), true, QStringLiteral("/tmp/api"), QStringLiteral("builtin:zsh"));
        TreeResult r1, f1;
        const QString gLog = captureStderr([&]() { r1 = removePane(single, {}); f1 = flipParentSplit(single, {}); });
        QCOMPARE(r1.code, TreeMutationCode::GuardedSinglePane);
        QCOMPARE(f1.code, TreeMutationCode::GuardedSinglePane);
        QVERIFY(gLog.count(QStringLiteral("event_name=workspace.tree.mutation_rejected")) >= 2);

        const TreeResult sp = splitPane(single, {}, Qt::Horizontal);
        QVERIFY(sp.ok() && sp.selectedPath == (TreePath{1}));
        const auto *sib = findPaneAt(sp.root, {1});
        QVERIFY(sib && sib->cwd == QStringLiteral("/tmp/api") && sib->shellProfileId == QStringLiteral("builtin:zsh") && sib->label.isEmpty() && !sib->active);

        const TreeResult fl = flipParentSplit(sp.root, {0});
        QVERIFY(fl.ok() && fl.root.orientation == Qt::Vertical);
        const TreeResult sp2 = splitPane(fl.root, {1}, Qt::Horizontal);
        QVERIFY(sp2.ok() && sp2.root.paneCount() == 3);
        const TreeResult eq = equalizeTree(sp2.root, {1, 1});
        QVERIFY(eq.ok() && qAbs(eq.root.ratios[0] - 0.5) < kEps);
        const TreeResult act = setActivePane(eq.root, {1, 1});
        QVERIFY(act.ok() && activeCount(act.root) == 1 && findPaneAt(act.root, {1, 1})->active);
        const TreeResult rm = removePane(act.root, {1, 1});
        QVERIFY(rm.ok() && rm.root.isValid() && rm.root.paneCount() == 2 && activeCount(rm.root) == 1);
        QCOMPARE(dockPane(rm.root, {0}, {0}, WorkspaceDropZone::Left).code, TreeMutationCode::InvalidDropTarget);
        QCOMPARE(setActivePane(rm.root, {9, 9}).code, TreeMutationCode::InvalidPath);
    }

    void testStrictIsValidCodecLegacyCollapseAndUpsert() {
        QVERIFY(!split(Qt::Horizontal, {1.0}, {leaf(QStringLiteral("A"))}).isValid());
        QVERIFY(!split(Qt::Horizontal, {0.5}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}).isValid());
        QVERIFY(!split(Qt::Horizontal, {0.0, 1.0}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}).isValid());
        QVERIFY(!split(Qt::Horizontal, {-0.2, 1.2}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}).isValid());
        QVERIFY(!split(Qt::Horizontal, {std::numeric_limits<double>::quiet_NaN(), 0.5},
                       {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}).isValid());

        bool repaired = false;
        const WorkspaceSplitNode huge = collapseAndNormalize(
            split(Qt::Horizontal, {1e308, 1e308}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), &repaired);
        QVERIFY(huge.isValid() && repaired && qAbs(huge.ratios[0] - 0.5) < kEps && qAbs(huge.ratios[1] - 0.5) < kEps);

        bool scaledRepaired = false;
        const WorkspaceSplitNode scaled = collapseAndNormalize(
            split(Qt::Horizontal, {35.0, 65.0}, {leaf(QStringLiteral("A")), leaf(QStringLiteral("B"))}), &scaledRepaired);
        QVERIFY(scaled.isValid() && !scaledRepaired && qAbs(scaled.ratios[0] - 0.35) < kEps);

        const QByteArray rawJson = R"({"version":1,"revision":3,"presets":[{"id":"p1","name":"Legacy","activeTabIndex":0,"tabs":[{"title":"Main","root":{"type":"split","orientation":"horizontal","ratios":[1.0],"children":[{"type":"split","orientation":"vertical","ratios":[0.0,-1.0],"children":[{"type":"pane","label":"API","active":true},{"type":"pane","label":"Logs"}]}]}}]}],"commands":[]})";
        QString err;
        std::optional<WorkspaceDocument> doc;
        const QString loadLog = captureStderr([&]() { doc = documentFromJson(QJsonDocument::fromJson(rawJson).object(), &err); });
        QVERIFY(doc.has_value() && doc->presets.size() == 1 && doc->presets[0].tabs[0].root.isValid());
        QCOMPARE(doc->presets[0].tabs[0].root.orientation, Qt::Vertical);
        QVERIFY(qAbs(doc->presets[0].tabs[0].root.ratios[0] - 0.5) < kEps);
        QVERIFY(loadLog.contains(QStringLiteral("event_name=workspace.tree.ratio_clamped")));
        QVERIFY(!hasJsonKey(documentToJson(*doc), QStringLiteral("paneId")));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        WorkspaceRegistry reg(dir.filePath(QStringLiteral("workspaces.json")));
        WorkspacePreset bad{QStringLiteral("bad"), QStringLiteral("Bad"), 0,
                            {{QStringLiteral("T1"), false, split(Qt::Horizontal, {1.0}, {leaf(QStringLiteral("Only"))})}}};
        QString upsertErr;
        bool ok = true;
        const QString rejLog = captureStderr([&]() { ok = reg.upsertPreset(bad, &upsertErr); });
        QVERIFY(!ok && upsertErr.contains(QStringLiteral("split tree")));
        QVERIFY(rejLog.contains(QStringLiteral("event_name=workspace.tree.mutation_rejected")));
        QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("workspaces.json"))));

        // Sub-ULP ratio starvation repairs to equal shares without dropping leaves or leaving orphan dividers
        bool starvedRepaired = false;
        const WorkspaceSplitNode starved = collapseAndNormalize(
            split(Qt::Horizontal, {0.5, 0.5, 1e-17},
                  {leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B")), leaf(QStringLiteral("C"))}),
            &starvedRepaired);
        QVERIFY(starvedRepaired && starved.isValid());
        QVERIFY(qAbs(starved.ratios[0] - (1.0 / 3.0)) < kEps && qAbs(starved.ratios[2] - (1.0 / 3.0)) < kEps);
        QCOMPARE(computeLayoutRects(starved, QRectF(0, 0, 300, 100)).size(), 3);
        QCOMPARE(computeDividerHandles(starved, QRectF(0, 0, 300, 100)).size(), 2);
        bool pairStarved = false;
        const WorkspaceSplitNode pStarved = collapseAndNormalize(
            split(Qt::Horizontal, {0.9999999999999999, 1e-17},
                  {leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B"))}),
            &pairStarved);
        QVERIFY(pairStarved && qAbs(pStarved.ratios[0] - 0.5) < kEps);

        // Unnormalized positive presets normalize identically in memory and on disk
        WorkspacePreset scaledP{QStringLiteral("scaled"), QStringLiteral("Scaled"), 0,
                                {{QStringLiteral("T1"), false,
                                  split(Qt::Horizontal, {35.0, 65.0},
                                        {leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B"))})}}};
        QVERIFY(reg.upsertPreset(scaledP));
        const auto memScaled = reg.presetById(QStringLiteral("scaled"));
        QVERIFY(memScaled && qAbs(memScaled->tabs[0].root.ratios[0] - 0.35) < kEps &&
                qAbs(memScaled->tabs[0].root.ratios[1] - 0.65) < kEps);
        WorkspacePreset hugeP{QStringLiteral("huge"), QStringLiteral("Huge"), 0,
                              {{QStringLiteral("T1"), false,
                                split(Qt::Horizontal, {1e308, 1e308},
                                      {leaf(QStringLiteral("A"), true), leaf(QStringLiteral("B"))})}}};
        bool hugeOk = false;
        const QString hugeLog = captureStderr([&]() { hugeOk = reg.upsertPreset(hugeP); });
        QVERIFY(hugeOk && hugeLog.contains(QStringLiteral("event_name=workspace.tree.ratio_clamped")));
        const auto memHuge = reg.presetById(QStringLiteral("huge"));
        QVERIFY(memHuge && qAbs(memHuge->tabs[0].root.ratios[0] - 0.5) < kEps &&
                qAbs(memHuge->tabs[0].root.ratios[1] - 0.5) < kEps);
        QVERIFY(reg.reloadFromDisk());
        QVERIFY(qAbs(reg.presetById(QStringLiteral("huge"))->tabs[0].root.ratios[0] - 0.5) < kEps);
    }

    void testCrossOsBaseNameAndScaledFonts() {
        QCOMPARE(extractCrossOsBaseName(QStringLiteral(R"(C:\Windows\System32\cmd.exe)")),
                 QStringLiteral("cmd.exe"));
        QCOMPARE(extractCrossOsBaseName(QStringLiteral(R"("C:\Program Files\PowerShell\7\pwsh.exe")")),
                 QStringLiteral("pwsh.exe"));
        QCOMPARE(extractCrossOsBaseName(QStringLiteral("/usr/local/bin/zsh")),
                 QStringLiteral("zsh"));
        QCOMPARE(extractCrossOsBaseName(QStringLiteral("/opt/bin/fish/")),
                 QStringLiteral("fish"));
        QCOMPARE(extractCrossOsBaseName(QStringLiteral("bash")),
                 QStringLiteral("bash"));

        QFont px;
        px.setPixelSize(12);
        const QFont scaledPx = makeScaledUiFont(px, 0.85, 7.5, 9, true);
        QCOMPARE(scaledPx.pixelSize(), 10);
        QVERIFY(scaledPx.pointSizeF() < 0.0);
        QVERIFY(scaledPx.bold());
        QCOMPARE(makeScaledUiFont(px, 0.2, 7.5, 9, false).pixelSize(), 9);

        QFont macPt;
        macPt.setPointSizeF(13.0);
        const QFont scaledMac = makeScaledUiFont(macPt, 0.78, 7.0, 8, true);
        QVERIFY(qAbs(scaledMac.pointSizeF() - (13.0 * 0.78)) < 1e-6);
        QVERIFY(scaledMac.bold());

        QFont winPt;
        winPt.setPointSizeF(9.0);
        const QFont scaledWin = makeScaledUiFont(winPt, 0.78, 7.0, 8, false);
        QCOMPARE(scaledWin.pointSizeF(), 7.02);
        QCOMPARE(makeScaledUiFont(winPt, 0.5, 7.5, 9, false).pointSizeF(), 7.5);
    }
};

QTEST_GUILESS_MAIN(WorkspaceTreeOpsTest)
#include "workspace_tree_ops_test.moc"
