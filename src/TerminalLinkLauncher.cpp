#include "TerminalLinkLauncher.h"

#include "ShellProfile.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QUrl>

namespace GhosttyUnionLink {

namespace {

void logLaunchFault(const QString &reason, const QString &target) {
    QTextStream(stderr) << "ghostty-union: seam_type=BOUNDARY_FAULT"
                        << " event_name=links.editor.launch_rejected_or_fallback"
                        << " reason=" << reason << " target=" << target << "\n";
}

bool hasAnyControlChars(const QStringList &list) {
    for (const QString &item : list) {
        if (GhosttyUnionShell::hasInvalidControlChars(item)) {
            return true;
        }
    }
    return false;
}

QString resolveExecutablePath(const QString &editor) {
    const QString trimmed = editor.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    const QFileInfo fi(trimmed);
    if (fi.isAbsolute() && fi.exists() && fi.isExecutable() && !fi.isDir()) {
        return fi.absoluteFilePath();
    }
    return QStandardPaths::findExecutable(trimmed);
}

QStringList selectArgTemplate(int line, int column, const GhosttyUnionConfig::LinksConfig &cfg) {
    if (line > 0 && column > 0 && !cfg.argsWithLineColumn.isEmpty()) {
        return cfg.argsWithLineColumn;
    }
    if (line > 0 && !cfg.argsWithLine.isEmpty()) {
        return cfg.argsWithLine;
    }
    if (!cfg.args.isEmpty()) {
        return cfg.args;
    }
    return {QStringLiteral("{file}")};
}

bool isWindowsAbsolutePath(const QString &path) {
    if (path.size() >= 3 && path.at(0).isLetter() && path.at(1) == QLatin1Char(':')
        && (path.at(2) == QLatin1Char('\\') || path.at(2) == QLatin1Char('/'))) {
        return true;
    }
    return path.startsWith(QStringLiteral("\\\\")) || path.startsWith(QStringLiteral("//"));
}

QString formatFilePathForOs(const QString &filePath, GhosttyUnionShell::TargetOs targetOs) {
    if (targetOs == GhosttyUnionShell::TargetOs::Windows) {
        QString out = isWindowsAbsolutePath(filePath) ? filePath : QFileInfo(filePath).absoluteFilePath();
        out.replace(QLatin1Char('/'), QLatin1Char('\\'));
        return out;
    }
    return QFileInfo(filePath).absoluteFilePath();
}

QString resolveWindowsFallbackNotepad() {
    const QString fromPath = QStandardPaths::findExecutable(QStringLiteral("notepad.exe"));
    if (!fromPath.isEmpty()) {
        return QDir::toNativeSeparators(fromPath);
    }
    QString sysRoot = qEnvironmentVariable("SystemRoot").trimmed();
    if (sysRoot.isEmpty()) {
        sysRoot = QStringLiteral("C:\\Windows");
    }
    const QString candidate = QDir(sysRoot).filePath(QStringLiteral("System32/notepad.exe"));
    const QFileInfo fi(candidate);
    if (fi.exists() && fi.isFile()) {
        return QDir::toNativeSeparators(fi.absoluteFilePath());
    }
    return {};
}

} // namespace

QStringList buildEditorArgv(const QString &absPath,
                            int line,
                            int column,
                            const GhosttyUnionConfig::LinksConfig &linksConfig) {
    const QStringList tmpl = selectArgTemplate(line, column, linksConfig);
    const QString lineStr = line > 0 ? QString::number(line) : QString();
    const QString colStr = column > 0 ? QString::number(column) : QString();

    QStringList argv;
    argv.reserve(tmpl.size());
    for (QString item : tmpl) {
        item.replace(QStringLiteral("{file}"), absPath);
        item.replace(QStringLiteral("{line}"), lineStr);
        item.replace(QStringLiteral("{column}"), colStr);
        argv.append(std::move(item));
    }
    return argv;
}

LinkEditorInvocation buildLinkEditorInvocation(const QString &filePath,
                                               int line,
                                               int column,
                                               const GhosttyUnionConfig::LinksConfig &linksConfig) {
    LinkEditorInvocation inv;
    if (filePath.trimmed().isEmpty()
        || GhosttyUnionShell::hasInvalidControlChars(filePath)
        || GhosttyUnionShell::hasInvalidControlChars(linksConfig.editor)
        || hasAnyControlChars(linksConfig.args)
        || hasAnyControlChars(linksConfig.argsWithLine)
        || hasAnyControlChars(linksConfig.argsWithLineColumn)) {
        inv.errorReason = QStringLiteral("control_chars");
        return inv;
    }

    const QFileInfo fi(filePath);
    const QString absPath = QDir::toNativeSeparators(fi.absoluteFilePath());

    const QString editor = linksConfig.editor.trimmed();
    if (editor.isEmpty()) {
        if (line > 0) {
            const QString kateExe = QStandardPaths::findExecutable(QStringLiteral("kate"));
            if (!kateExe.isEmpty()) {
                inv.valid = true;
                inv.program = kateExe;
                inv.args << QStringLiteral("--line") << QString::number(line);
                if (column > 0) {
                    inv.args << QStringLiteral("--column") << QString::number(column);
                }
                inv.args << absPath;
                return inv;
            }
        }
        inv.useBuiltInFallback = true;
        return inv;
    }

    const QString resolvedExe = resolveExecutablePath(editor);
    if (resolvedExe.isEmpty()) {
        inv.useBuiltInFallback = true;
        inv.errorReason = QStringLiteral("executable_not_found");
        return inv;
    }

    inv.valid = true;
    inv.program = resolvedExe;
    inv.args = buildEditorArgv(absPath, line, column, linksConfig);
    return inv;
}

LinkEditorInvocation buildOsFallbackInvocation(const QString &filePath,
                                               GhosttyUnionShell::TargetOs targetOs,
                                               const QString &fallbackProgramOverride) {
    LinkEditorInvocation inv;
    if (filePath.trimmed().isEmpty()
        || GhosttyUnionShell::hasInvalidControlChars(filePath)
        || GhosttyUnionShell::hasInvalidControlChars(fallbackProgramOverride)) {
        inv.errorReason = QStringLiteral("control_chars");
        return inv;
    }

    if (targetOs != GhosttyUnionShell::TargetOs::Windows) {
        return inv;
    }

    QString program = fallbackProgramOverride.trimmed();
    if (program.isEmpty()) {
        program = resolveWindowsFallbackNotepad();
    }
    if (program.isEmpty()) {
        inv.errorReason = QStringLiteral("windows_fallback_editor_not_found");
        return inv;
    }

    inv.valid = true;
    inv.useBuiltInFallback = true;
    inv.program = program;
    inv.args = {formatFilePathForOs(filePath, targetOs)};
    return inv;
}

bool openLocalFile(const QString &filePath,
                   int line,
                   int column,
                   const GhosttyUnionConfig::LinksConfig &linksConfig) {
    if (filePath.trimmed().isEmpty()
        || GhosttyUnionShell::hasInvalidControlChars(filePath)
        || GhosttyUnionShell::hasInvalidControlChars(linksConfig.editor)
        || hasAnyControlChars(linksConfig.args)
        || hasAnyControlChars(linksConfig.argsWithLine)
        || hasAnyControlChars(linksConfig.argsWithLineColumn)) {
        logLaunchFault(QStringLiteral("control_chars"), filePath);
        return false;
    }

    const QFileInfo fi(filePath);
    if (!fi.exists()) {
        return false;
    }
    const QString absPath = fi.absoluteFilePath();
    if (fi.isFile()) {
        const LinkEditorInvocation inv = buildLinkEditorInvocation(absPath, line, column, linksConfig);
        if (inv.valid && !inv.program.isEmpty()) {
            if (QProcess::startDetached(inv.program, inv.args)) {
                return true;
            }
            logLaunchFault(QStringLiteral("start_detached_failed"), absPath);
        } else if (!inv.errorReason.isEmpty()) {
            logLaunchFault(inv.errorReason, absPath);
        }
    }
    if (QDesktopServices::openUrl(QUrl::fromLocalFile(absPath))) {
        return true;
    }
#ifdef Q_OS_WIN
    if (fi.isFile()) {
        const LinkEditorInvocation fallback =
            buildOsFallbackInvocation(absPath, GhosttyUnionShell::TargetOs::Windows);
        if (fallback.valid && !fallback.program.isEmpty()) {
            if (QProcess::startDetached(fallback.program, fallback.args)) {
                logLaunchFault(QStringLiteral("os_open_fallback_notepad"), absPath);
                return true;
            }
            logLaunchFault(QStringLiteral("windows_fallback_start_detached_failed"), absPath);
        } else if (!fallback.errorReason.isEmpty()) {
            logLaunchFault(fallback.errorReason, absPath);
        }
    }
#endif
    logLaunchFault(QStringLiteral("os_open_failed"), absPath);
    return false;
}

} // namespace GhosttyUnionLink
