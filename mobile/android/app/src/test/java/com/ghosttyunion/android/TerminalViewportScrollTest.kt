package com.ghosttyunion.android

import com.ghosttyunion.android.ui.computeCursorViewportOffsetPx
import com.ghosttyunion.android.ui.computeViewportOffsetPx
import org.junit.Assert.assertEquals
import org.junit.Test

class TerminalViewportScrollTest {

    @Test
    fun imeShrinkScrollsCursorRowIntoViewAboveKeyboard() {
        // 40-row frame at 30px per cell (1200px tall), cursor at row 35 (bottom = 1080px).
        // IME shrinks visible canvas to 600px -> shift by 1080 - 600 = 480px.
        val offset = computeCursorViewportOffsetPx(
            canvasHeightPx = 600f,
            cellHeightPx = 30f,
            frameRows = 40,
            cursorRow = 35,
            cursorVisible = true
        )
        assertEquals(480f, offset, 0.001f)
        // Rendered cursor bottom: (35 + 1) * 30 - 480 = 600 == canvasHeightPx.
        assertEquals(600f, (35 + 1) * 30f - offset, 0.001f)
    }

    @Test
    fun cursorFittingInsideCanvasReturnsZeroOffset() {
        assertEquals(
            0f,
            computeCursorViewportOffsetPx(
                canvasHeightPx = 600f,
                cellHeightPx = 30f,
                frameRows = 40,
                cursorRow = 5,
                cursorVisible = true
            ),
            0.001f
        )
        // Exact bottom-edge fit: (19 + 1) * 30 = 600 == canvasHeightPx -> 0f.
        assertEquals(
            0f,
            computeCursorViewportOffsetPx(
                canvasHeightPx = 600f,
                cellHeightPx = 30f,
                frameRows = 40,
                cursorRow = 19,
                cursorVisible = true
            ),
            0.001f
        )
    }

    @Test
    fun hiddenCursorReturnsZeroOffset() {
        assertEquals(
            0f,
            computeCursorViewportOffsetPx(
                canvasHeightPx = 400f,
                cellHeightPx = 30f,
                frameRows = 40,
                cursorRow = 39,
                cursorVisible = false
            ),
            0.001f
        )
    }

    @Test
    fun invalidOrZeroDimensionsReturnZeroOffset() {
        assertEquals(0f, computeCursorViewportOffsetPx(0f, 30f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(-100f, 30f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(Float.NaN, 30f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(Float.POSITIVE_INFINITY, 30f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(400f, 0f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(400f, -12f, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(400f, Float.NaN, 24, 20, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(400f, 30f, 0, 0, true), 0.001f)
        assertEquals(0f, computeCursorViewportOffsetPx(400f, 30f, 24, -1, true), 0.001f)
    }

    @Test
    fun hiddenCursorPinsBottomPromptWhenImeShrunk() {
        // agy hides hardware cursor (cursorVisible=false) and renders prompt at row 38 of 40.
        // When IME shrinks canvas from full height to 600px (30px cells), scroll so row 38 sits at bottom.
        val offset = computeViewportOffsetPx(
            canvasHeightPx = 600f,
            cellHeightPx = 30f,
            frameRows = 40,
            cursorRow = 0,
            cursorVisible = false,
            lastContentRow = 38,
            pinBottomWhenHiddenCursor = true
        )
        assertEquals(570f, offset, 0.001f)
        // Without IME shrink, keep viewport at top (0f).
        assertEquals(
            0f,
            computeViewportOffsetPx(
                canvasHeightPx = 600f,
                cellHeightPx = 30f,
                frameRows = 40,
                cursorRow = 0,
                cursorVisible = false,
                lastContentRow = 38,
                pinBottomWhenHiddenCursor = false
            ),
            0.001f
        )
        // Sparse screen whose content fits above keyboard stays at 0f even when IME is open.
        assertEquals(
            0f,
            computeViewportOffsetPx(
                canvasHeightPx = 600f,
                cellHeightPx = 30f,
                frameRows = 40,
                cursorRow = 0,
                cursorVisible = false,
                lastContentRow = 10,
                pinBottomWhenHiddenCursor = true
            ),
            0.001f
        )
    }

    @Test
    fun outOfBoundsLargeCursorRowClampsToFrameBottom() {
        // 24 rows * 20px = 480px total frame height, canvas = 300px -> max offset = 180px.
        val clamped = computeCursorViewportOffsetPx(
            canvasHeightPx = 300f,
            cellHeightPx = 20f,
            frameRows = 24,
            cursorRow = 500,
            cursorVisible = true
        )
        assertEquals(180f, clamped, 0.001f)

        // When whole frame already fits in canvas (24 * 20 = 480 <= 600), large cursorRow still clamps to 0f.
        val fits = computeCursorViewportOffsetPx(
            canvasHeightPx = 600f,
            cellHeightPx = 20f,
            frameRows = 24,
            cursorRow = 500,
            cursorVisible = true
        )
        assertEquals(0f, fits, 0.001f)
    }
}
