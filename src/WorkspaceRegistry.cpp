#include "WorkspaceRegistry.h"

#include "CommandFilter.h"
#include "WorkspaceStore.h"
#include "WorkspaceTreeOps.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QTextStream>
#include <QUuid>

#include <algorithm>

namespace GhosttyUnionWorkspace {

namespace {

QByteArray computeStateToken(const QString &path) {
    const QFileInfo fi(path);
    if (!fi.exists() && !fi.isSymLink()) return QByteArrayLiteral("state:absent");
    if (fi.isDir()) return QByteArrayLiteral("state:dir");
    const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
    if (fi.size() > kMaxWorkspacesFileBytes) {
        return QByteArrayLiteral("state:oversized:") + QByteArray::number(fi.size()) + ':' +
               QByteArray::number(mtime);
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return QByteArrayLiteral("state:unreadable:") + QByteArray::number(fi.size()) + ':' +
               QByteArray::number(mtime);
    }
    const QByteArray bytes = f.read(kMaxWorkspacesFileBytes + 1);
    if (bytes.size() > kMaxWorkspacesFileBytes) {
        return QByteArrayLiteral("state:oversized:") + QByteArray::number(fi.size()) + ':' +
               QByteArray::number(mtime);
    }
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

bool hasPresetId(const WorkspaceDocument &doc, const QString &presetId) {
    return std::ranges::any_of(doc.presets, [&](const WorkspacePreset &p) {
        return p.id.compare(presetId, Qt::CaseInsensitive) == 0;
    });
}

void logValidationRejected(const char *reason) {
    QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                        << " event_name=workspace.command.validation_rejected"
                        << " reason=" << reason << "\n";
}

} // namespace

WorkspaceRegistry::WorkspaceRegistry(const QString &overridePath, QObject *parent)
    : QObject(parent), m_filePath(resolveWorkspacesFilePath(overridePath)) {
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(kDebounceMs);
    connect(&m_debounceTimer, &QTimer::timeout, this, &WorkspaceRegistry::onDebounceTimeout);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &WorkspaceRegistry::onFilesystemEvent);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &WorkspaceRegistry::onFilesystemEvent);
    if (QCoreApplication *app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, &WorkspaceRegistry::stopWatching);
    }
    loadInitial();
}

WorkspaceRegistry::~WorkspaceRegistry() {
    stopWatching();
}

void WorkspaceRegistry::loadInitial() {
    const WorkspaceLoadResult loaded = loadDocument(m_filePath);
    m_document = loaded.document;
    m_corruptOnDisk = loaded.corrupt;
    m_lastDiagnostic = loaded.diagnostic;
    m_lastContentSha256 =
        !loaded.contentSha256.isEmpty() ? loaded.contentSha256 : computeStateToken(m_filePath);
    armWatchedPaths();
}

bool WorkspaceRegistry::reloadFromDisk() {
    m_debounceTimer.stop();
    loadInitial();
    ++m_reloadEpoch;
    m_armedEpoch = m_reloadEpoch;
    Q_EMIT documentChanged(m_document.revision);
    if (m_corruptOnDisk && !m_lastDiagnostic.isEmpty()) {
        Q_EMIT diagnosticRaised(m_lastDiagnostic);
    }
    return !m_corruptOnDisk;
}

void WorkspaceRegistry::stopWatching() {
    m_debounceTimer.stop();
    clearWatchedPaths();
}

void WorkspaceRegistry::clearWatchedPaths() {
    if (!m_watcher.directories().isEmpty()) m_watcher.removePaths(m_watcher.directories());
    if (!m_watcher.files().isEmpty()) m_watcher.removePaths(m_watcher.files());
    m_watching = false;
}

void WorkspaceRegistry::armWatchedPaths() {
    if (m_filePath.isEmpty()) return;
    const QFileInfo fi(m_filePath);
    const QString parentDir = fi.absolutePath();
    if (!parentDir.isEmpty() && QFileInfo(parentDir).isDir()) {
        if (!m_watcher.directories().contains(parentDir)) m_watcher.addPath(parentDir);
        m_watching = true;
    }
    if (fi.exists() && !fi.isDir() && !m_watcher.files().contains(m_filePath)) {
        m_watcher.addPath(m_filePath);
        m_watching = true;
    }
}

void WorkspaceRegistry::onFilesystemEvent(const QString & /*path*/) {
    if (!m_watching) return;
    m_armedEpoch = m_reloadEpoch;
    m_debounceTimer.start(kDebounceMs);
}

void WorkspaceRegistry::onDebounceTimeout() {
    if (!m_watching || m_armedEpoch != m_reloadEpoch) return;
    armWatchedPaths();
    const QByteArray token = computeStateToken(m_filePath);
    if (token == m_lastContentSha256) return;

    const WorkspaceLoadResult loaded = loadDocument(m_filePath);
    m_document = loaded.document;
    m_corruptOnDisk = loaded.corrupt;
    m_lastDiagnostic = loaded.diagnostic;
    m_lastContentSha256 = !loaded.contentSha256.isEmpty() ? loaded.contentSha256 : token;
    ++m_reloadEpoch;
    m_armedEpoch = m_reloadEpoch;
    Q_EMIT documentChanged(m_document.revision);
    if (m_corruptOnDisk && !m_lastDiagnostic.isEmpty()) {
        Q_EMIT diagnosticRaised(m_lastDiagnostic);
    }
}

bool WorkspaceRegistry::applyMutation(
    const std::function<bool(WorkspaceDocument &, QString &)> &mutator,
    QString *errorOut) {
    WorkspaceDocument committedDoc;
    const WorkspaceSaveResult saveRes = mutateDocumentLocked(
        [&](WorkspaceDocument &doc, QString &err) -> bool {
            if (!mutator(doc, err)) return false;
            committedDoc = doc;
            return true;
        },
        m_filePath,
        /*allowReplaceCorrupt=*/m_corruptOnDisk,
        m_document.revision,
        m_reloadEpoch + 1);

    if (!saveRes.ok) {
        if (errorOut) *errorOut = saveRes.diagnostic;
        return false;
    }

    committedDoc.version = kCurrentWorkspacesVersion;
    committedDoc.revision = saveRes.revision;
    m_debounceTimer.stop();
    m_document = std::move(committedDoc);
    m_corruptOnDisk = false;
    m_lastDiagnostic.clear();
    m_lastContentSha256 = saveRes.contentSha256;
    ++m_reloadEpoch;
    m_armedEpoch = m_reloadEpoch;
    armWatchedPaths();
    Q_EMIT documentChanged(m_document.revision);
    return true;
}

std::optional<WorkspacePreset> WorkspaceRegistry::presetById(const QString &id) const {
    const QString trimmed = id.trimmed();
    if (trimmed.isEmpty()) return std::nullopt;
    for (const WorkspacePreset &p : m_document.presets) {
        if (p.id.compare(trimmed, Qt::CaseInsensitive) == 0) return p;
    }
    return std::nullopt;
}

QList<SavedCommand> WorkspaceRegistry::applicableCommands(const QString &presetId,
                                                          const QString &paneLabel) const {
    const QString tPreset = presetId.trimmed();
    const QString tPane = paneLabel.trimmed();
    QList<SavedCommand> out;
    for (const SavedCommand &cmd : m_document.commands) {
        const bool matchPreset =
            !tPreset.isEmpty() && cmd.presetId.compare(tPreset, Qt::CaseInsensitive) == 0;
        if (cmd.scope == CommandScope::Global ||
            (cmd.scope == CommandScope::Preset && matchPreset) ||
            (cmd.scope == CommandScope::Pane && matchPreset && !tPane.isEmpty() &&
             cmd.paneLabel.trimmed() == tPane)) {
            out.append(cmd);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const SavedCommand &a, const SavedCommand &b) {
        return a.sortOrder < b.sortOrder;
    });
    return out;
}

bool WorkspaceRegistry::isCommandSaved(const QString &normalizedCommand,
                                       const QString &presetId,
                                       const QString &paneLabel) const {
    const QString target = normalizedCommand.trimmed();
    if (target.isEmpty()) return false;
    const QList<SavedCommand> cmds = applicableCommands(presetId, paneLabel);
    return std::ranges::any_of(cmds, [&](const SavedCommand &c) { return c.command == target; });
}

int WorkspaceRegistry::commandCountForPreset(const QString &presetId) const {
    const QString trimmed = presetId.trimmed();
    if (trimmed.isEmpty()) return 0;
    int count = 0;
    for (const SavedCommand &c : m_document.commands) {
        if (c.scope != CommandScope::Global && c.presetId.compare(trimmed, Qt::CaseInsensitive) == 0) {
            ++count;
        }
    }
    return count;
}

bool WorkspaceRegistry::upsertPreset(const WorkspacePreset &rawPreset, QString *errorOut) {
    WorkspacePreset preset = rawPreset;
    preset.name = preset.name.trimmed();
    preset.id = preset.id.trimmed().isEmpty()
                    ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                    : preset.id.trimmed();
    if (!preset.isValid()) {
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION"
                            << " event_name=workspace.tree.mutation_rejected"
                            << " reason=invalid_preset\n";
        if (errorOut) {
            *errorOut = QStringLiteral(
                "Workspace preset requires a non-empty name, at least one tab, and valid split trees with finite positive ratios.");
        }
        return false;
    }
    preset.activeTabIndex =
        std::clamp(preset.activeTabIndex, 0, static_cast<int>(preset.tabs.size()) - 1);
    for (WorkspaceTabSpec &tab : preset.tabs) {
        bool repaired = false;
        tab.root = collapseAndNormalize(std::move(tab.root), &repaired);
        if (repaired) {
            QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT event_name=workspace.tree.ratio_clamped reason=upsert_ratio_normalized\n";
        }
    }

    return applyMutation(
        [&](WorkspaceDocument &doc, QString & /*err*/) -> bool {
            for (WorkspacePreset &existing : doc.presets) {
                if (existing.id.compare(preset.id, Qt::CaseInsensitive) == 0) {
                    existing = preset;
                    return true;
                }
            }
            doc.presets.append(preset);
            return true;
        },
        errorOut);
}

bool WorkspaceRegistry::deletePreset(const QString &presetId, QString *errorOut) {
    const QString trimmed = presetId.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Preset ID cannot be empty.");
        return false;
    }
    return applyMutation(
        [&](WorkspaceDocument &doc, QString &err) -> bool {
            const qsizetype before = doc.presets.size();
            doc.presets.removeIf([&](const WorkspacePreset &p) {
                return p.id.compare(trimmed, Qt::CaseInsensitive) == 0;
            });
            if (doc.presets.size() == before) {
                err = QStringLiteral("Workspace preset not found.");
                return false;
            }
            doc.commands.removeIf([&](const SavedCommand &c) {
                return c.scope != CommandScope::Global &&
                       c.presetId.compare(trimmed, Qt::CaseInsensitive) == 0;
            });
            return true;
        },
        errorOut);
}

bool WorkspaceRegistry::upsertCommand(const SavedCommand &rawCmd, QString *errorOut) {
    const CommandValidationResult valid = validateSavedCommandInput(rawCmd.command);
    if (!valid.valid) {
        logValidationRejected("invalid_input");
        if (errorOut) *errorOut = valid.reason;
        return false;
    }
    SavedCommand cmd = rawCmd;
    cmd.command = valid.normalized;
    cmd.label = cmd.label.trimmed();
    cmd.presetId = (cmd.scope == CommandScope::Global) ? QString() : cmd.presetId.trimmed();
    cmd.paneLabel = (cmd.scope == CommandScope::Pane) ? cmd.paneLabel.trimmed() : QString();
    cmd.id = cmd.id.trimmed().isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                        : cmd.id.trimmed();
    if (cmd.scope != CommandScope::Global && cmd.presetId.isEmpty()) {
        logValidationRejected("missing_preset_id");
        if (errorOut) *errorOut = QStringLiteral("Scoped command requires a workspace preset.");
        return false;
    }
    if (cmd.scope == CommandScope::Pane && cmd.paneLabel.isEmpty()) {
        logValidationRejected("missing_pane_label");
        if (errorOut) *errorOut = QStringLiteral("Pane-scoped command requires a pane label.");
        return false;
    }

    return applyMutation(
        [&](WorkspaceDocument &doc, QString &err) -> bool {
            if (cmd.scope != CommandScope::Global && !hasPresetId(doc, cmd.presetId)) {
                logValidationRejected("missing_preset");
                err = QStringLiteral("Referenced workspace preset no longer exists.");
                return false;
            }
            int maxSort = -1;
            int existingIdx = -1;
            for (int i = 0; i < doc.commands.size(); ++i) {
                const SavedCommand &ex = doc.commands[i];
                maxSort = std::max(maxSort, ex.sortOrder);
                if (ex.id == cmd.id) {
                    existingIdx = i;
                    continue;
                }
                if (ex.command == cmd.command && ex.scope == cmd.scope &&
                    ex.presetId.compare(cmd.presetId, Qt::CaseInsensitive) == 0 &&
                    ex.paneLabel.trimmed() == cmd.paneLabel) {
                    logValidationRejected("duplicate");
                    err = QStringLiteral("This command is already saved in the selected scope.");
                    return false;
                }
            }
            if (existingIdx >= 0) {
                if (cmd.sortOrder <= 0 && doc.commands[existingIdx].sortOrder > 0) {
                    cmd.sortOrder = doc.commands[existingIdx].sortOrder;
                }
                doc.commands[existingIdx] = cmd;
            } else {
                cmd.sortOrder = maxSort + 1;
                doc.commands.append(cmd);
            }
            return true;
        },
        errorOut);
}

bool WorkspaceRegistry::reorderCommands(const QStringList &orderedIds, QString *errorOut) {
    return applyMutation(
        [&](WorkspaceDocument &doc, QString & /*err*/) -> bool {
            QHash<QString, int> rank;
            for (int i = 0; i < orderedIds.size(); ++i) rank.insert(orderedIds[i], i);
            int nextOrder = static_cast<int>(orderedIds.size());
            for (SavedCommand &cmd : doc.commands) {
                const auto it = rank.constFind(cmd.id);
                cmd.sortOrder = (it != rank.constEnd()) ? it.value() : nextOrder++;
            }
            std::stable_sort(doc.commands.begin(), doc.commands.end(),
                             [](const SavedCommand &a, const SavedCommand &b) {
                                 return a.sortOrder < b.sortOrder;
                             });
            for (int i = 0; i < doc.commands.size(); ++i) doc.commands[i].sortOrder = i;
            return true;
        },
        errorOut);
}

bool WorkspaceRegistry::deleteCommand(const QString &commandId, QString *errorOut) {
    const QString trimmed = commandId.trimmed();
    return applyMutation(
        [&](WorkspaceDocument &doc, QString &err) -> bool {
            const qsizetype before = doc.commands.size();
            doc.commands.removeIf([&](const SavedCommand &c) { return c.id == trimmed; });
            if (doc.commands.size() == before) {
                err = QStringLiteral("Saved command not found.");
                return false;
            }
            return true;
        },
        errorOut);
}

} // namespace GhosttyUnionWorkspace
