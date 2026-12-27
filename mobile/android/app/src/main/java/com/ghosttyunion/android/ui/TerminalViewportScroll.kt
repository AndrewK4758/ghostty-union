package com.ghosttyunion.android.ui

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
