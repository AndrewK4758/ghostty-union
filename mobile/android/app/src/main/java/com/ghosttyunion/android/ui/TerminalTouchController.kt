package com.ghosttyunion.android.ui

import com.ghosttyunion.android.model.TerminalRenderFrame
import kotlin.math.abs
import kotlin.math.floor
import kotlin.math.hypot

enum class DragAxisLock {
    UNDECIDED,
    VERTICAL,
    HORIZONTAL
}

sealed class TouchScrollAction {
    data class LocalScrollback(val deltaLines: Int) : TouchScrollAction()
    data class MouseWheel(
        val button: Int,
        val col: Int,
        val row: Int,
        val steps: Int
    ) : TouchScrollAction()
    data class RawInput(val bytes: ByteArray) : TouchScrollAction() {
        override fun equals(other: Any?): Boolean =
            this === other || (other is RawInput && bytes.contentEquals(other.bytes))
        override fun hashCode(): Int = bytes.contentHashCode()
    }
    data object None : TouchScrollAction()
}

sealed class TouchTapAction {
    data class MouseClick(val col: Int, val row: Int) : TouchTapAction()
    data object FocusKeyboard : TouchTapAction()
}

data class FlingGuardSnapshot(
    val isConnected: Boolean,
    val activePaneId: String?,
    val isMouseTracking: Boolean,
    val isAlternateScreen: Boolean
) {
    companion object {
        fun capture(
            isConnected: Boolean,
            activePaneId: String?,
            frame: TerminalRenderFrame
        ): FlingGuardSnapshot = FlingGuardSnapshot(
            isConnected = isConnected,
            activePaneId = activePaneId,
            isMouseTracking = frame.isMouseTracking,
            isAlternateScreen = frame.isAlternateScreen
        )
    }
}

/**
 * Pure-Kotlin touch coordinate, axis-lock, horizontal-pan, and mode-aware scroll/tap router.
 */
object TerminalTouchController {
    const val MOUSE_ACTION_PRESS = 0
    const val MOUSE_ACTION_RELEASE = 1
    const val MOUSE_ACTION_MOTION = 2

    const val MOUSE_BUTTON_LEFT = 0
    const val MOUSE_BUTTON_MIDDLE = 1
    const val MOUSE_BUTTON_RIGHT = 2
    const val MOUSE_BUTTON_WHEEL_UP = 4
    const val MOUSE_BUTTON_WHEEL_DOWN = 5

    const val MAX_SCROLL_STEPS_PER_TICK = 24
    private const val HORIZONTAL_BIAS_RATIO = 1.15f

    private val ARROW_UP_NORMAL = byteArrayOf(0x1B, '['.code.toByte(), 'A'.code.toByte())
    private val ARROW_DOWN_NORMAL = byteArrayOf(0x1B, '['.code.toByte(), 'B'.code.toByte())
    private val ARROW_UP_APP = byteArrayOf(0x1B, 'O'.code.toByte(), 'A'.code.toByte())
    private val ARROW_DOWN_APP = byteArrayOf(0x1B, 'O'.code.toByte(), 'B'.code.toByte())

    fun mapTouchToCell(
        xPx: Float,
        yPx: Float,
        horizontalPadPx: Float,
        panXPx: Float,
        viewportOffsetYPx: Float,
        cellWidthPx: Float,
        cellHeightPx: Float,
        cols: Int,
        rows: Int
    ): Pair<Int, Int> {
        if (!xPx.isFinite() || !yPx.isFinite() ||
            !horizontalPadPx.isFinite() || !panXPx.isFinite() || !viewportOffsetYPx.isFinite() ||
            !cellWidthPx.isFinite() || !cellHeightPx.isFinite() ||
            cellWidthPx <= 0f || cellHeightPx <= 0f || cols <= 0 || rows <= 0
        ) {
            return 0 to 0
        }
        val contentX = xPx - horizontalPadPx + panXPx
        val contentY = yPx + viewportOffsetYPx
        val col = floor(contentX / cellWidthPx).toInt().coerceIn(0, cols - 1)
        val row = floor(contentY / cellHeightPx).toInt().coerceIn(0, rows - 1)
        return col to row
    }

    fun resolveDragAxis(
        totalDxPx: Float,
        totalDyPx: Float,
        touchSlopPx: Float,
        canPanHorizontal: Boolean
    ): DragAxisLock {
        if (!totalDxPx.isFinite() || !totalDyPx.isFinite() || !touchSlopPx.isFinite()) {
            return DragAxisLock.UNDECIDED
        }
        val slop = maxOf(1f, touchSlopPx)
        val absX = abs(totalDxPx)
        val absY = abs(totalDyPx)
        if (!canPanHorizontal) {
            return if (absY >= slop && absY >= absX) DragAxisLock.VERTICAL else DragAxisLock.UNDECIDED
        }
        if (hypot(absX, absY) < slop) return DragAxisLock.UNDECIDED
        return if (absX > absY * HORIZONTAL_BIAS_RATIO) {
            DragAxisLock.HORIZONTAL
        } else {
            DragAxisLock.VERTICAL
        }
    }

    fun applyHorizontalPan(
        currentPanXPx: Float,
        dragDeltaXPx: Float,
        maxPanXPx: Float
    ): Float {
        if (!maxPanXPx.isFinite() || maxPanXPx <= 0f) return 0f
        val base = if (currentPanXPx.isFinite()) currentPanXPx else 0f
        val delta = if (dragDeltaXPx.isFinite()) dragDeltaXPx else 0f
        return (base - delta).coerceIn(0f, maxPanXPx)
    }

    /**
     * Routes vertical touch scroll lines according to active terminal mode flags.
     *
     * Sign convention (natural touch scrolling):
     * - [lines] > 0: finger dragged down -> scroll UP toward earlier content
     *   (WHEEL_UP, Up Arrow, or negative local scrollback delta).
     * - [lines] < 0: finger dragged up -> scroll DOWN toward newer content
     *   (WHEEL_DOWN, Down Arrow, or positive local scrollback delta).
     */
    fun routeVerticalScroll(
        frame: TerminalRenderFrame,
        lines: Int,
        col: Int,
        row: Int
    ): TouchScrollAction {
        if (lines == 0) return TouchScrollAction.None
        val steps = abs(lines).coerceAtMost(MAX_SCROLL_STEPS_PER_TICK)
        val scrollUp = lines > 0
        val clampedCol = col.coerceIn(0, maxOf(0, frame.cols - 1))
        val clampedRow = row.coerceIn(0, maxOf(0, frame.rows - 1))

        if (frame.isMouseTracking) {
            val button = if (scrollUp) MOUSE_BUTTON_WHEEL_UP else MOUSE_BUTTON_WHEEL_DOWN
            return TouchScrollAction.MouseWheel(
                button = button,
                col = clampedCol,
                row = clampedRow,
                steps = steps
            )
        }
        if (frame.isAlternateScreen) {
            val seq = when {
                scrollUp && frame.isAppCursorKeys -> ARROW_UP_APP
                scrollUp -> ARROW_UP_NORMAL
                frame.isAppCursorKeys -> ARROW_DOWN_APP
                else -> ARROW_DOWN_NORMAL
            }
            val out = ByteArray(seq.size * steps)
            for (i in 0 until steps) {
                seq.copyInto(out, destinationOffset = i * seq.size)
            }
            return TouchScrollAction.RawInput(out)
        }
        return TouchScrollAction.LocalScrollback(deltaLines = if (scrollUp) -steps else steps)
    }

    fun routeTap(frame: TerminalRenderFrame, col: Int, row: Int): TouchTapAction {
        if (frame.isMouseTracking) {
            return TouchTapAction.MouseClick(
                col = col.coerceIn(0, maxOf(0, frame.cols - 1)),
                row = row.coerceIn(0, maxOf(0, frame.rows - 1))
            )
        }
        return TouchTapAction.FocusKeyboard
    }

    /**
     * Returns true only while a vertical fling remains on the same connected session,
     * active pane, and terminal scroll mode; any pane switch, disconnect, or TUI mode
     * transition cancels residual fling ticks immediately.
     */
    fun shouldContinueVerticalFling(
        initial: FlingGuardSnapshot,
        current: FlingGuardSnapshot
    ): Boolean = initial.isConnected &&
        current.isConnected &&
        current.activePaneId == initial.activePaneId &&
        current.isMouseTracking == initial.isMouseTracking &&
        current.isAlternateScreen == initial.isAlternateScreen
}
