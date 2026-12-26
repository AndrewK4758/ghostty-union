package com.ghosttyunion.android

import com.ghosttyunion.android.ui.TerminalLayoutPolicy
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class TerminalLayoutPolicyTest {

    @Test
    fun portrait1080x2400IgnoresAndroidFontScaleAndFitsExact80Columns() {
        // Android fontScale=1.3f is intentionally NOT an input to TerminalLayoutPolicy.
        val metrics = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            charAspectRatio = TerminalLayoutPolicy.DEFAULT_CHAR_ASPECT_RATIO,
            lineHeightRatio = TerminalLayoutPolicy.DEFAULT_LINE_HEIGHT_RATIO,
            fitWidth = true,
            minColumns = 80,
            fontSizeDp = 11f,
            zoomFactor = 1f
        )

        assertEquals(80, metrics.targetCols)
        assertEquals(0f, metrics.maxPanXPx, 0.001f)
        assertEquals(0f, metrics.clampedPanXPx, 0.001f)
        val usableWidth = 1080f - 2f * metrics.horizontalPadPx
        assertTrue(
            "80 columns (${metrics.contentWidthPx}px) must fit usableWidth ($usableWidth px)",
            metrics.contentWidthPx <= usableWidth + 1.5f
        )
        assertTrue(metrics.targetRows >= 40)
        // Confirm font size stayed crisp (~21.5px at 2.75x density, ~7.8dp).
        assertTrue(metrics.effectiveFontPx in 18f..24f)
    }

    @Test
    fun portrait900x2000And100Or120MinColumnsFitCleanly() {
        val m900 = TerminalLayoutPolicy.solve(
            viewportWidthPx = 900f,
            viewportHeightPx = 2000f,
            density = 2.25f,
            fitWidth = true,
            minColumns = 80,
            fontSizeDp = 11f,
            zoomFactor = 1f
        )
        assertEquals(80, m900.targetCols)
        assertEquals(0f, m900.maxPanXPx, 0.001f)

        val m100 = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            fitWidth = true,
            minColumns = 100,
            fontSizeDp = 11f,
            zoomFactor = 1f
        )
        assertEquals(100, m100.targetCols)
        assertEquals(0f, m100.maxPanXPx, 0.001f)

        val m120 = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            fitWidth = true,
            minColumns = 120,
            fontSizeDp = 11f,
            zoomFactor = 1f
        )
        assertEquals(120, m120.targetCols)
        assertEquals(0f, m120.maxPanXPx, 0.001f)
    }

    @Test
    fun zoomInUnlocksHorizontalPanWhileKeepingTargetColsAtLeastMinColumns() {
        val zoomed = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            fitWidth = true,
            minColumns = 80,
            fontSizeDp = 11f,
            zoomFactor = 1.6f,
            currentPanXPx = 5000f
        )

        assertTrue("targetCols must not shrink below minColumns on zoom-in", zoomed.targetCols >= 80)
        assertEquals(80, zoomed.targetCols)
        assertTrue("zooming in must unlock horizontal pan", zoomed.maxPanXPx > 100f)
        assertEquals(zoomed.maxPanXPx, zoomed.clampedPanXPx, 0.001f)
    }

    @Test
    fun landscapeUsesFontSizeDpToExpandColumnsBeyondMinColumns() {
        val landscape = TerminalLayoutPolicy.solve(
            viewportWidthPx = 2400f,
            viewportHeightPx = 1080f,
            density = 2.75f,
            fitWidth = true,
            minColumns = 80,
            fontSizeDp = 11f,
            zoomFactor = 1f
        )

        assertTrue("landscape should naturally exceed 80 cols", landscape.targetCols > 100)
        assertEquals(0f, landscape.maxPanXPx, 0.001f)
        assertEquals(11f * 2.75f, landscape.effectiveFontPx, 0.05f)
    }

    @Test
    fun fitWidthFalseHonorsFontSizeDpAndMinColumns() {
        val withMin = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            fitWidth = false,
            minColumns = 80,
            fontSizeDp = 14f,
            zoomFactor = 1f
        )
        assertEquals(14f * 2.75f, withMin.effectiveFontPx, 0.05f)
        assertEquals(80, withMin.targetCols)
        assertTrue("fixed 14dp with 80 minCols overflows horizontally", withMin.maxPanXPx > 300f)

        val autoCols = TerminalLayoutPolicy.solve(
            viewportWidthPx = 1080f,
            viewportHeightPx = 2400f,
            density = 2.75f,
            fitWidth = false,
            minColumns = 0,
            fontSizeDp = 14f,
            zoomFactor = 1f
        )
        assertEquals(14f * 2.75f, autoCols.effectiveFontPx, 0.05f)
        assertTrue("auto minColumns computes natural viewport cols", autoCols.targetCols in 35..55)
        assertEquals(0f, autoCols.maxPanXPx, 0.001f)
    }

    @Test
    fun invalidDimensionsAndOutOfRangeZoomFailSafe() {
        val zero = TerminalLayoutPolicy.solve(
            viewportWidthPx = 0f,
            viewportHeightPx = -10f,
            density = Float.NaN,
            fitWidth = true,
            minColumns = 80,
            fontSizeDp = Float.POSITIVE_INFINITY,
            zoomFactor = Float.NaN
        )
        assertEquals(80, zero.targetCols)
        assertEquals(24, zero.targetRows)
        assertEquals(0f, zero.maxPanXPx, 0.001f)
        assertEquals(TerminalLayoutPolicy.MIN_ZOOM_FACTOR, TerminalLayoutPolicy.clampZoomFactor(0.1f), 0.001f)
        assertEquals(TerminalLayoutPolicy.MAX_ZOOM_FACTOR, TerminalLayoutPolicy.clampZoomFactor(9f), 0.001f)
    }
}
