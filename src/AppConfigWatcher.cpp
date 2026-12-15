#include "AppConfigWatcher.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTextStream>

namespace GhosttyUnionConfig {

namespace {

bool computeBoundedFileSha256(const QString &path, QByteArray &outHash, bool &outOversized) {
    outHash.clear();
    outOversized = false;
    const QFileInfo fi(path);
    if (!fi.exists() || fi.isDir()) {
        return false;
    }
    if (fi.size() > kMaxConfigFileBytes) {
        outOversized = true;
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QByteArray bytes = f.read(kMaxConfigFileBytes + 1);
    if (bytes.size() > kMaxConfigFileBytes) {
        outOversized = true;
        return false;
    }
    outHash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    return true;
}

} // namespace

AppConfigWatcher::AppConfigWatcher(const CliConfigOverrides &cliOverrides, QObject *parent)
    : QObject(parent), m_cliOverrides(cliOverrides) {
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(kDebounceMs);

    connect(&m_debounceTimer, &QTimer::timeout, this, &AppConfigWatcher::onDebounceTimeout);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &AppConfigWatcher::onFilesystemEvent);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &AppConfigWatcher::onFilesystemEvent);

    if (QCoreApplication *app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, &AppConfigWatcher::stop);
    }
}

AppConfigWatcher::~AppConfigWatcher() {
    stop();
}

void AppConfigWatcher::configure(const QString &configPath,
                                 bool enabled,
                                 const QByteArray &contentSha256,
                                 const std::shared_ptr<const AppConfig> &lastKnownGood) {
    m_debounceTimer.stop();
    clearWatchedPaths();

    m_configPath = configPath.trimmed();
    m_enabled = enabled;
    m_lastContentSha256 = contentSha256;
    if (lastKnownGood) {
        m_lastKnownGood = lastKnownGood;
    }

    if (!m_enabled || m_configPath.isEmpty()) {
        return;
    }

    if (!armWatchedPaths()) {
        clearWatchedPaths();
        QTextStream(stderr) << "ghostty-union: seam_type=UNSOUND_CONDITION event_name=config.watcher.setup_failed"
                            << " path=" << m_configPath << "\n";
    }
}

uint64_t AppConfigWatcher::notifyManualReload(const QByteArray &contentSha256,
                                              const std::shared_ptr<const AppConfig> &lastKnownGood) {
    m_debounceTimer.stop();
    ++m_reloadEpoch;
    m_armedEpoch = m_reloadEpoch;
    m_lastContentSha256 = contentSha256;
    if (lastKnownGood) {
        m_lastKnownGood = lastKnownGood;
    }
    if (m_enabled && !m_configPath.isEmpty() && !m_watching) {
        armWatchedPaths();
    } else if (m_enabled && QFileInfo::exists(m_configPath) && !m_watcher.files().contains(m_configPath)) {
        m_watcher.addPath(m_configPath);
    }
    return m_reloadEpoch;
}

void AppConfigWatcher::stop() {
    m_enabled = false;
    m_debounceTimer.stop();
    clearWatchedPaths();
}

void AppConfigWatcher::clearWatchedPaths() {
    const QStringList dirs = m_watcher.directories();
    if (!dirs.isEmpty()) {
        m_watcher.removePaths(dirs);
    }
    const QStringList files = m_watcher.files();
    if (!files.isEmpty()) {
        m_watcher.removePaths(files);
    }
    m_watching = false;
}

bool AppConfigWatcher::armWatchedPaths() {
    const QFileInfo fi(m_configPath);
    const QString parentDir = fi.absolutePath();
    if (parentDir.isEmpty() || !QFileInfo(parentDir).isDir()) {
        return false;
    }

    QSet<QString> dirsToWatch;
    dirsToWatch.insert(parentDir);

    if (fi.isSymLink()) {
        const QString target = fi.symLinkTarget();
        if (!target.isEmpty()) {
            const QString targetDir = QFileInfo(target).absolutePath();
            if (!targetDir.isEmpty() && QFileInfo(targetDir).isDir()) {
                dirsToWatch.insert(targetDir);
            }
        }
    }

    for (const QString &dir : dirsToWatch) {
        if (!m_watcher.addPath(dir)) {
            return false;
        }
    }
    if (fi.exists() && !fi.isDir()) {
        m_watcher.addPath(m_configPath);
    }
    m_watching = true;
    return true;
}

void AppConfigWatcher::onFilesystemEvent(const QString & /*path*/) {
    if (!m_enabled || !m_watching) {
        return;
    }
    m_armedEpoch = m_reloadEpoch;
    m_debounceTimer.start(kDebounceMs);
}

void AppConfigWatcher::onDebounceTimeout() {
    if (!m_enabled || !m_watching) {
        return;
    }
    if (m_armedEpoch != m_reloadEpoch) {
        return;
    }

    // Re-attach file watch after atomic-rename replacement if the file exists.
    const QFileInfo fi(m_configPath);
    if (fi.exists() && !fi.isDir() && !m_watcher.files().contains(m_configPath)) {
        m_watcher.addPath(m_configPath);
    }

    QByteArray newHash;
    bool oversized = false;
    const bool hashed = computeBoundedFileSha256(m_configPath, newHash, oversized);
    if (hashed && newHash == m_lastContentSha256) {
        return;
    }

    CliConfigOverrides effectiveCli = m_cliOverrides;
    if (effectiveCli.configPath.trimmed().isEmpty()) {
        effectiveCli.configPath = m_configPath;
    }
    const ConfigLoadResult result = loadAppConfig(effectiveCli, m_lastKnownGood);
    if (hashed) {
        m_lastContentSha256 = newHash;
    } else if (!result.contentSha256.isEmpty()) {
        m_lastContentSha256 = result.contentSha256;
    }
    if (!result.fatalError && result.config) {
        m_lastKnownGood = result.config;
    }

    ++m_reloadEpoch;
    m_armedEpoch = m_reloadEpoch;
    Q_EMIT autoReloadTriggered(result, m_reloadEpoch);
}

} // namespace GhosttyUnionConfig
