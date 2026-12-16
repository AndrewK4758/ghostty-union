#include "WorkspaceStore.h"

#include "CommandFilter.h"

#include <QJsonArray>
#include <QUuid>

#include <algorithm>
#include <cmath>

namespace GhosttyUnionWorkspace {

namespace {

QList<double> normalizeRatios(const QList<double> &raw, int count) {
    QList<double> out;
    if (count <= 0) {
        return out;
    }
    out.reserve(count);
    double sum = 0.0;
    bool allValid = (raw.size() == count);
    if (allValid) {
        for (double r : raw) {
            if (!std::isfinite(r) || r <= 0.0) {
                allValid = false;
                break;
            }
            sum += r;
        }
    }
    if (!allValid || sum <= 0.0) {
        const double eq = 1.0 / static_cast<double>(count);
        for (int i = 0; i < count; ++i) {
            out.append(eq);
        }
        return out;
    }
    for (double r : raw) {
        out.append(r / sum);
    }
    return out;
}

WorkspaceSplitNode collapseSingleChildSplits(WorkspaceSplitNode node) {
    if (node.type == WorkspaceSplitNode::Type::Pane) {
        return node;
    }
    QList<WorkspaceSplitNode> kept;
    QList<double> keptRatios;
    for (qsizetype i = 0; i < node.children.size(); ++i) {
        WorkspaceSplitNode child = collapseSingleChildSplits(node.children[i]);
        if (child.isValid()) {
            kept.append(std::move(child));
            keptRatios.append(i < node.ratios.size() ? node.ratios[i] : 1.0);
        }
    }
    if (kept.size() == 1) {
        return kept.first();
    }
    node.children = std::move(kept);
    node.ratios = normalizeRatios(keptRatios, static_cast<int>(node.children.size()));
    return node;
}

QJsonObject splitNodeToJson(const WorkspaceSplitNode &rawNode) {
    const WorkspaceSplitNode node = collapseSingleChildSplits(rawNode);
    QJsonObject obj;
    if (node.type == WorkspaceSplitNode::Type::Pane) {
        obj.insert(QStringLiteral("type"), QStringLiteral("pane"));
        if (!node.pane.label.trimmed().isEmpty()) {
            obj.insert(QStringLiteral("label"), node.pane.label.trimmed());
        }
        if (!node.pane.cwd.isEmpty()) {
            obj.insert(QStringLiteral("cwd"), node.pane.cwd);
        }
        if (!node.pane.shellProfileId.trimmed().isEmpty()) {
            obj.insert(QStringLiteral("shellProfileId"), node.pane.shellProfileId.trimmed());
        }
        if (!node.pane.shellProgram.trimmed().isEmpty()) {
            obj.insert(QStringLiteral("shellProgram"), node.pane.shellProgram.trimmed());
            if (!node.pane.shellArgs.isEmpty()) {
                QJsonArray args;
                for (const QString &a : node.pane.shellArgs) {
                    args.append(a);
                }
                obj.insert(QStringLiteral("shellArgs"), args);
            }
        }
        if (node.pane.active) {
            obj.insert(QStringLiteral("active"), true);
        }
        return obj;
    }

    obj.insert(QStringLiteral("type"), QStringLiteral("split"));
    obj.insert(QStringLiteral("orientation"),
               node.orientation == Qt::Vertical ? QStringLiteral("vertical")
                                                : QStringLiteral("horizontal"));
    const QList<double> norm = normalizeRatios(node.ratios, static_cast<int>(node.children.size()));
    QJsonArray ratiosArr;
    for (double r : norm) {
        ratiosArr.append(r);
    }
    obj.insert(QStringLiteral("ratios"), ratiosArr);
    QJsonArray childrenArr;
    for (const WorkspaceSplitNode &child : node.children) {
        childrenArr.append(splitNodeToJson(child));
    }
    obj.insert(QStringLiteral("children"), childrenArr);
    return obj;
}

std::optional<WorkspaceSplitNode> splitNodeFromJson(const QJsonObject &obj) {
    const QString typeStr = obj.value(QStringLiteral("type")).toString();
    if (typeStr == QStringLiteral("pane")) {
        WorkspaceSplitNode node;
        node.type = WorkspaceSplitNode::Type::Pane;
        node.pane.label = obj.value(QStringLiteral("label")).toString().trimmed();
        node.pane.cwd = obj.value(QStringLiteral("cwd")).toString();
        node.pane.shellProfileId = obj.value(QStringLiteral("shellProfileId")).toString().trimmed();
        node.pane.shellProgram = obj.value(QStringLiteral("shellProgram")).toString().trimmed();
        if (obj.value(QStringLiteral("shellArgs")).isArray()) {
            for (const QJsonValue &v : obj.value(QStringLiteral("shellArgs")).toArray()) {
                if (v.isString()) {
                    node.pane.shellArgs.append(v.toString());
                }
            }
        }
        node.pane.active = obj.value(QStringLiteral("active")).toBool(false);
        return node;
    }
    if (typeStr != QStringLiteral("split")) {
        return std::nullopt;
    }
    WorkspaceSplitNode node;
    node.type = WorkspaceSplitNode::Type::Split;
    node.orientation = obj.value(QStringLiteral("orientation")).toString() == QStringLiteral("vertical")
                           ? Qt::Vertical
                           : Qt::Horizontal;
    const QJsonArray childrenArr = obj.value(QStringLiteral("children")).toArray();
    const QJsonArray ratiosArr = obj.value(QStringLiteral("ratios")).toArray();
    for (qsizetype i = 0; i < childrenArr.size(); ++i) {
        if (!childrenArr[i].isObject()) {
            continue;
        }
        auto child = splitNodeFromJson(childrenArr[i].toObject());
        if (child && child->isValid()) {
            node.children.append(std::move(*child));
            node.ratios.append(i < ratiosArr.size() ? ratiosArr[i].toDouble(1.0) : 1.0);
        }
    }
    node = collapseSingleChildSplits(std::move(node));
    return node.isValid() ? std::optional<WorkspaceSplitNode>(std::move(node)) : std::nullopt;
}

QString scopeToString(CommandScope scope) {
    switch (scope) {
    case CommandScope::Global:
        return QStringLiteral("global");
    case CommandScope::Preset:
        return QStringLiteral("preset");
    case CommandScope::Pane:
        return QStringLiteral("pane");
    }
    return QStringLiteral("global");
}

std::optional<CommandScope> scopeFromString(const QString &str) {
    if (str == QStringLiteral("global")) return CommandScope::Global;
    if (str == QStringLiteral("preset")) return CommandScope::Preset;
    if (str == QStringLiteral("pane")) return CommandScope::Pane;
    return std::nullopt;
}

WorkspaceSplitNode sessionNodeToWorkspace(const GhosttyUnionSession::SessionSplitNode &src) {
    if (src.type == GhosttyUnionSession::SessionSplitNode::Type::Terminal) {
        WorkspaceSplitNode out;
        out.type = WorkspaceSplitNode::Type::Pane;
        out.pane.cwd = src.cwd;
        out.pane.shellProfileId = src.shellProfileId.trimmed();
        out.pane.shellProgram = src.shellProgram.trimmed();
        out.pane.shellArgs = src.shellArgs;
        out.pane.active = src.active;
        return out;
    }
    WorkspaceSplitNode out;
    out.type = WorkspaceSplitNode::Type::Split;
    out.orientation = src.orientation;
    out.ratios = src.ratios;
    for (const auto &child : src.children) {
        out.children.append(sessionNodeToWorkspace(child));
    }
    return collapseSingleChildSplits(std::move(out));
}

GhosttyUnionSession::SessionSplitNode workspaceNodeToSession(const WorkspaceSplitNode &src,
                                                             QList<QString> *leafLabelsOut) {
    const WorkspaceSplitNode node = collapseSingleChildSplits(src);
    if (node.type == WorkspaceSplitNode::Type::Pane) {
        GhosttyUnionSession::SessionSplitNode out;
        out.type = GhosttyUnionSession::SessionSplitNode::Type::Terminal;
        out.cwd = node.pane.cwd;
        out.active = node.pane.active;
        out.paneId.clear();
        out.shellProfileId = node.pane.shellProfileId.trimmed();
        out.shellProgram = node.pane.shellProgram.trimmed();
        out.shellArgs = node.pane.shellArgs;
        if (leafLabelsOut) {
            leafLabelsOut->append(node.pane.label.trimmed());
        }
        return out;
    }
    GhosttyUnionSession::SessionSplitNode out;
    out.type = GhosttyUnionSession::SessionSplitNode::Type::Split;
    out.orientation = node.orientation;
    out.ratios = normalizeRatios(node.ratios, static_cast<int>(node.children.size()));
    for (const auto &child : node.children) {
        out.children.append(workspaceNodeToSession(child, leafLabelsOut));
    }
    return out;
}

} // namespace

QJsonObject documentToJson(const WorkspaceDocument &doc) {
    QJsonObject root;
    root.insert(QStringLiteral("version"), kCurrentWorkspacesVersion);
    root.insert(QStringLiteral("revision"), static_cast<qint64>(doc.revision));

    QJsonArray presetsArr;
    for (const WorkspacePreset &p : doc.presets) {
        if (!p.isValid()) continue;
        QJsonObject po;
        po.insert(QStringLiteral("id"), p.id.trimmed());
        po.insert(QStringLiteral("name"), p.name.trimmed());
        po.insert(QStringLiteral("activeTabIndex"),
                  std::clamp(p.activeTabIndex, 0, static_cast<int>(p.tabs.size()) - 1));
        QJsonArray tabsArr;
        for (const WorkspaceTabSpec &t : p.tabs) {
            if (!t.isValid()) continue;
            QJsonObject to;
            to.insert(QStringLiteral("title"), t.title);
            if (t.zoomed) to.insert(QStringLiteral("zoomed"), true);
            to.insert(QStringLiteral("root"), splitNodeToJson(t.root));
            tabsArr.append(to);
        }
        po.insert(QStringLiteral("tabs"), tabsArr);
        presetsArr.append(po);
    }
    root.insert(QStringLiteral("presets"), presetsArr);

    QJsonArray cmdsArr;
    for (const SavedCommand &c : doc.commands) {
        const auto valid = validateSavedCommandInput(c.command);
        if (!valid.valid || c.id.trimmed().isEmpty()) continue;
        QJsonObject co;
        co.insert(QStringLiteral("id"), c.id.trimmed());
        if (!c.label.trimmed().isEmpty()) co.insert(QStringLiteral("label"), c.label.trimmed());
        co.insert(QStringLiteral("command"), valid.normalized);
        co.insert(QStringLiteral("scope"), scopeToString(c.scope));
        if (c.scope != CommandScope::Global && !c.presetId.trimmed().isEmpty()) {
            co.insert(QStringLiteral("presetId"), c.presetId.trimmed());
        }
        if (c.scope == CommandScope::Pane && !c.paneLabel.trimmed().isEmpty()) {
            co.insert(QStringLiteral("paneLabel"), c.paneLabel.trimmed());
        }
        co.insert(QStringLiteral("sortOrder"), c.sortOrder);
        cmdsArr.append(co);
    }
    root.insert(QStringLiteral("commands"), cmdsArr);
    return root;
}

std::optional<WorkspaceDocument> documentFromJson(const QJsonObject &obj, QString *errorOut) {
    const int ver = obj.value(QStringLiteral("version")).toInt(0);
    if (ver != kCurrentWorkspacesVersion) {
        if (errorOut) *errorOut = QStringLiteral("Unsupported workspaces.json schema version: %1").arg(ver);
        return std::nullopt;
    }
    if ((obj.contains(QStringLiteral("presets")) && !obj.value(QStringLiteral("presets")).isArray()) ||
        (obj.contains(QStringLiteral("commands")) && !obj.value(QStringLiteral("commands")).isArray())) {
        if (errorOut) *errorOut = QStringLiteral("Invalid presets or commands array in workspaces.json.");
        return std::nullopt;
    }

    WorkspaceDocument doc;
    doc.version = ver;
    const qint64 rev = obj.value(QStringLiteral("revision")).toInteger(0);
    doc.revision = rev > 0 ? static_cast<uint64_t>(rev) : 0ULL;

    for (const QJsonValue &pv : obj.value(QStringLiteral("presets")).toArray()) {
        if (!pv.isObject()) continue;
        const QJsonObject po = pv.toObject();
        WorkspacePreset preset;
        preset.id = po.value(QStringLiteral("id")).toString().trimmed();
        preset.name = po.value(QStringLiteral("name")).toString().trimmed();
        preset.activeTabIndex = po.value(QStringLiteral("activeTabIndex")).toInt(0);
        for (const QJsonValue &tv : po.value(QStringLiteral("tabs")).toArray()) {
            if (!tv.isObject()) continue;
            const QJsonObject to = tv.toObject();
            auto root = splitNodeFromJson(to.value(QStringLiteral("root")).toObject());
            if (!root || !root->isValid()) continue;
            WorkspaceTabSpec tab;
            tab.title = to.value(QStringLiteral("title")).toString();
            tab.zoomed = to.value(QStringLiteral("zoomed")).toBool(false);
            tab.root = std::move(*root);
            preset.tabs.append(std::move(tab));
        }
        if (preset.isValid()) {
            preset.activeTabIndex =
                std::clamp(preset.activeTabIndex, 0, static_cast<int>(preset.tabs.size()) - 1);
            doc.presets.append(std::move(preset));
        }
    }

    int fallbackOrder = 0;
    for (const QJsonValue &cv : obj.value(QStringLiteral("commands")).toArray()) {
        if (!cv.isObject()) continue;
        const QJsonObject co = cv.toObject();
        const auto scope =
            scopeFromString(co.value(QStringLiteral("scope")).toString(QStringLiteral("global")));
        const auto valid = validateSavedCommandInput(co.value(QStringLiteral("command")).toString());
        if (!scope.has_value() || !valid.valid) continue;
        SavedCommand cmd;
        cmd.id = co.value(QStringLiteral("id")).toString().trimmed();
        if (cmd.id.isEmpty()) cmd.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        cmd.label = co.value(QStringLiteral("label")).toString().trimmed();
        cmd.command = valid.normalized;
        cmd.scope = *scope;
        cmd.presetId = co.value(QStringLiteral("presetId")).toString().trimmed();
        cmd.paneLabel = co.value(QStringLiteral("paneLabel")).toString().trimmed();
        cmd.sortOrder = co.value(QStringLiteral("sortOrder")).toInt(fallbackOrder++);
        doc.commands.append(std::move(cmd));
    }
    return doc;
}

WorkspacePreset capturePresetFromSession(const QString &id,
                                         const QString &name,
                                         const GhosttyUnionSession::SessionWindowState &windowState) {
    WorkspacePreset preset;
    preset.id = id.trimmed().isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id.trimmed();
    preset.name = name.trimmed();
    for (const auto &srcTab : windowState.tabs) {
        if (!srcTab.isValid()) continue;
        WorkspaceTabSpec tab;
        tab.title = srcTab.customTitle;
        tab.zoomed = srcTab.zoomed;
        tab.root = sessionNodeToWorkspace(srcTab.root);
        if (tab.isValid()) preset.tabs.append(std::move(tab));
    }
    if (!preset.tabs.isEmpty()) {
        preset.activeTabIndex =
            std::clamp(windowState.activeTabIndex, 0, static_cast<int>(preset.tabs.size()) - 1);
    }
    return preset;
}

GhosttyUnionSession::SessionTabState toSessionTabState(const WorkspaceTabSpec &tabSpec,
                                                       QList<QString> *leafLabelsOut) {
    if (leafLabelsOut) leafLabelsOut->clear();
    GhosttyUnionSession::SessionTabState tab;
    tab.customTitle = tabSpec.title;
    tab.zoomed = tabSpec.zoomed;
    tab.root = workspaceNodeToSession(tabSpec.root, leafLabelsOut);
    return tab;
}

} // namespace GhosttyUnionWorkspace
