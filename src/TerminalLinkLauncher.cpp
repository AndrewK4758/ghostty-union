#include "TerminalLinkLauncher.h"

#include "ShellProfile.h"

#include <QDesktopServices>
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
    const QString absPath = fi.absoluteFilePath();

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
    return QDesktopServices::openUrl(QUrl::fromLocalFile(absPath));
}

} // namespace GhosttyUnionLink
