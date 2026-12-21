#pragma once

#include <QString>

namespace GhosttyUnionWorkspace {

inline constexpr int kMaxCommandLength = 2048;
inline constexpr int kMaxCapturedCommandBytes = 4096;

enum class CaptureRejectReason {
    None,
    AlternateScreen,
    EchoOffCanonical,
    Empty,
    LeadingWhitespace,
    ControlChars,
    Oversized,
    SensitivePattern,
    DuplicateOutputStart,
};

struct CommandValidationResult {
    bool valid = false;
    QString normalized;
    QString reason;
};

struct CommandCaptureResult {
    bool accepted = false;
    QString normalized;
    CaptureRejectReason reason = CaptureRejectReason::None;
};

[[nodiscard]] const char *captureRejectReasonToken(CaptureRejectReason reason);
[[nodiscard]] bool hasDisallowedCommandControlChars(const QString &text);
[[nodiscard]] CommandValidationResult validateSavedCommandInput(const QString &rawInput);
[[nodiscard]] CommandValidationResult validateSelectionForQuickSave(const QString &rawSelection,
                                                                    bool *rejectedSensitiveOut = nullptr);
[[nodiscard]] bool isSensitiveCommand(const QString &normalizedCommand);
[[nodiscard]] bool isPosixTermiosEchoOffCanonical(unsigned long cLflag);
[[nodiscard]] CommandCaptureResult filterCapturedCommand(const QString &rawCommand,
                                                         bool isPrimaryScreen,
                                                         bool isPosixEchoOffCanonical);

} // namespace GhosttyUnionWorkspace
