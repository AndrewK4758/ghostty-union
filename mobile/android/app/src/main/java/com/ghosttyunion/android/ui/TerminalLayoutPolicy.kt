package com.ghosttyunion.android.ui

import com.ghosttyunion.android.storage.MobileUiPreferences
import kotlin.math.ceil

data class TerminalLayoutMetrics(
    val effectiveFontPx: Float,
    val cellWidthPx: Float,
    val cellHeightPx: Float,
    val horizontalPadPx: Float,
    val targetCols: Int,
    val targetRows: Int,
    val contentWidthPx: Float,
    val maxPanXPx: Float,
    val clampedPanXPx: Float
)

/**
 * Pure-Kotlin monospace terminal layout solver.
 *
 * Intentionally scales exclusively by physical display [density] and ignores Android OS
 * `fontScale`, keeping portrait terminal grids crisp and predictable (e.g. 80 columns on
 * portrait phones) while unlocking smooth horizontal pan on pinch-zoom without triggering
 * destructive column-shrinking SIGWINCH refolds.
 */
object TerminalLayoutPolicy {
    const val DEFAULT_CHAR_ASPECT_RATIO = 1200f / 1950f // FiraCode Nerd Font Mono (~0.61538)
    const val DEFAULT_LINE_HEIGHT_RATIO = 1.32f
    const val HORIZONTAL_SAFE_MARGIN_DP = 4f
    const val MIN_ZOOM_FACTOR = 0.75f
    const val MAX_ZOOM_FACTOR = 2.5f
    private const val MIN_COMPUTED_FONT_DP = 4.5f
    private const val MIN_COMPUTED_FONT_PX = 10f
    private const val MAX_COMPUTED_FONT_DP = 28f
    private const val FIT_OVERFLOW_EPSILON_PX = 1.5f

    fun clampZoomFactor(zoom: Float): Float =
        if (!zoom.isFinite()) 1f else zoom.coerceIn(MIN_ZOOM_FACTOR, MAX_ZOOM_FACTOR)

    fun solve(
        viewportWidthPx: Float,
        viewportHeightPx: Float,
        density: Float,
        charAspectRatio: Float = DEFAULT_CHAR_ASPECT_RATIO,
        lineHeightRatio: Float = DEFAULT_LINE_HEIGHT_RATIO,
        fitWidth: Boolean = MobileUiPreferences.DEFAULT_FIT_WIDTH,
        minColumns: Int = MobileUiPreferences.DEFAULT_MIN_COLUMNS,
        fontSizeDp: Float = MobileUiPreferences.DEFAULT_FONT_SIZE_DP,
        zoomFactor: Float = 1f,
        currentPanXPx: Float = 0f
    ): TerminalLayoutMetrics {
        val safeDensity = if (density.isFinite() && density > 0f) density else 1f
        val safeAspect = if (charAspectRatio.isFinite()) {
            charAspectRatio.coerceIn(0.35f, 1.2f)
        } else {
            DEFAULT_CHAR_ASPECT_RATIO
        }
        val safeLineRatio = if (lineHeightRatio.isFinite()) {
            lineHeightRatio.coerceIn(0.9f, 2.2f)
        } else {
            DEFAULT_LINE_HEIGHT_RATIO
        }
        val clampedFontDp = MobileUiPreferences.clampFontSizeDp(fontSizeDp)
        val clampedZoom = clampZoomFactor(zoomFactor)
        val safeMinCols = if (minColumns > 0) minColumns.coerceIn(20, 240) else 0

        val minFontPx = maxOf(MIN_COMPUTED_FONT_DP * safeDensity, MIN_COMPUTED_FONT_PX)
        val maxFontPx = maxOf(minFontPx, MAX_COMPUTED_FONT_DP * safeDensity)
        val baseFontPx = (clampedFontDp * safeDensity).coerceIn(minFontPx, maxFontPx)

        if (!viewportWidthPx.isFinite() || !viewportHeightPx.isFinite() ||
            viewportWidthPx <= 0f || viewportHeightPx <= 0f
        ) {
            val fallbackFontPx = (baseFontPx * clampedZoom).coerceIn(minFontPx, maxFontPx)
            val fallbackCellW = maxOf(4f, fallbackFontPx * safeAspect)
            val fallbackCellH = maxOf(8f, ceil(fallbackFontPx * safeLineRatio))
            val cols = if (safeMinCols > 0) safeMinCols else 80
            return TerminalLayoutMetrics(
                effectiveFontPx = fallbackFontPx,
                cellWidthPx = fallbackCellW,
                cellHeightPx = fallbackCellH,
                horizontalPadPx = HORIZONTAL_SAFE_MARGIN_DP * safeDensity,
                targetCols = cols,
                targetRows = 24,
                contentWidthPx = cols * fallbackCellW,
                maxPanXPx = 0f,
                clampedPanXPx = 0f
            )
        }

        val desiredPadPx = HORIZONTAL_SAFE_MARGIN_DP * safeDensity
        val horizontalPadPx = minOf(desiredPadPx, viewportWidthPx * 0.1f).coerceAtLeast(0f)
        val usableWidthPx = maxOf(1f, viewportWidthPx - 2f * horizontalPadPx)

        val unzoomedFontPx = if (fitWidth && safeMinCols > 0) {
            val fitCellWidthPx = usableWidthPx / safeMinCols.toFloat()
            val fitFontPx = fitCellWidthPx / safeAspect
            minOf(baseFontPx, fitFontPx).coerceIn(minFontPx, maxFontPx)
        } else {
            baseFontPx
        }

        val effectiveFontPx = (unzoomedFontPx * clampedZoom).coerceIn(minFontPx, maxFontPx)
        val cellWidthPx = maxOf(4f, effectiveFontPx * safeAspect)
        val cellHeightPx = maxOf(8f, ceil(effectiveFontPx * safeLineRatio))

        val naturalCols = ((usableWidthPx + 0.01f) / cellWidthPx).toInt()
        val targetCols = (if (safeMinCols > 0) maxOf(naturalCols, safeMinCols) else naturalCols)
            .coerceIn(20, 240)
        val targetRows = (viewportHeightPx / cellHeightPx).toInt().coerceIn(8, 120)

        val contentWidthPx = targetCols * cellWidthPx
        val rawOverflow = contentWidthPx - usableWidthPx
        val maxPanXPx = if (rawOverflow <= FIT_OVERFLOW_EPSILON_PX) 0f else rawOverflow
        val safePan = if (currentPanXPx.isFinite()) currentPanXPx else 0f
        val clampedPanXPx = safePan.coerceIn(0f, maxPanXPx)

        return TerminalLayoutMetrics(
            effectiveFontPx = effectiveFontPx,
            cellWidthPx = cellWidthPx,
            cellHeightPx = cellHeightPx,
            horizontalPadPx = horizontalPadPx,
            targetCols = targetCols,
            targetRows = targetRows,
            contentWidthPx = contentWidthPx,
            maxPanXPx = maxPanXPx,
            clampedPanXPx = clampedPanXPx
        )
    }
}
