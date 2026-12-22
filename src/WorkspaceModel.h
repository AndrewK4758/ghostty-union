#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <Qt>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace GhosttyUnionWorkspace {

enum class CommandScope {
    Global,
    Preset,
    Pane,
};

struct SavedCommand {
    QString id;
    QString label;
    QString command;
    CommandScope scope = CommandScope::Global;
    QString presetId;
    QString paneLabel;
    int sortOrder = 0;
};

struct WorkspacePaneSpec {
    QString label;
    QString cwd;
    QString shellProfileId;
    QString shellProgram;
    QStringList shellArgs;
    bool active = false;
};

struct WorkspaceSplitNode {
    enum class Type {
        Pane,
        Split,
    };

    Type type = Type::Pane;
    WorkspacePaneSpec pane;
    Qt::Orientation orientation = Qt::Horizontal;
    QList<double> ratios;
    QList<WorkspaceSplitNode> children;

    [[nodiscard]] bool isValid() const {
        if (type == Type::Pane) {
            return true;
        }
        if (children.size() < 2 || ratios.size() != children.size()) {
            return false;
        }
        for (double r : ratios) {
            if (!std::isfinite(r) || r <= 0.0) {
                return false;
            }
        }
        return std::ranges::all_of(children, [](const WorkspaceSplitNode &child) {
            return child.isValid();
        });
    }

    [[nodiscard]] int paneCount() const {
        if (type == Type::Pane) {
            return 1;
        }
        int total = 0;
        for (const WorkspaceSplitNode &child : children) {
            total += child.paneCount();
        }
        return total;
    }
};

struct WorkspaceTabSpec {
    QString title;
    bool zoomed = false;
    WorkspaceSplitNode root;

    [[nodiscard]] bool isValid() const { return root.isValid(); }
    [[nodiscard]] int paneCount() const { return root.paneCount(); }
};

struct WorkspacePreset {
    QString id;
    QString name;
    int activeTabIndex = 0;
    QList<WorkspaceTabSpec> tabs;

    [[nodiscard]] bool isValid() const {
        if (id.trimmed().isEmpty() || name.trimmed().isEmpty() || tabs.isEmpty()) {
            return false;
        }
        return std::ranges::all_of(tabs, [](const WorkspaceTabSpec &tab) {
            return tab.isValid();
        });
    }
};

struct WorkspaceTabCapture {
    WorkspaceTabSpec spec;
    QString liveTitleHint; // transient only; never persisted into workspaces.json
};

struct WorkspaceCaptureSnapshot {
    WorkspacePreset preset;
    QStringList liveTabTitleHints; // 1:1 with preset.tabs; transient only
};

struct WorkspaceDocument {
    int version = 1;
    uint64_t revision = 0;
    QList<WorkspacePreset> presets;
    QList<SavedCommand> commands;
};

struct WorkspaceLoadResult {
    WorkspaceDocument document;
    QByteArray contentSha256;
    bool existed = false;
    bool corrupt = false;
    QString resolvedPath;
    QString diagnostic;
};

struct WorkspaceSaveResult {
    bool ok = false;
    bool conflictRetried = false;
    uint64_t revision = 0;
    QByteArray contentSha256;
    QString diagnostic;
};

} // namespace GhosttyUnionWorkspace
