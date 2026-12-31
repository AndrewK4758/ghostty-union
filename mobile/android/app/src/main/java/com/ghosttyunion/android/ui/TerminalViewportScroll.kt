package com.ghosttyunion.android.ui

import com.ghosttyunion.android.model.TerminalRenderFrame

/**
 * Computes the vertical pixel shift needed to keep the terminal cursor row
 * visible above the soft keyboard from the first IME frame before remote PTY
 * resize finishes. Returns 0f when the cursor already fits or inputs are invalid.
 */
fun computeCursorViewportOffsetPx(
    canvasHeightPx: Float,
    cellHeightPx: Float,
    frameRows: Int,
    cursorRow: Int,
    cursorVisible: Boolean
): Float {
    if (!cursorVisible) return 0f
    if (!canvasHeightPx.isFinite() || !cellHeightPx.isFinite()) return 0f
    if (canvasHeightPx <= 0f || cellHeightPx <= 0f || frameRows <= 0 || cursorRow < 0) return 0f

    val effectiveRow = minOf(cursorRow, frameRows - 1)
    val cursorBottomPx = (effectiveRow + 1) * cellHeightPx
    if (cursorBottomPx <= canvasHeightPx) return 0f

    val maxFrameOffsetPx = maxOf(0f, frameRows * cellHeightPx - canvasHeightPx)
    return minOf(cursorBottomPx - canvasHeightPx, maxFrameOffsetPx).coerceAtLeast(0f)
}

/**
 * Viewport offset helper that preserves [computeCursorViewportOffsetPx] when the
 * hardware cursor is visible and also keeps bottom-aligned TUI prompts (such as
 * CLIs that hide the hardware cursor) visible above an open soft keyboard.
 */
fun computeViewportOffsetPx(
    canvasHeightPx: Float,
    cellHeightPx: Float,
    frameRows: Int,
    cursorRow: Int,
    cursorVisible: Boolean,
    lastContentRow: Int,
    pinBottomWhenHiddenCursor: Boolean,
    pinBottomToContent: Boolean = false
): Float {
    if (pinBottomToContent && lastContentRow >= 0) {
        val bottomRow = if (cursorVisible && cursorRow >= 0) {
            maxOf(cursorRow, lastContentRow)
        } else {
            lastContentRow
        }
        val bottomOffset = computeCursorViewportOffsetPx(
            canvasHeightPx = canvasHeightPx,
            cellHeightPx = cellHeightPx,
            frameRows = frameRows,
            cursorRow = bottomRow,
            cursorVisible = true
        )
        if (cursorVisible && cursorRow >= 0 && cursorRow * cellHeightPx < bottomOffset) {
            return computeCursorViewportOffsetPx(
                canvasHeightPx = canvasHeightPx,
                cellHeightPx = cellHeightPx,
                frameRows = frameRows,
                cursorRow = cursorRow,
                cursorVisible = true
            )
        }
        return bottomOffset
    }
    if (cursorVisible) {
        return computeCursorViewportOffsetPx(
            canvasHeightPx = canvasHeightPx,
            cellHeightPx = cellHeightPx,
            frameRows = frameRows,
            cursorRow = cursorRow,
            cursorVisible = true
        )
    }
    if (!pinBottomWhenHiddenCursor || lastContentRow < 0) return 0f
    return computeCursorViewportOffsetPx(
        canvasHeightPx = canvasHeightPx,
        cellHeightPx = cellHeightPx,
        frameRows = frameRows,
        cursorRow = maxOf(cursorRow, lastContentRow),
        cursorVisible = true
    )
}

fun stablePtyCanvasHeightPx(currentHeightPx: Int, maxHeightForWidthPx: Int): Int =
    maxOf(currentHeightPx, maxHeightForWidthPx).coerceAtLeast(0)

fun isCanvasImeShrunk(currentHeightPx: Int, maxHeightForWidthPx: Int): Boolean =
    currentHeightPx > 0 && maxHeightForWidthPx > 0 &&
        currentHeightPx < (maxHeightForWidthPx * 0.85f).toInt()

fun lastRenderedContentRow(frame: TerminalRenderFrame): Int =
    frame.cells.maxOfOrNull { it.row } ?: -1
