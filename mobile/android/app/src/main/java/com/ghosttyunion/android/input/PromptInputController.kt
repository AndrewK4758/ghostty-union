package com.ghosttyunion.android.input

data class PromptDraftChange(
    val draft: String,
    val immediateControlChar: String? = null
)

object PromptInputController {
    /**
     * Handles draft text changes in buffered prompt mode.
     * When sticky Ctrl is armed/locked and the draft was empty, a single typed character
     * is intercepted immediately so Ctrl+C / Ctrl+D / Ctrl+L still work without leaving
     * the prompt box.
     */
    fun onDraftChanged(
        previousDraft: String,
        nextDraft: String,
        ctrlState: StickyCtrlState
    ): PromptDraftChange {
        if (ctrlState != StickyCtrlState.OFF &&
            previousDraft.isEmpty() &&
            nextDraft.length == 1
        ) {
            return PromptDraftChange(draft = "", immediateControlChar = nextDraft)
        }
        return PromptDraftChange(draft = nextDraft)
    }

    fun canSend(draft: String, paneAlive: Boolean): Boolean =
        draft.isNotEmpty() && paneAlive

    fun modeChipLabel(bufferedPromptMode: Boolean): String =
        if (bufferedPromptMode) "Prompt" else "Raw"

    fun placeholder(
        bufferedPromptMode: Boolean,
        paneAlive: Boolean,
        isDesktopLease: Boolean
    ): String = when {
        !paneAlive -> "Pane exited (read-only)"
        bufferedPromptMode && isDesktopLease -> "Prompt (tap Send to take control)..."
        bufferedPromptMode -> "Prompt (autocomplete, tap Send)..."
        isDesktopLease -> "Raw keys — tap Take Control or type..."
        else -> "Raw keys (sent immediately)..."
    }
}
