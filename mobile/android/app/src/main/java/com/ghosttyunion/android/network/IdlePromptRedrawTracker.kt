package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.TerminalRenderFrame

/**
 * Tracks a one-shot fail-closed idle-prompt Ctrl+L (0x0C) redraw armed on
 * horizontal-shrink lease takeover and consumed only after post-attach resync.
 */
internal class IdlePromptRedrawTracker {
    var pendingPaneId: String? = null
        private set
    var pendingPrevCols: Int = 0
        private set

    fun armIfEligible(pane: PaneSummary, targetCols: Int, pendingInputCount: Int) {
        if (pane.cols > targetCols &&
            pane.promptState == PromptState.WAITING_FOR_INPUT &&
            pendingInputCount == 0
        ) {
            pendingPaneId = pane.paneId
            pendingPrevCols = pane.cols
        } else {
            clear()
        }
    }

    fun clear() {
        pendingPaneId = null
        pendingPrevCols = 0
    }

    fun clearIfPane(paneId: String) {
        if (pendingPaneId == paneId) clear()
    }

    /**
     * Evaluates readiness and fail-closed guards. Leaves state armed while resync
     * is still pending or before the Mobile lease is held; once both hold, consumes
     * the armed state atomically and returns true iff a single 0x0C byte is safe.
     */
    fun consumeIfReadyAndSafe(
        paneId: String,
        activePaneId: String?,
        awaitingResyncPaneId: String?,
        pane: PaneSummary?,
        pendingInputCount: Int,
        frameProvider: () -> TerminalRenderFrame
    ): Boolean {
        if (pendingPaneId != paneId || activePaneId != paneId) return false
        if (awaitingResyncPaneId == paneId) return false
        if (pane == null || pane.leaseHolder != LeaseHolder.MOBILE) return false
        val prevCols = pendingPrevCols
        clear()
        if (!pane.alive) return false
        if (pane.promptState != PromptState.WAITING_FOR_INPUT) return false
        if (prevCols <= pane.cols) return false
        if (pendingInputCount != 0) return false
        val frame = frameProvider()
        if (frame.isAlternateScreen || frame.isMouseTracking) return false
        return true
    }

    companion object {
        const val CTRL_L: Byte = 0x0C
    }
}
