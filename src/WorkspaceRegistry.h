#pragma once

#include "WorkspaceModel.h"

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <optional>

namespace GhosttyUnionWorkspace {

class WorkspaceRegistry final : public QObject {
    Q_OBJECT

public:
    static constexpr int kDebounceMs = 200;

    explicit WorkspaceRegistry(const QString &overridePath = {}, QObject *parent = nullptr);
    ~WorkspaceRegistry() override;

    bool reloadFromDisk();
    void stopWatching();

    [[nodiscard]] QString filePath() const { return m_filePath; }
    [[nodiscard]] uint64_t revision() const { return m_document.revision; }
    [[nodiscard]] uint64_t reloadEpoch() const { return m_reloadEpoch; }

    [[nodiscard]] QList<WorkspacePreset> presets() const { return m_document.presets; }
    [[nodiscard]] std::optional<WorkspacePreset> presetById(const QString &id) const;
    [[nodiscard]] QList<SavedCommand> commands() const { return m_document.commands; }
    [[nodiscard]] QList<SavedCommand> applicableCommands(const QString &presetId,
                                                         const QString &paneLabel) const;
    [[nodiscard]] bool isCommandSaved(const QString &normalizedCommand,
                                      const QString &presetId = {},
                                      const QString &paneLabel = {}) const;
    [[nodiscard]] int commandCountForPreset(const QString &presetId) const;
    [[nodiscard]] bool hasCorruptFileOnDisk() const { return m_corruptOnDisk; }
    [[nodiscard]] QString lastDiagnostic() const { return m_lastDiagnostic; }

    bool upsertPreset(const WorkspacePreset &preset, QString *errorOut = nullptr);
    bool deletePreset(const QString &presetId, QString *errorOut = nullptr);
    bool upsertCommand(const SavedCommand &cmd, QString *errorOut = nullptr);
    bool reorderCommands(const QStringList &orderedIds, QString *errorOut = nullptr);
    bool deleteCommand(const QString &commandId, QString *errorOut = nullptr);

Q_SIGNALS:
    void documentChanged(uint64_t revision);
    void diagnosticRaised(const QString &message);

private Q_SLOTS:
    void onFilesystemEvent(const QString &path);
    void onDebounceTimeout();

private:
    void loadInitial();
    void clearWatchedPaths();
    void armWatchedPaths();
    bool applyMutation(const std::function<bool(WorkspaceDocument &, QString &)> &mutator,
                       QString *errorOut);

    QString m_filePath;
    WorkspaceDocument m_document;
    QFileSystemWatcher m_watcher;
    QTimer m_debounceTimer;
    QByteArray m_lastContentSha256;
    uint64_t m_reloadEpoch = 0;
    uint64_t m_armedEpoch = 0;
    bool m_watching = false;
    bool m_corruptOnDisk = false;
    QString m_lastDiagnostic;
};

} // namespace GhosttyUnionWorkspace
