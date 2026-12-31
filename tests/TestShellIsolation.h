#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QVector>

#include <memory>

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

namespace GhosttyUnionTest {

class ShellTestIsolation {
public:
    struct SavedEnv {
        QByteArray name;
        bool hadValue = false;
        QByteArray value;
    };

    ShellTestIsolation() = default;
    ~ShellTestIsolation() { restore(); }

    ShellTestIsolation(const ShellTestIsolation &) = delete;
    ShellTestIsolation &operator=(const ShellTestIsolation &) = delete;

    [[nodiscard]] bool activate(bool isolateQtGlobals = true) {
        if (m_active) {
            return true;
        }
        m_root = std::make_unique<QTemporaryDir>();
        if (!m_root->isValid()) {
            m_root.reset();
            return false;
        }

        const QDir rootDir(m_root->path());
        m_homePath = rootDir.filePath(QStringLiteral("home"));
        m_historyPath = rootDir.filePath(QStringLiteral("history"));
        m_settingsPath = rootDir.filePath(QStringLiteral("settings"));
        const QString xdgConfig = rootDir.filePath(QStringLiteral("xdg-config"));
        const QString xdgData = rootDir.filePath(QStringLiteral("xdg-data"));
        const QString xdgCache = rootDir.filePath(QStringLiteral("xdg-cache"));
        const QString xdgState = rootDir.filePath(QStringLiteral("xdg-state"));

        auto abortSetup = [&]() -> bool {
            m_root.reset();
            m_homePath.clear();
            m_historyPath.clear();
            m_settingsPath.clear();
            return false;
        };

        for (const QString &dir : {m_homePath, m_historyPath, m_settingsPath,
                                   xdgConfig, xdgData, xdgCache, xdgState}) {
            if (!QDir().mkpath(dir)) {
                return abortSetup();
            }
        }

        auto writeMinimalRc = [&](const QString &name, const QByteArray &body) -> bool {
            QFile f(QDir(m_homePath).filePath(name));
            return f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                   f.write(body) == static_cast<qint64>(body.size()) && f.flush();
        };
        if (!writeMinimalRc(QStringLiteral(".zshenv"), QByteArrayLiteral("# isolated test zshenv\n")) ||
            !writeMinimalRc(QStringLiteral(".zshrc"), QByteArrayLiteral("# isolated test zshrc\nPS1='%# '\n")) ||
            !writeMinimalRc(QStringLiteral(".bashrc"), QByteArrayLiteral("# isolated test bashrc\nPS1='$ '\n")) ||
            !writeMinimalRc(QStringLiteral(".profile"), QByteArrayLiteral("# isolated test profile\n"))) {
            return abortSetup();
        }

        m_isolatedQtGlobals = isolateQtGlobals;
        if (isolateQtGlobals) {
            m_prevTestMode = QStandardPaths::isTestModeEnabled();
            QStandardPaths::setTestModeEnabled(true);
            QSettings::setDefaultFormat(QSettings::IniFormat);
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsPath);
        }

        setEnv("GHOSTTY_UNION_CONFIG_PATH", rootDir.filePath(QStringLiteral("no-config.toml")).toUtf8());
        setEnv("GHOSTTY_UNION_PROFILES_PATH", rootDir.filePath(QStringLiteral("no-profiles.json")).toUtf8());
        setEnv("GHOSTTY_UNION_WORKSPACES_PATH", rootDir.filePath(QStringLiteral("no-workspaces.json")).toUtf8());
        setEnv("GHOSTTY_UNION_SESSION_PATH", rootDir.filePath(QStringLiteral("session.json")).toUtf8());
        setEnv("GHOSTTY_UNION_UPDATE_STATE_PATH", rootDir.filePath(QStringLiteral("update-state.json")).toUtf8());
        setEnv("GHOSTTY_UNION_HISTORY_DIR", m_historyPath.toUtf8());
        setEnv("GHOSTTY_UNION_PAIRED_DEVICES_PATH", rootDir.filePath(QStringLiteral("paired-devices.json")).toUtf8());
        setEnv("GHOSTTY_UNION_RELAY_ENV_PATH", rootDir.filePath(QStringLiteral("relay.env")).toUtf8());
        setEnv("GHOSTTY_UNION_DAEMON_KEY_PATH", rootDir.filePath(QStringLiteral("daemon-identity.key")).toUtf8());
        unsetEnv("GHOSTTY_UNION_RELAY_URL");
        setEnv("GHOSTTY_UNION_NO_UPDATE_CHECK", QByteArrayLiteral("1"));
        unsetEnv("GHOSTTY_UNION_NO_OSC133");
        unsetEnv("XDG_CURRENT_DESKTOP");
        unsetEnv("XDG_SESSION_DESKTOP");

#if !defined(Q_OS_WIN)
        setEnv("HOME", m_homePath.toUtf8());
        setEnv("ZDOTDIR", m_homePath.toUtf8());
        setEnv("XDG_CONFIG_HOME", xdgConfig.toUtf8());
        setEnv("XDG_DATA_HOME", xdgData.toUtf8());
        setEnv("XDG_CACHE_HOME", xdgCache.toUtf8());
        setEnv("XDG_STATE_HOME", xdgState.toUtf8());
        m_shortRunDir = QStringLiteral("/tmp/gu-t-%1").arg(
            QString::fromLatin1(QByteArray::number(reinterpret_cast<quintptr>(this), 16)));
        QDir().mkpath(m_shortRunDir);
#ifndef Q_OS_WIN
        ::chmod(QFile::encodeName(m_shortRunDir).constData(), 0700);
#endif
        setEnv("XDG_RUNTIME_DIR", m_shortRunDir.toUtf8());
        setEnv("GHOSTTY_UNION_DAEMON_SOCKET", QDir(m_shortRunDir).filePath(QStringLiteral("daemon.sock")).toUtf8());
        unsetEnv("HISTFILE");
        unsetEnv("ENV");
        unsetEnv("BASH_ENV");
        unsetEnv("ZSH_COMPDUMP");
        unsetEnv("GHOSTTY_UNION_ORIG_ZDOTDIR");
        unsetEnv("GHOSTTY_ZSH_ZDOTDIR");
        unsetEnv("GHOSTTY_UNION_GHOSTTY_ZSHENV");
        unsetEnv("GHOSTTY_UNION_PANE_HISTFILE");
#else
        if (qEnvironmentVariableIsEmpty("GHOSTTY_UNION_SHELL")) {
            setEnv("GHOSTTY_UNION_SHELL", QByteArrayLiteral("cmd.exe"));
        }
#endif

        m_active = true;
        return true;
    }

    void restore() {
        if (!m_active) {
            return;
        }
        for (qsizetype i = m_saved.size() - 1; i >= 0; --i) {
            const SavedEnv &entry = m_saved.at(i);
            if (entry.hadValue) {
                qputenv(entry.name.constData(), entry.value);
            } else {
                qunsetenv(entry.name.constData());
            }
        }
        m_saved.clear();
        if (m_isolatedQtGlobals) {
            QStandardPaths::setTestModeEnabled(m_prevTestMode);
            m_isolatedQtGlobals = false;
        }
        m_root.reset();
        if (!m_shortRunDir.isEmpty()) {
            QDir(m_shortRunDir).removeRecursively();
            m_shortRunDir.clear();
        }
        m_homePath.clear();
        m_historyPath.clear();
        m_settingsPath.clear();
        m_active = false;
    }

    [[nodiscard]] bool isActive() const { return m_active && m_root && m_root->isValid(); }
    [[nodiscard]] QString rootPath() const { return m_root ? m_root->path() : QString(); }
    [[nodiscard]] QString homePath() const { return m_homePath; }
    [[nodiscard]] QString historyPath() const { return m_historyPath; }
    [[nodiscard]] QString settingsPath() const { return m_settingsPath; }

private:
    void saveEnv(const char *name) {
        SavedEnv s;
        s.name = QByteArray(name);
        s.hadValue = qEnvironmentVariableIsSet(name);
        if (s.hadValue) {
            s.value = qgetenv(name);
        }
        m_saved.append(std::move(s));
    }

    void setEnv(const char *name, const QByteArray &val) {
        saveEnv(name);
        qputenv(name, val);
    }

    void unsetEnv(const char *name) {
        saveEnv(name);
        qunsetenv(name);
    }

    std::unique_ptr<QTemporaryDir> m_root;
    QString m_homePath;
    QString m_historyPath;
    QString m_settingsPath;
    QString m_shortRunDir;
    QVector<SavedEnv> m_saved;
    bool m_prevTestMode = false;
    bool m_isolatedQtGlobals = false;
    bool m_active = false;
};

} // namespace GhosttyUnionTest
