#pragma once

#include "SessionState.h"
#include "WorkspaceModel.h"

#include <QJsonObject>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

namespace GhosttyUnionWorkspace {

inline constexpr qint64 kMaxWorkspacesFileBytes = 2 * 1024 * 1024;
inline constexpr int kCurrentWorkspacesVersion = 1;

[[nodiscard]] QString resolveWorkspacesFilePath(const QString &overridePath = {});

[[nodiscard]] QJsonObject documentToJson(const WorkspaceDocument &doc);
[[nodiscard]] std::optional<WorkspaceDocument> documentFromJson(const QJsonObject &obj,
                                                                QString *errorOut = nullptr);

[[nodiscard]] WorkspaceLoadResult loadDocument(const QString &filePath = {});

[[nodiscard]] WorkspaceSaveResult mutateDocumentLocked(
    const std::function<bool(WorkspaceDocument &, QString &)> &mutator,
    const QString &filePath = {},
    bool allowReplaceCorrupt = false,
    std::optional<uint64_t> expectedRevision = std::nullopt,
    uint64_t epoch = 0);

[[nodiscard]] WorkspacePreset capturePresetFromSession(
    const QString &id,
    const QString &name,
    const GhosttyUnionSession::SessionWindowState &windowState);

[[nodiscard]] GhosttyUnionSession::SessionTabState toSessionTabState(
    const WorkspaceTabSpec &tabSpec,
    QList<QString> *leafLabelsOut = nullptr);

} // namespace GhosttyUnionWorkspace
