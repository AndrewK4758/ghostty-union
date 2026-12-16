#include "KeybindRegistry.h"

namespace GhosttyUnionKeybinds {

namespace {

struct KeyNameEntry {
    int qtKey;
    const char *canonicalName;
    const char *aliasName;
};

constexpr KeyNameEntry kNamedKeys[] = {
    {Qt::Key_Return,       "Return",       "enter"},
    {Qt::Key_Tab,          "Tab",          nullptr},
    {Qt::Key_Backtab,      "Backtab",      nullptr},
    {Qt::Key_Backspace,    "Backspace",    nullptr},
    {Qt::Key_Space,        "Space",        nullptr},
    {Qt::Key_Escape,       "Escape",       "esc"},
    {Qt::Key_Delete,       "Delete",       "del"},
    {Qt::Key_Insert,       "Insert",       "ins"},
    {Qt::Key_Home,         "Home",         nullptr},
    {Qt::Key_End,          "End",          nullptr},
    {Qt::Key_PageUp,       "PageUp",       "pgup"},
    {Qt::Key_PageDown,     "PageDown",     "pgdown"},
    {Qt::Key_Left,         "Left",         nullptr},
    {Qt::Key_Right,        "Right",        nullptr},
    {Qt::Key_Up,           "Up",           nullptr},
    {Qt::Key_Down,         "Down",         nullptr},
    {Qt::Key_Plus,         "+",            "plus"},
    {Qt::Key_Equal,        "=",            "equal"},
    {Qt::Key_Minus,        "-",            "minus"},
    {Qt::Key_Underscore,   "_",            "underscore"},
    {Qt::Key_BracketLeft,  "[",            "bracketleft"},
    {Qt::Key_BracketRight, "]",            "bracketright"},
    {Qt::Key_BraceLeft,    "{",            "braceleft"},
    {Qt::Key_BraceRight,   "}",            "braceright"},
    {Qt::Key_Comma,        ",",            "comma"},
    {Qt::Key_Less,         "<",            "less"},
    {Qt::Key_Period,       ".",            "period"},
    {Qt::Key_Greater,      ">",            "greater"},
    {Qt::Key_Slash,        "/",            "slash"},
    {Qt::Key_Question,     "?",            "question"},
    {Qt::Key_Backslash,    "\\",           "backslash"},
    {Qt::Key_Bar,          "|",            "bar"},
    {Qt::Key_Semicolon,    ";",            "semicolon"},
    {Qt::Key_Colon,        ":",            "colon"},
    {Qt::Key_Apostrophe,   "'",            "apostrophe"},
    {Qt::Key_QuoteDbl,     "\"",           "quote"},
    {Qt::Key_QuoteLeft,    "`",            "backquote"},
    {Qt::Key_AsciiTilde,   "~",            "grave"},
};

int canonicalizeShiftedKey(int qtKey) {
    switch (qtKey) {
    case Qt::Key_BraceLeft:   return Qt::Key_BracketLeft;
    case Qt::Key_BraceRight:  return Qt::Key_BracketRight;
    case Qt::Key_Less:        return Qt::Key_Comma;
    case Qt::Key_Greater:     return Qt::Key_Period;
    case Qt::Key_Plus:        return Qt::Key_Equal;
    case Qt::Key_Underscore:  return Qt::Key_Minus;
    case Qt::Key_Colon:       return Qt::Key_Semicolon;
    case Qt::Key_QuoteDbl:    return Qt::Key_Apostrophe;
    case Qt::Key_Question:    return Qt::Key_Slash;
    case Qt::Key_Bar:         return Qt::Key_Backslash;
    case Qt::Key_AsciiTilde:  return Qt::Key_QuoteLeft;
    case Qt::Key_Exclam:      return Qt::Key_1;
    case Qt::Key_At:          return Qt::Key_2;
    case Qt::Key_NumberSign:  return Qt::Key_3;
    case Qt::Key_Dollar:      return Qt::Key_4;
    case Qt::Key_Percent:     return Qt::Key_5;
    case Qt::Key_AsciiCircum: return Qt::Key_6;
    case Qt::Key_Ampersand:   return Qt::Key_7;
    case Qt::Key_Asterisk:    return Qt::Key_8;
    case Qt::Key_ParenLeft:   return Qt::Key_9;
    case Qt::Key_ParenRight:  return Qt::Key_0;
    default:                  return qtKey;
    }
}

bool isAllowedBareKey(int canonicalKey) {
    return canonicalKey >= Qt::Key_F1 && canonicalKey <= Qt::Key_F24;
}

std::optional<LogicalMod> parseModifierToken(const QString &tok, GhosttyUnionShell::TargetOs targetOs) {
    const QString lower = tok.toLower();
    if (lower == QLatin1String("ctrl") || lower == QLatin1String("control")) return LogicalMod::Ctrl;
    if (lower == QLatin1String("shift")) return LogicalMod::Shift;
    if (lower == QLatin1String("alt") || lower == QLatin1String("option") || lower == QLatin1String("opt")) {
        return LogicalMod::Alt;
    }
    if (lower == QLatin1String("cmd") || lower == QLatin1String("command")
        || lower == QLatin1String("super") || lower == QLatin1String("meta")) {
        return LogicalMod::Cmd;
    }
    if (lower == QLatin1String("primary")) {
        return targetOs == GhosttyUnionShell::TargetOs::MacOS ? LogicalMod::Cmd : LogicalMod::Ctrl;
    }
    return std::nullopt;
}

int parseKeyToken(const QString &tok) {
    if (tok.size() == 1) {
        const QChar ch = tok.at(0);
        if (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) return Qt::Key_A + (ch.unicode() - 'a');
        if (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z')) return Qt::Key_A + (ch.unicode() - 'A');
        if (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) return Qt::Key_0 + (ch.unicode() - '0');
    }

    const QString lower = tok.toLower();
    if (lower.startsWith(QLatin1Char('f')) && lower.size() >= 2 && lower.size() <= 3) {
        bool ok = false;
        const int num = lower.mid(1).toInt(&ok);
        if (ok && num >= 1 && num <= 24) {
            return Qt::Key_F1 + (num - 1);
        }
    }
    for (const KeyNameEntry &entry : kNamedKeys) {
        if (lower == QString::fromLatin1(entry.canonicalName).toLower()) {
            return entry.qtKey;
        }
        if (entry.aliasName && lower == QLatin1String(entry.aliasName)) {
            return entry.qtKey;
        }
    }
    return 0;
}

QString formatKeyName(int qtKey) {
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) {
        return QString(QLatin1Char(static_cast<char>('A' + (qtKey - Qt::Key_A))));
    }
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
        return QString(QLatin1Char(static_cast<char>('0' + (qtKey - Qt::Key_0))));
    }
    if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F24) {
        return QStringLiteral("F%1").arg(1 + (qtKey - Qt::Key_F1));
    }
    if (qtKey == Qt::Key_Enter) return QStringLiteral("Return");
    if (qtKey == Qt::Key_Backtab) return QStringLiteral("Tab");
    for (const KeyNameEntry &entry : kNamedKeys) {
        if (entry.qtKey == qtKey) {
            return QString::fromLatin1(entry.canonicalName);
        }
    }
    return {};
}

bool tokenizeChordString(const QString &raw, QStringList &outTokens) {
    outTokens.clear();
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty() || GhosttyUnionShell::hasInvalidControlChars(trimmed)) {
        return false;
    }
    int pos = 0;
    const int n = trimmed.size();
    while (pos < n) {
        while (pos < n && trimmed.at(pos).isSpace()) {
            ++pos;
        }
        const QString rest = trimmed.mid(pos).trimmed();
        if (rest == QLatin1String("+")) {
            outTokens.append(QStringLiteral("+"));
            return true;
        }
        const int plusIdx = trimmed.indexOf(QLatin1Char('+'), pos);
        if (plusIdx < 0) {
            if (rest.isEmpty()) return false;
            outTokens.append(rest);
            return true;
        }
        const QString tok = trimmed.mid(pos, plusIdx - pos).trimmed();
        if (tok.isEmpty()) return false;
        outTokens.append(tok);
        pos = plusIdx + 1;
        if (pos >= n) return false;
    }
    return !outTokens.isEmpty();
}

} // namespace

KeyChord normalizeKeyChord(LogicalMods mods, int qtKey) {
    int displayKey = qtKey;
    int canonical = qtKey;
    if (canonical == Qt::Key_Backtab) {
        mods |= LogicalMod::Shift;
        canonical = Qt::Key_Tab;
        displayKey = Qt::Key_Tab;
    } else if (canonical == Qt::Key_Enter) {
        canonical = Qt::Key_Return;
        displayKey = Qt::Key_Return;
    }
    if (mods.testFlag(LogicalMod::Shift)) {
        canonical = canonicalizeShiftedKey(canonical);
    }
    return KeyChord{mods, canonical, displayKey};
}

std::optional<KeyChord> parseKeyChord(const QString &raw,
                                      GhosttyUnionShell::TargetOs targetOs,
                                      QString *errorCodeOut,
                                      QString *errorMessageOut) {
    QStringList tokens;
    if (!tokenizeChordString(raw, tokens)) {
        if (errorCodeOut) *errorCodeOut = QStringLiteral("keybind.chord.invalid");
        if (errorMessageOut) *errorMessageOut = QStringLiteral("malformed chord syntax");
        return std::nullopt;
    }

    LogicalMods mods = LogicalMod::None;
    for (int i = 0; i + 1 < tokens.size(); ++i) {
        const auto modOpt = parseModifierToken(tokens.at(i), targetOs);
        if (!modOpt.has_value()) {
            if (errorCodeOut) *errorCodeOut = QStringLiteral("keybind.chord.invalid");
            if (errorMessageOut) {
                *errorMessageOut = QStringLiteral("unknown modifier '%1'").arg(tokens.at(i));
            }
            return std::nullopt;
        }
        if (mods.testFlag(*modOpt)) {
            if (errorCodeOut) *errorCodeOut = QStringLiteral("keybind.chord.invalid");
            if (errorMessageOut) {
                *errorMessageOut = QStringLiteral("duplicate modifier '%1'").arg(tokens.at(i));
            }
            return std::nullopt;
        }
        mods |= *modOpt;
    }

    const int qtKey = parseKeyToken(tokens.last());
    if (qtKey == 0) {
        if (errorCodeOut) *errorCodeOut = QStringLiteral("keybind.chord.invalid");
        if (errorMessageOut) {
            *errorMessageOut = QStringLiteral("unknown key '%1'").arg(tokens.last());
        }
        return std::nullopt;
    }

    const KeyChord chord = normalizeKeyChord(mods, qtKey);
    if (chord.mods == LogicalMod::None && !isAllowedBareKey(chord.key)) {
        if (errorCodeOut) *errorCodeOut = QStringLiteral("keybind.chord.bare_key");
        if (errorMessageOut) {
            *errorMessageOut = QStringLiteral("bare key '%1' requires a modifier (only F1-F24 allowed bare)")
                                   .arg(tokens.last());
        }
        return std::nullopt;
    }
    return chord;
}

QString formatChordForDisplay(const KeyChord &chord, GhosttyUnionShell::TargetOs targetOs) {
    if (!chord.isValid()) {
        return {};
    }
    QStringList parts;
    if (targetOs == GhosttyUnionShell::TargetOs::MacOS) {
        if (chord.mods.testFlag(LogicalMod::Cmd)) parts.append(QStringLiteral("Cmd"));
        if (chord.mods.testFlag(LogicalMod::Ctrl)) parts.append(QStringLiteral("Ctrl"));
        if (chord.mods.testFlag(LogicalMod::Alt)) parts.append(QStringLiteral("Alt"));
        if (chord.mods.testFlag(LogicalMod::Shift)) parts.append(QStringLiteral("Shift"));
    } else {
        if (chord.mods.testFlag(LogicalMod::Ctrl)) parts.append(QStringLiteral("Ctrl"));
        if (chord.mods.testFlag(LogicalMod::Alt)) parts.append(QStringLiteral("Alt"));
        if (chord.mods.testFlag(LogicalMod::Cmd)) parts.append(QStringLiteral("Super"));
        if (chord.mods.testFlag(LogicalMod::Shift)) parts.append(QStringLiteral("Shift"));
    }
    const QString keyName = formatKeyName(chord.displayKey != 0 ? chord.displayKey : chord.key);
    if (keyName.isEmpty()) {
        return {};
    }
    parts.append(keyName);
    return parts.join(QLatin1Char('+'));
}

} // namespace GhosttyUnionKeybinds
