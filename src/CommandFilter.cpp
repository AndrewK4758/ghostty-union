#include "CommandFilter.h"

#include <QRegularExpression>
#include <QVector>

#ifndef Q_OS_WIN
#include <termios.h>
#endif

namespace GhosttyUnionWorkspace {

namespace {

const QVector<QRegularExpression> &sensitivePatterns() {
    static const QVector<QRegularExpression> kPatterns = {
        QRegularExpression(
            QStringLiteral(
                R"((?:^|[\s;|&(])(?:export\s+|env\s+|set\s+|\$(?:(?:env|global|script|local|private):)?)?[A-Za-z0-9_.-]*(?:PASS|SECRET|TOKEN|API_KEY|PRIVATE_KEY|ACCESS_KEY|AUTH|CREDENTIAL|COOKIE)[A-Za-z0-9_.-]*\s*=\s*\S)"),
            QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(
            QStringLiteral(R"((?:^|[\s;|&(])(?:curl|wget)\b.*\s(?:-u|--user)(?:\s+\S|=\S|\S))"),
            QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"(\bauthorization\s*:\s*\S)"),
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"(\bbearer\s+\S)"),
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"(\bBasic\s+[A-Za-z0-9+/=]{4,})")),
        QRegularExpression(
            QStringLiteral(
                R"((?:^|[\s;|&(])mysql(?:dump|admin|sh)?\b.*\s(?:-p\S*|--password(?:=\S*|\s+\S+)?))"),
            QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"((?:^|[\s;|&(])sshpass\b)"),
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"((?:^|[\s;|&(])sudo\b.*\s-[A-Za-z]*S\b)"),
                           QRegularExpression::CaseInsensitiveOption),
        QRegularExpression(QStringLiteral(R"([A-Za-z][A-Za-z0-9+.-]*://[^\s/@]*:[^\s/@]+@)")),
        QRegularExpression(QStringLiteral(R"(-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----)")),
        QRegularExpression(QStringLiteral(
            R"((?:^|[\s"'=:])(?:ghp_[A-Za-z0-9_]+|gho_[A-Za-z0-9_]+|github_pat_[A-Za-z0-9_]+|glpat-[A-Za-z0-9_-]+|sk-[A-Za-z0-9_-]{8,}|AKIA[0-9A-Z]{16}|xox[baprs]-[A-Za-z0-9-]+))")),
    };
    return kPatterns;
}

} // namespace

const char *captureRejectReasonToken(CaptureRejectReason reason) {
    switch (reason) {
    case CaptureRejectReason::None:
        return "accepted";
    case CaptureRejectReason::AlternateScreen:
        return "rejected_alt_screen";
    case CaptureRejectReason::EchoOffCanonical:
        return "rejected_echo_off";
    case CaptureRejectReason::Empty:
        return "rejected_empty";
    case CaptureRejectReason::LeadingWhitespace:
        return "rejected_leading_space";
    case CaptureRejectReason::ControlChars:
    case CaptureRejectReason::Oversized:
        return "rejected_control_or_size";
    case CaptureRejectReason::SensitivePattern:
        return "rejected_sensitive";
    case CaptureRejectReason::DuplicateOutputStart:
        return "rejected_duplicate";
    }
    return "rejected_empty";
}

bool hasDisallowedCommandControlChars(const QString &text) {
    for (const QChar ch : text) {
        const char16_t u = ch.unicode();
        if (u <= 0x1F || u == 0x7F || (u >= 0x80 && u <= 0x9F) || u == 0x2028 || u == 0x2029) {
            return true;
        }
    }
    return false;
}

CommandValidationResult validateSavedCommandInput(const QString &rawInput) {
    if (hasDisallowedCommandControlChars(rawInput)) {
        return {false, {}, QStringLiteral("Command cannot contain newlines, tabs, or control characters.")};
    }
    const QString normalized = rawInput.trimmed();
    if (normalized.isEmpty()) {
        return {false, {}, QStringLiteral("Command cannot be empty.")};
    }
    if (normalized.size() > kMaxCommandLength) {
        return {false,
                {},
                QStringLiteral("Command exceeds the maximum length of %1 characters.")
                    .arg(kMaxCommandLength)};
    }
    return {true, normalized, {}};
}

CommandValidationResult validateSelectionForQuickSave(const QString &rawSelection,
                                                      bool *rejectedSensitiveOut) {
    if (rejectedSensitiveOut) {
        *rejectedSensitiveOut = false;
    }
    const CommandValidationResult base = validateSavedCommandInput(rawSelection);
    if (!base.valid) {
        return base;
    }
    if (isSensitiveCommand(base.normalized)) {
        if (rejectedSensitiveOut) {
            *rejectedSensitiveOut = true;
        }
        return {false, {}, QStringLiteral("Selection contains sensitive credentials.")};
    }
    return base;
}

bool isSensitiveCommand(const QString &normalizedCommand) {
    if (normalizedCommand.isEmpty()) {
        return false;
    }
    for (const QRegularExpression &re : sensitivePatterns()) {
        if (re.match(normalizedCommand).hasMatch()) {
            return true;
        }
    }
    return false;
}

bool isPosixTermiosEchoOffCanonical(unsigned long cLflag) {
#ifndef Q_OS_WIN
    return (cLflag & static_cast<unsigned long>(ICANON)) != 0UL &&
           (cLflag & static_cast<unsigned long>(ECHO)) == 0UL;
#else
    (void)cLflag;
    return false;
#endif
}

CommandCaptureResult filterCapturedCommand(const QString &rawCommand,
                                           bool isPrimaryScreen,
                                           bool isPosixEchoOffCanonical) {
    if (!isPrimaryScreen) {
        return {false, {}, CaptureRejectReason::AlternateScreen};
    }
    if (isPosixEchoOffCanonical) {
        return {false, {}, CaptureRejectReason::EchoOffCanonical};
    }
    if (rawCommand.toUtf8().size() > kMaxCapturedCommandBytes) {
        return {false, {}, CaptureRejectReason::Oversized};
    }
    if (!rawCommand.isEmpty() &&
        (rawCommand.at(0) == QLatin1Char(' ') || rawCommand.at(0) == QLatin1Char('\t'))) {
        return {false, {}, CaptureRejectReason::LeadingWhitespace};
    }
    if (hasDisallowedCommandControlChars(rawCommand)) {
        return {false, {}, CaptureRejectReason::ControlChars};
    }
    const QString normalized = rawCommand.trimmed();
    if (normalized.isEmpty()) {
        return {false, {}, CaptureRejectReason::Empty};
    }
    if (normalized.size() > kMaxCommandLength) {
        return {false, {}, CaptureRejectReason::Oversized};
    }
    if (isSensitiveCommand(normalized)) {
        return {false, {}, CaptureRejectReason::SensitivePattern};
    }
    return {true, normalized, CaptureRejectReason::None};
}

} // namespace GhosttyUnionWorkspace
