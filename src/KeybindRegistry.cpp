#include "KeybindRegistry.h"

#include <QKeyEvent>
#include <QTextStream>

#include <algorithm>

namespace GhosttyUnionKeybinds {

namespace {

struct BoundChord {
    KeyChord chord;
    int priority = 0;
};

void pushDiag(QList<KeybindDiagnostic> *out,
              KeybindDiagnostic::Severity sev,
              const QString &code,
              const QString &msg,
              int line,
              int col) {
    if (out) {
        out->append(KeybindDiagnostic{sev, code, msg, line, col});
    }
}

void applyLayer(const QList<KeybindOverrideEntry> &entries,
                bool isActiveLayer,
                int layerPriority,
                GhosttyUnionShell::TargetOs parseOs,
                QMap<ActionId, QList<BoundChord>> &bindings,
                QList<KeybindDiagnostic> *diags) {
    for (const KeybindOverrideEntry &entry : entries) {
        const auto actionOpt = actionIdFromName(entry.actionName);
        if (!actionOpt.has_value()) {
            pushDiag(diags, KeybindDiagnostic::Severity::Warning,
                     QStringLiteral("keybind.action.unknown"),
                     QStringLiteral("Unknown keybind action '%1'").arg(entry.actionName),
                     entry.line, entry.column);
            continue;
        }
        const ActionId id = *actionOpt;
        if (entry.explicitUnbind) {
            if (isActiveLayer) {
                bindings[id].clear();
            }
            continue;
        }

        const QList<BoundChord> prev = bindings.value(id);
        QList<BoundChord> next;
        bool hadValidOrDirective = false;
        bool unbindRequested = false;

        for (const QString &raw : entry.rawChords) {
            const QString trimmed = raw.trimmed();
            if (trimmed.compare(QLatin1String("unbind"), Qt::CaseInsensitive) == 0) {
                unbindRequested = true;
                hadValidOrDirective = true;
                continue;
            }
            if (trimmed.compare(QLatin1String("default"), Qt::CaseInsensitive) == 0) {
                hadValidOrDirective = true;
                for (const BoundChord &bc : prev) {
                    const auto it = std::find_if(next.begin(), next.end(),
                                                 [&](const BoundChord &x) { return x.chord == bc.chord; });
                    if (it == next.end()) {
                        next.append(bc);
                    }
                }
                continue;
            }

            QString errCode;
            QString errMsg;
            const auto chordOpt = parseKeyChord(trimmed, parseOs, &errCode, &errMsg);
            if (!chordOpt.has_value()) {
                pushDiag(diags, KeybindDiagnostic::Severity::Warning, errCode,
                         QStringLiteral("Invalid keybind '%1' for '%2': %3")
                             .arg(trimmed, entry.actionName, errMsg),
                         entry.line, entry.column);
                continue;
            }
            hadValidOrDirective = true;
            const auto it = std::find_if(next.begin(), next.end(),
                                         [&](const BoundChord &x) { return x.chord == *chordOpt; });
            if (it == next.end()) {
                next.append(BoundChord{*chordOpt, layerPriority});
            } else if (layerPriority > it->priority) {
                it->priority = layerPriority;
            }
        }

        if (isActiveLayer && hadValidOrDirective) {
            if (unbindRequested) {
                bindings[id].clear();
            } else {
                bindings[id] = std::move(next);
            }
        }
    }
}

} // namespace

DesktopPreset KeybindRegistry::detectDesktopPreset(GhosttyUnionShell::TargetOs os,
                                                   const QString &xdgCurrentDesktop,
                                                   const QString &xdgSessionDesktop) {
    return GhosttyUnionKeybinds::detectDesktopPreset(os, xdgCurrentDesktop, xdgSessionDesktop);
}

const QList<ActionMetadata> &KeybindRegistry::catalog() {
    return actionCatalog();
}

KeybindRegistry KeybindRegistry::forPreset(DesktopPreset preset, GhosttyUnionShell::TargetOs targetOs) {
    KeybindOverrides ov;
    ov.presetName = desktopPresetName(preset == DesktopPreset::Auto ? DesktopPreset::Default : preset);
    return resolve(ov, targetOs, {}, {}, nullptr);
}

KeybindRegistry KeybindRegistry::resolve(const KeybindOverrides &overrides,
                                         GhosttyUnionShell::TargetOs targetOs,
                                         const QString &xdgCurrentDesktop,
                                         const QString &xdgSessionDesktop,
                                         QList<KeybindDiagnostic> *diagnosticsOut) {
    const DesktopPreset detected = GhosttyUnionKeybinds::detectDesktopPreset(
        targetOs, xdgCurrentDesktop, xdgSessionDesktop);

    DesktopPreset resolvedPreset = detected;
    const QString rawPreset = overrides.presetName.trimmed();
    if (!rawPreset.isEmpty()) {
        const auto parsed = parseDesktopPreset(rawPreset);
        if (!parsed.has_value()) {
            pushDiag(diagnosticsOut, KeybindDiagnostic::Severity::Warning,
                     QStringLiteral("keybind.preset.invalid"),
                     QStringLiteral("Unknown keybind preset '%1'; falling back to '%2'")
                         .arg(rawPreset, desktopPresetName(detected)),
                     overrides.presetLine, overrides.presetColumn);
        } else if (*parsed != DesktopPreset::Auto) {
            resolvedPreset = *parsed;
        }
    }

    QMap<ActionId, QList<BoundChord>> working;
    const auto presetMap = presetChordStrings(resolvedPreset);
    for (const ActionMetadata &meta : actionCatalog()) {
        QList<BoundChord> list;
        for (const QString &chordStr : presetMap.value(meta.id)) {
            if (const auto parsed = parseKeyChord(chordStr, targetOs)) {
                list.append(BoundChord{*parsed, 0});
            }
        }
        working.insert(meta.id, std::move(list));
    }

    using GhosttyUnionShell::TargetOs;
    DesktopPreset activeDe = DesktopPreset::Default;
    if (targetOs == TargetOs::Linux) {
        if (detected == DesktopPreset::Gnome || detected == DesktopPreset::Kde) {
            activeDe = detected;
        } else if (resolvedPreset == DesktopPreset::Gnome || resolvedPreset == DesktopPreset::Kde) {
            activeDe = resolvedPreset;
        }
    }

    applyLayer(overrides.base, true, 1, targetOs, working, diagnosticsOut);
    applyLayer(overrides.linuxOs, targetOs == TargetOs::Linux, 2, TargetOs::Linux, working, diagnosticsOut);
    applyLayer(overrides.windowsOs, targetOs == TargetOs::Windows, 2, TargetOs::Windows, working, diagnosticsOut);
    applyLayer(overrides.macOs, targetOs == TargetOs::MacOS, 2, TargetOs::MacOS, working, diagnosticsOut);
    applyLayer(overrides.gnomeDe, targetOs == TargetOs::Linux && activeDe == DesktopPreset::Gnome,
               3, TargetOs::Linux, working, diagnosticsOut);
    applyLayer(overrides.kdeDe, targetOs == TargetOs::Linux && activeDe == DesktopPreset::Kde,
               3, TargetOs::Linux, working, diagnosticsOut);

    struct Owner {
        ActionId action;
        int priority;
    };
    QMap<KeyChord, Owner> winners;
    QStringList conflictActions;
    int conflictCount = 0;

    for (const ActionMetadata &meta : actionCatalog()) {
        const ActionId id = meta.id;
        for (const BoundChord &bc : working.value(id)) {
            const auto it = winners.find(bc.chord);
            if (it == winners.end()) {
                winners.insert(bc.chord, Owner{id, bc.priority});
                continue;
            }
            ++conflictCount;
            const QString chordText = formatChordForDisplay(bc.chord, targetOs);
            const QString prevName = QString::fromLatin1(actionMetadata(it->action).name);
            const QString currName = QString::fromLatin1(meta.name);
            conflictActions.append(prevName + QLatin1Char('/') + currName);
            const bool currentWins = (bc.priority >= it->priority);
            pushDiag(diagnosticsOut, KeybindDiagnostic::Severity::Warning,
                     QStringLiteral("keybind.chord.conflict"),
                     QStringLiteral("Duplicate keybind '%1' shared by '%2' and '%3' ('%4' wins)")
                         .arg(chordText, prevName, currName, currentWins ? currName : prevName),
                     0, 0);
            if (currentWins) {
                it->action = id;
                it->priority = bc.priority;
            }
        }
    }

    KeybindRegistry reg;
    reg.m_activePreset = resolvedPreset;
    reg.m_targetOs = targetOs;
    for (const ActionMetadata &meta : actionCatalog()) {
        QList<KeyChord> active;
        for (const BoundChord &bc : working.value(meta.id)) {
            const auto it = winners.constFind(bc.chord);
            if (it != winners.constEnd() && it->action == meta.id) {
                active.append(bc.chord);
                reg.m_chordToAction.insert(bc.chord, meta.id);
            }
        }
        reg.m_actionChords.insert(meta.id, std::move(active));
    }

    if (diagnosticsOut != nullptr && (conflictCount > 0 || resolvedPreset != DesktopPreset::Default)) {
        QTextStream(stderr)
            << "ghostty-union: seam_type=RULE_DIVERGENCE event_name=keybind.preset.resolved preset="
            << desktopPresetName(resolvedPreset)
            << " conflicts=" << conflictCount
            << (conflictActions.isEmpty()
                    ? QString()
                    : QStringLiteral(" actions=") + conflictActions.join(QLatin1Char(',')))
            << "\n";
    }
    return reg;
}

std::optional<ActionId> KeybindRegistry::matchKeyEvent(const QKeyEvent *event) const {
    return matchKeyEvent(event, m_targetOs, false);
}

std::optional<ActionId> KeybindRegistry::matchKeyEvent(const QKeyEvent *event,
                                                       GhosttyUnionShell::TargetOs os,
                                                       bool macDontSwap) const {
    if (!event) {
        return std::nullopt;
    }
    const Qt::KeyboardModifiers qtMods = event->modifiers();
    const bool swapMac = (os == GhosttyUnionShell::TargetOs::MacOS && !macDontSwap);
    LogicalMods mods = LogicalMod::None;
    if (qtMods.testFlag(Qt::ShiftModifier)) mods |= LogicalMod::Shift;
    if (qtMods.testFlag(Qt::AltModifier)) mods |= LogicalMod::Alt;
    if (qtMods.testFlag(Qt::ControlModifier)) mods |= swapMac ? LogicalMod::Cmd : LogicalMod::Ctrl;
    if (qtMods.testFlag(Qt::MetaModifier)) mods |= swapMac ? LogicalMod::Ctrl : LogicalMod::Cmd;

    return matchChord(normalizeKeyChord(mods, event->key()));
}

std::optional<ActionId> KeybindRegistry::matchChord(const KeyChord &chord) const {
    const auto it = m_chordToAction.constFind(chord);
    if (it == m_chordToAction.constEnd()) {
        return std::nullopt;
    }
    return it.value();
}

QList<KeyChord> KeybindRegistry::bindingsFor(ActionId id) const {
    return m_actionChords.value(id);
}

QString KeybindRegistry::primaryDisplayString(ActionId id) const {
    const QList<KeyChord> chords = m_actionChords.value(id);
    if (chords.isEmpty()) {
        return {};
    }
    return formatChordForDisplay(chords.first(), m_targetOs);
}

QString KeybindRegistry::formatMenuLabel(const QString &baseLabel, ActionId id) const {
    const QString chord = primaryDisplayString(id);
    if (chord.isEmpty()) {
        return baseLabel;
    }
    return baseLabel + QLatin1Char('\t') + chord;
}

QString KeybindRegistry::formatTooltipChord(ActionId id) const {
    const QString chord = primaryDisplayString(id);
    if (chord.isEmpty()) {
        return {};
    }
    return QStringLiteral(" (%1)").arg(chord);
}

} // namespace GhosttyUnionKeybinds
