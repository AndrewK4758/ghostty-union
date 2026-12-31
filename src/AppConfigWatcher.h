#pragma once

#include "AppConfig.h"

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <memory>

namespace GhosttyUnionConfig {

class AppConfigWatcher final : public QObject {
    Q_OBJECT

public:
    static constexpr int kDebounceMs = 200;

    explicit AppConfigWatcher(const CliConfigOverrides &cliOverrides, QObject *parent = nullptr);
    ~AppConfigWatcher() override;

    void configure(const QString &configPath,
                   bool enabled,
                   const QByteArray &contentSha256,
                   const std::shared_ptr<const AppConfig> &lastKnownGood = nullptr);

    uint64_t notifyManualReload(const QByteArray &contentSha256,
                                const std::shared_ptr<const AppConfig> &lastKnownGood = nullptr);

    [[nodiscard]] uint64_t reloadEpoch() const { return m_reloadEpoch; }
    [[nodiscard]] QByteArray lastContentSha256() const { return m_lastContentSha256; }
    [[nodiscard]] std::shared_ptr<const AppConfig> lastKnownGood() const { return m_lastKnownGood; }
    [[nodiscard]] bool isActive() const { return m_enabled && m_watching; }

    void stop();

Q_SIGNALS:
    void autoReloadTriggered(const GhosttyUnionConfig::ConfigLoadResult &result, uint64_t reloadEpoch);

private Q_SLOTS:
    void onFilesystemEvent(const QString &path);
    void onDebounceTimeout();

private:
    void clearWatchedPaths();
    bool armWatchedPaths();

    CliConfigOverrides m_cliOverrides;
    QFileSystemWatcher m_watcher;
    QTimer m_debounceTimer;
    QString m_configPath;
    QByteArray m_lastContentSha256;
    std::shared_ptr<const AppConfig> m_lastKnownGood;
    uint64_t m_reloadEpoch = 0;
    uint64_t m_armedEpoch = 0;
    bool m_enabled = false;
    bool m_watching = false;
};

} // namespace GhosttyUnionConfig
