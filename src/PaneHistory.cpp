#include "PaneHistory.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>

namespace GhosttyUnionHistory {

namespace {

constexpr int kMinPaneIdLen = 8;
constexpr int kMaxPaneIdLen = 64;

bool ensureOwnerOnlyDir(const QString &dirPath) {
    if (dirPath.isEmpty()) {
        return false;
    }
    if (!QDir().mkpath(dirPath)) {
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(
        dirPath,
        QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    return true;
}

bool writeStaticScriptIfNeeded(const QString &filePath, const QByteArray &content) {
    const QFileInfo fi(filePath);
    if (!ensureOwnerOnlyDir(fi.absolutePath())) {
        return false;
    }

    if (fi.exists()) {
        QFile existing(filePath);
        if (existing.open(QIODevice::ReadOnly) && existing.readAll() == content) {
#ifndef Q_OS_WIN
            QFile::setPermissions(filePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
            return true;
        }
    }

    QSaveFile out(filePath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    if (out.write(content) != content.size()) {
        out.cancelWriting();
        return false;
    }
    if (!out.commit()) {
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(filePath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return true;
}

QString extractPaneIdFromFileName(const QString &fileName) {
    if (fileName.endsWith(QStringLiteral(".history.LOCK"))) {
        return fileName.chopped(13);
    }
    if (fileName.endsWith(QStringLiteral(".history"))) {
        return fileName.chopped(8);
    }
    return {};
}

QString extractExecutableBaseName(const QString &shellPathOrName) {
    QString trimmed = shellPathOrName.trimmed();
    if (trimmed.size() >= 2 &&
        ((trimmed.front() == QLatin1Char('"') && trimmed.back() == QLatin1Char('"')) ||
         (trimmed.front() == QLatin1Char('\'') && trimmed.back() == QLatin1Char('\'')))) {
        trimmed = trimmed.mid(1, trimmed.size() - 2);
    }
    const qsizetype slashIdx = std::max(trimmed.lastIndexOf(QLatin1Char('/')),
                                        trimmed.lastIndexOf(QLatin1Char('\\')));
    return (slashIdx >= 0) ? trimmed.mid(slashIdx + 1) : trimmed;
}

} // namespace

QString generatePaneId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

bool isValidPaneId(const QString &paneId) {
    if (paneId.size() < kMinPaneIdLen || paneId.size() > kMaxPaneIdLen) {
        return false;
    }
    bool hasHexDigit = false;
    for (const QChar ch : paneId) {
        const ushort u = ch.unicode();
        const bool isHex =
            (u >= '0' && u <= '9') ||
            (u >= 'a' && u <= 'f') ||
            (u >= 'A' && u <= 'F');
        if (isHex) {
            hasHexDigit = true;
            continue;
        }
        if (u == '-') {
            continue;
        }
        return false;
    }
    return hasHexDigit;
}

QString historyDirectory() {
    const QString envDir = qEnvironmentVariable("GHOSTTY_UNION_HISTORY_DIR").trimmed();
    if (!envDir.isEmpty()) {
        return QDir::cleanPath(envDir);
    }

    const QString sessionOverride = qEnvironmentVariable("GHOSTTY_UNION_SESSION_PATH").trimmed();
    if (!sessionOverride.isEmpty()) {
        return QDir(QFileInfo(sessionOverride).absolutePath()).filePath(QStringLiteral("pane-history"));
    }

    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + QStringLiteral("/.config/ghostty-union");
    }
    return QDir(configDir).filePath(QStringLiteral("pane-history"));
}

QString historyFilePath(const QString &paneId) {
    if (!isValidPaneId(paneId)) {
        return {};
    }
    return QDir(historyDirectory()).filePath(paneId + QStringLiteral(".history"));
}

QString ensureHistoryFile(const QString &paneId) {
    const QString path = historyFilePath(paneId);
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo fi(path);
    if (!ensureOwnerOnlyDir(fi.absolutePath())) {
        return {};
    }
    if (!fi.exists()) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) {
            return {};
        }
        f.close();
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    return path;
}

bool removePaneHistory(const QString &paneId) {
    const QString path = historyFilePath(paneId);
    if (path.isEmpty()) {
        return false;
    }
    bool ok = true;
    for (const QString &candidate : {path, path + QStringLiteral(".LOCK")}) {
        if (QFileInfo::exists(candidate) && !QFile::remove(candidate)) {
            ok = false;
        }
    }
    return ok;
}

int pruneHistoryFiles(const QSet<QString> &keepPaneIds, qint64 minAgeSeconds) {
    const QString dirPath = historyDirectory();
    const QDir dir(dirPath);
    if (!dir.exists()) {
        return 0;
    }

    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    const QFileInfoList entries = dir.entryInfoList(
        QStringList{QStringLiteral("*.history"), QStringLiteral("*.history.LOCK")},
        QDir::Files | QDir::NoDotAndDotDot);

    int removedCount = 0;
    for (const QFileInfo &fi : entries) {
        const QString paneId = extractPaneIdFromFileName(fi.fileName());
        if (!isValidPaneId(paneId) || keepPaneIds.contains(paneId)) {
            continue;
        }
        if (minAgeSeconds > 0) {
            const qint64 ageSecs = fi.lastModified().toUTC().secsTo(nowUtc);
            if (ageSecs < minAgeSeconds) {
                continue;
            }
        }
        if (QFile::remove(fi.absoluteFilePath())) {
            ++removedCount;
        }
    }
    return removedCount;
}

int removeSpecificPaneHistories(const QSet<QString> &candidatePaneIds,
                                const QSet<QString> &keepPaneIds) {
    int removedCount = 0;
    for (const QString &paneId : candidatePaneIds) {
        if (!isValidPaneId(paneId) || keepPaneIds.contains(paneId)) {
            continue;
        }
        const QString path = historyFilePath(paneId);
        const bool exists =
            !path.isEmpty() &&
            (QFileInfo::exists(path) || QFileInfo::exists(path + QStringLiteral(".LOCK")));
        if (exists && removePaneHistory(paneId)) {
            ++removedCount;
        }
    }
    return removedCount;
}

QString detectGhosttyZshEnvPath() {
    for (const char *candidate : {
             "/usr/share/ghostty/shell-integration/zsh/.zshenv",
             "/Applications/Ghostty.app/Contents/Resources/ghostty/shell-integration/zsh/.zshenv",
         }) {
        const QString path = QString::fromLatin1(candidate);
        if (QFileInfo(path).isReadable()) {
            return path;
        }
    }
    return {};
}

QString ensureZshWrapperDir() {
    const QString histDir = historyDirectory();
    if (!ensureOwnerOnlyDir(histDir)) {
        return {};
    }
    const QString shellInitDir = QDir(histDir).filePath(QStringLiteral(".shell-init"));
    if (!ensureOwnerOnlyDir(shellInitDir)) {
        return {};
    }
    const QString zshDir = QDir(shellInitDir).filePath(QStringLiteral("zsh"));
    const QString zshenvPath = QDir(zshDir).filePath(QStringLiteral(".zshenv"));

    static constexpr const char kZshEnvScript[] =
        "# ghostty-union per-pane Zsh history wrapper (preserves Ghostty shell integration & user ZDOTDIR)\n"
        "if [[ -n \"${GHOSTTY_UNION_GHOSTTY_ZSHENV:-}\" && -r \"$GHOSTTY_UNION_GHOSTTY_ZSHENV\" ]]; then\n"
        "    'builtin' 'typeset' _gu_ghostty_env=\"$GHOSTTY_UNION_GHOSTTY_ZSHENV\"\n"
        "    'builtin' 'unset' 'GHOSTTY_UNION_GHOSTTY_ZSHENV'\n"
        "    'builtin' 'source' '--' \"$_gu_ghostty_env\"\n"
        "    'builtin' 'unset' '_gu_ghostty_env'\n"
        "else\n"
        "    'builtin' 'unset' 'GHOSTTY_UNION_GHOSTTY_ZSHENV'\n"
        "    if [[ -n \"${GHOSTTY_UNION_ORIG_ZDOTDIR+X}\" ]]; then\n"
        "        'builtin' 'export' ZDOTDIR=\"$GHOSTTY_UNION_ORIG_ZDOTDIR\"\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_ORIG_ZDOTDIR'\n"
        "    else\n"
        "        'builtin' 'unset' 'ZDOTDIR'\n"
        "    fi\n"
        "    {\n"
        "        'builtin' 'typeset' _gu_user_zshenv=${ZDOTDIR-$HOME}\"/.zshenv\"\n"
        "        [[ ! -r \"$_gu_user_zshenv\" ]] || 'builtin' 'source' '--' \"$_gu_user_zshenv\"\n"
        "    } always {\n"
        "        'builtin' 'unset' '_gu_user_zshenv'\n"
        "    }\n"
        "fi\n"
        "if [[ -o 'interactive' && -n \"${GHOSTTY_UNION_PANE_HISTFILE:-}\" ]]; then\n"
        "    _ghostty_union_pane_history_init() {\n"
        "        'builtin' 'local' _gu_hf=\"$GHOSTTY_UNION_PANE_HISTFILE\"\n"
        "        'builtin' 'unset' 'GHOSTTY_UNION_PANE_HISTFILE'\n"
        "        precmd_functions=(\"${precmd_functions[@]:#_ghostty_union_pane_history_init}\")\n"
        "        'builtin' 'unfunction' '--' '_ghostty_union_pane_history_init' 2>/dev/null\n"
        "        'builtin' 'unsetopt' 'SHARE_HISTORY' 2>/dev/null\n"
        "        'builtin' 'setopt' 'INC_APPEND_HISTORY' 'APPEND_HISTORY' 2>/dev/null\n"
        "        (( ${HISTSIZE:-0} < 1000 )) && 'builtin' 'typeset' '-gi' HISTSIZE=10000\n"
        "        (( ${SAVEHIST:-0} < 1000 )) && 'builtin' 'typeset' '-gi' SAVEHIST=10000\n"
        "        'builtin' 'fc' '-p' \"$_gu_hf\" \"$HISTSIZE\" \"$SAVEHIST\"\n"
        "    }\n"
        "    'builtin' 'typeset' '-ag' precmd_functions\n"
        "    precmd_functions+=(_ghostty_union_pane_history_init)\n"
        "fi\n";

    if (!writeStaticScriptIfNeeded(zshenvPath, QByteArray(kZshEnvScript))) {
        return {};
    }
    return zshDir;
}

QString ensureBashRcFile() {
    const QString histDir = historyDirectory();
    if (!ensureOwnerOnlyDir(histDir)) {
        return {};
    }
    const QString shellInitDir = QDir(histDir).filePath(QStringLiteral(".shell-init"));
    if (!ensureOwnerOnlyDir(shellInitDir)) {
        return {};
    }
    const QString bashDir = QDir(shellInitDir).filePath(QStringLiteral("bash"));
    const QString bashRcPath = QDir(bashDir).filePath(QStringLiteral("bashrc"));

    static constexpr const char kBashRcScript[] =
        "# ghostty-union per-pane Bash history wrapper (Linux + macOS Bash 3.2/5.x compatible)\n"
        "if [[ -r /etc/bash.bashrc ]]; then\n"
        "    source /etc/bash.bashrc\n"
        "elif [[ -r /etc/bashrc ]]; then\n"
        "    source /etc/bashrc\n"
        "fi\n"
        "if [[ -r \"$HOME/.bashrc\" ]]; then\n"
        "    source \"$HOME/.bashrc\"\n"
        "fi\n"
        "if [[ -n \"${GHOSTTY_UNION_PANE_HISTFILE:-}\" ]]; then\n"
        "    export HISTFILE=\"$GHOSTTY_UNION_PANE_HISTFILE\"\n"
        "    unset GHOSTTY_UNION_PANE_HISTFILE\n"
        "    if [[ -z \"${HISTSIZE+x}\" || -z \"${HISTSIZE}\" ]]; then\n"
        "        HISTSIZE=10000\n"
        "    fi\n"
        "    if [[ -z \"${HISTFILESIZE+x}\" || -z \"${HISTFILESIZE}\" ]]; then\n"
        "        HISTFILESIZE=10000\n"
        "    fi\n"
        "    shopt -s histappend 2>/dev/null || true\n"
        "    builtin history -c\n"
        "    _ghostty_union_bash_hist_sync() {\n"
        "        builtin history -a \"$HISTFILE\" 2>/dev/null || true\n"
        "    }\n"
        "    if declare -p PROMPT_COMMAND 2>/dev/null | grep -q 'declare -a'; then\n"
        "        PROMPT_COMMAND+=(_ghostty_union_bash_hist_sync)\n"
        "    elif [[ -n \"${PROMPT_COMMAND:-}\" ]]; then\n"
        "        PROMPT_COMMAND=\"${PROMPT_COMMAND%;}; _ghostty_union_bash_hist_sync\"\n"
        "    else\n"
        "        PROMPT_COMMAND=\"_ghostty_union_bash_hist_sync\"\n"
        "    fi\n"
        "fi\n";

    if (!writeStaticScriptIfNeeded(bashRcPath, QByteArray(kBashRcScript))) {
        return {};
    }
    return bashRcPath;
}

QString powerShellInitCommand() {
    // Keep strictly quote-free (no quotes, backslashes, or %) for safe CreateProcessW + POSIX execvp passing.
    return QStringLiteral(
        "$__gu_h = $env:GHOSTTY_UNION_PANE_HISTFILE; "
        "Remove-Item Env:GHOSTTY_UNION_PANE_HISTFILE -ErrorAction SilentlyContinue; "
        "if ($__gu_h) { "
        "if (-not (Get-Module PSReadLine)) { Import-Module PSReadLine -ErrorAction SilentlyContinue }; "
        "if (Get-Command Set-PSReadLineOption -ErrorAction SilentlyContinue) { "
        "Set-PSReadLineOption -HistorySavePath $__gu_h -HistorySaveStyle SaveIncrementally "
        "} "
        "}; "
        "Remove-Variable __gu_h -ErrorAction SilentlyContinue");
}

bool isPowerShellExecutable(const QString &shellPathOrName) {
    const QString base = extractExecutableBaseName(shellPathOrName);
    return base.compare(QStringLiteral("pwsh"), Qt::CaseInsensitive) == 0 ||
           base.compare(QStringLiteral("pwsh.exe"), Qt::CaseInsensitive) == 0 ||
           base.compare(QStringLiteral("powershell"), Qt::CaseInsensitive) == 0 ||
           base.compare(QStringLiteral("powershell.exe"), Qt::CaseInsensitive) == 0;
}

QString buildWindowsShellCommandLine(const QString &shellOverride,
                                     const QString &resolvedShellExe,
                                     bool hasPaneHistory) {
    const QString trimmedOverride = shellOverride.trimmed();
    if (!trimmedOverride.isEmpty()) {
        const bool hasWhitespace = std::any_of(trimmedOverride.cbegin(), trimmedOverride.cend(), [](QChar ch) {
            return ch.isSpace();
        });
        if (hasWhitespace) {
            return trimmedOverride;
        }
    }

    QString nativeExe = resolvedShellExe;
    nativeExe.replace(QLatin1Char('/'), QLatin1Char('\\'));
    QString cmdLine = QStringLiteral("\"%1\"").arg(nativeExe);
    if (hasPaneHistory && isPowerShellExecutable(nativeExe)) {
        cmdLine += QStringLiteral(" -NoExit -Command \"%1\"").arg(powerShellInitCommand());
    }
    return cmdLine;
}

} // namespace GhosttyUnionHistory
