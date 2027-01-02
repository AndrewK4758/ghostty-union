package com.ghosttyunion.android.ui

import android.graphics.Paint
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.storage.TerminalDisplaySettings
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.roundToInt

@Composable
fun TerminalCanvas(
    frame: TerminalRenderFrame,
    displaySettings: TerminalDisplaySettings = TerminalDisplaySettings(),
    zoomFactor: Float = 1f,
    isConnected: Boolean,
    hasPanes: Boolean = true,
    activePaneId: String?,
    onZoomFactorChange: (Float) -> Unit = {},
    onFontSizeDpChange: (Float) -> Unit = {},
    onScrollDelta: (Int) -> Unit,
    onSendMouseEvent: (action: Int, button: Int, col: Int, row: Int, mods: Int) -> Unit = { _, _, _, _, _ -> },
    onSendRawInput: (ByteArray) -> Unit = {},
    onViewportDimensionsMeasured: (cols: Int, rows: Int) -> Unit = { _, _ -> },
    onDebouncedGridResize: (cols: Int, rows: Int) -> Unit,
    onTapCanvas: () -> Unit = {},
    onDetectFileLink: (String?) -> Unit = {},
    onScrollToBottom: () -> Unit = {},
    onCopySelection: (String) -> Unit = {},
    modifier: Modifier = Modifier
) {
    val density = LocalDensity.current
    val context = LocalContext.current
    val coroutineScope = rememberCoroutineScope()
    val typefaces = remember(context) { TerminalTypeface.load(context) }

    var canvasSize by remember { mutableStateOf(IntSize.Zero) }
    var previousCanvasHeight by remember { mutableIntStateOf(0) }
    var previousCanvasWidth by remember { mutableIntStateOf(0) }
    var maxCanvasHeightForWidth by remember { mutableIntStateOf(0) }
    var lastCanvasWidth by remember { mutableIntStateOf(0) }
    var panXPx by remember { mutableFloatStateOf(0f) }
    var flingJob by remember { mutableStateOf<Job?>(null) }
    var activeSelection by remember { mutableStateOf<TerminalSelection?>(null) }
    var copiedBannerVisible by remember { mutableStateOf(false) }

    LaunchedEffect(activePaneId) {
        activeSelection = null
    }
    LaunchedEffect(copiedBannerVisible) {
        if (copiedBannerVisible) {
            delay(1400L)
            copiedBannerVisible = false
        }
    }

    DisposableEffect(Unit) {
        onDispose { flingJob?.cancel() }
    }

    val (charAspectRatio, lineHeightRatio) = remember(typefaces) {
        val refPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = typefaces.regular
            textSize = 100f
            isSubpixelText = true
        }
        val measuredAspect = refPaint.measureText("W") / 100f
        val fm = refPaint.fontMetrics
        val measuredLine = (fm.descent - fm.ascent + fm.leading) / 100f
        val aspect = if (measuredAspect.isFinite() && measuredAspect > 0.3f) {
            measuredAspect
        } else {
            TerminalLayoutPolicy.DEFAULT_CHAR_ASPECT_RATIO
        }
        val line = if (measuredLine.isFinite() && measuredLine > 0.8f) {
            measuredLine
        } else {
            TerminalLayoutPolicy.DEFAULT_LINE_HEIGHT_RATIO
        }
        aspect to line
    }

    // Scale strictly by physical display density — intentionally ignore Android OS fontScale.
    val layout = remember(
        canvasSize,
        density.density,
        charAspectRatio,
        lineHeightRatio,
        displaySettings,
        zoomFactor
    ) {
        TerminalLayoutPolicy.solve(
            viewportWidthPx = canvasSize.width.toFloat(),
            viewportHeightPx = canvasSize.height.toFloat(),
            density = density.density,
            charAspectRatio = charAspectRatio,
            lineHeightRatio = lineHeightRatio,
            fitWidth = displaySettings.fitWidth,
            minColumns = displaySettings.minColumns,
            fontSizeDp = displaySettings.fontSizeDp,
            zoomFactor = zoomFactor
        )
    }

    val drawPaint = remember(
        layout.effectiveFontPx,
        layout.targetCols,
        layout.horizontalPadPx,
        canvasSize.width,
        displaySettings.fitWidth,
        zoomFactor,
        typefaces
    ) {
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = typefaces.regular
            textSize = layout.effectiveFontPx
            isSubpixelText = true
        }
        val usableW = maxOf(1f, canvasSize.width.toFloat() - 2f * layout.horizontalPadPx)
        val measuredW = p.measureText("W")
        if (displaySettings.fitWidth && zoomFactor <= 1f && canvasSize.width > 0 &&
            measuredW > 0f && measuredW * layout.targetCols > usableW
        ) {
            p.textSize = layout.effectiveFontPx * (usableW / (measuredW * layout.targetCols))
        }
        p
    }
    val cellWidthPx = remember(drawPaint) { maxOf(4f, drawPaint.measureText("W")) }
    val fontMetrics = remember(drawPaint) { drawPaint.fontMetrics }
    val cellHeightPx = remember(fontMetrics) {
        maxOf(8f, ceil(fontMetrics.descent - fontMetrics.ascent + fontMetrics.leading))
    }
    val baselineOffsetPx = remember(fontMetrics) { -fontMetrics.ascent }

    val usableWidthPx = maxOf(1f, canvasSize.width.toFloat() - 2f * layout.horizontalPadPx)
    val contentWidthPx = maxOf(layout.targetCols, frame.cols) * cellWidthPx
    val maxPanXPx = remember(contentWidthPx, usableWidthPx) {
        val raw = contentWidthPx - usableWidthPx
        if (raw <= 1.5f) 0f else raw
    }
    val clampedPanX = panXPx.coerceIn(0f, maxPanXPx)
    if (clampedPanX != panXPx) {
        SideEffect { panXPx = clampedPanX }
    }

    val stableHeightPx = stablePtyCanvasHeightPx(canvasSize.height, maxCanvasHeightForWidth)
    val ptyLayout = remember(
        canvasSize.width,
        stableHeightPx,
        density.density,
        charAspectRatio,
        lineHeightRatio,
        displaySettings
    ) {
        TerminalLayoutPolicy.solve(
            viewportWidthPx = canvasSize.width.toFloat(),
            viewportHeightPx = stableHeightPx.toFloat(),
            density = density.density,
            charAspectRatio = charAspectRatio,
            lineHeightRatio = lineHeightRatio,
            fitWidth = displaySettings.fitWidth,
            minColumns = displaySettings.minColumns,
            fontSizeDp = displaySettings.fontSizeDp,
            zoomFactor = 1f
        )
    }

    val lastContentRow = remember(frame.cells) { lastRenderedContentRow(frame) }
    val viewportOffsetY = computeViewportOffsetPx(
        canvasHeightPx = canvasSize.height.toFloat(),
        cellHeightPx = cellHeightPx,
        frameRows = frame.rows,
        cursorRow = frame.cursorY,
        cursorVisible = frame.cursorVisible,
        lastContentRow = lastContentRow,
        pinBottomWhenHiddenCursor = true,
        pinBottomToContent = true
    )

    var lastMeasuredCols by remember { mutableIntStateOf(0) }
    var lastMeasuredRows by remember { mutableIntStateOf(0) }
    SideEffect {
        if (canvasSize.width > 0 && stableHeightPx > 0 &&
            (ptyLayout.targetCols != lastMeasuredCols || ptyLayout.targetRows != lastMeasuredRows)
        ) {
            lastMeasuredCols = ptyLayout.targetCols
            lastMeasuredRows = ptyLayout.targetRows
            onViewportDimensionsMeasured(ptyLayout.targetCols, ptyLayout.targetRows)
        }
    }

    var lastEmittedCols by remember { mutableIntStateOf(0) }
    var lastEmittedRows by remember { mutableIntStateOf(0) }
    LaunchedEffect(isConnected, activePaneId) {
        flingJob?.cancel()
        flingJob = null
        lastEmittedCols = 0
        lastEmittedRows = 0
    }
    LaunchedEffect(ptyLayout.targetCols, ptyLayout.targetRows, isConnected, hasPanes, activePaneId) {
        if (!isConnected || !hasPanes || activePaneId == null ||
            canvasSize.width == 0 || stableHeightPx == 0
        ) {
            return@LaunchedEffect
        }
        delay(120L)
        if (ptyLayout.targetCols != lastEmittedCols || ptyLayout.targetRows != lastEmittedRows) {
            lastEmittedCols = ptyLayout.targetCols
            lastEmittedRows = ptyLayout.targetRows
            onDebouncedGridResize(ptyLayout.targetCols, ptyLayout.targetRows)
        }
    }

    val latestFrame by rememberUpdatedState(frame)
    val latestDisplaySettings by rememberUpdatedState(displaySettings)
    val latestZoomFactor by rememberUpdatedState(zoomFactor)
    val latestCellWidthPx by rememberUpdatedState(cellWidthPx)
    val latestCellHeightPx by rememberUpdatedState(cellHeightPx)
    val latestHorizontalPadPx by rememberUpdatedState(layout.horizontalPadPx)
    val latestMaxPanXPx by rememberUpdatedState(maxPanXPx)
    val latestViewportOffsetY by rememberUpdatedState(viewportOffsetY)
    val latestIsConnected by rememberUpdatedState(isConnected)
    val latestActivePaneId by rememberUpdatedState(activePaneId)
    val latestOnZoomFactorChange by rememberUpdatedState(onZoomFactorChange)
    val latestOnFontSizeDpChange by rememberUpdatedState(onFontSizeDpChange)
    val latestOnScrollDelta by rememberUpdatedState(onScrollDelta)
    val latestOnSendMouseEvent by rememberUpdatedState(onSendMouseEvent)
    val latestOnSendRawInput by rememberUpdatedState(onSendRawInput)
    val latestOnTapCanvas by rememberUpdatedState(onTapCanvas)
    val latestOnDetectFileLink by rememberUpdatedState(onDetectFileLink)
    val latestOnScrollToBottom by rememberUpdatedState(onScrollToBottom)

    val gestureState = remember(coroutineScope) {
        TerminalGestureState(
            scope = coroutineScope,
            frame = { latestFrame },
            isConnected = { latestIsConnected },
            activePaneId = { latestActivePaneId },
            displaySettings = { latestDisplaySettings },
            zoomFactor = { latestZoomFactor },
            cellWidthPx = { latestCellWidthPx },
            cellHeightPx = { latestCellHeightPx },
            horizontalPadPx = { latestHorizontalPadPx },
            maxPanXPx = { latestMaxPanXPx },
            viewportOffsetYPx = { latestViewportOffsetY },
            getPanXPx = { panXPx },
            setPanXPx = { panXPx = it },
            onZoomFactorChange = { latestOnZoomFactorChange(it) },
            onFontSizeDpChange = { latestOnFontSizeDpChange(it) },
            onScrollDelta = { latestOnScrollDelta(it) },
            onSendMouseEvent = { a, b, c, r, m -> latestOnSendMouseEvent(a, b, c, r, m) },
            onSendRawInput = { latestOnSendRawInput(it) },
            onTapCanvas = { latestOnTapCanvas() },
            onDetectFileLink = { latestOnDetectFileLink(it) },
            onScrollToBottom = { latestOnScrollToBottom() },
            getSelection = { activeSelection },
            setSelection = { activeSelection = it },
            getFlingJob = { flingJob },
            setFlingJob = { flingJob = it }
        )
    }

    Box(modifier = modifier.fillMaxSize()) {
        Canvas(
            modifier = Modifier
                .fillMaxSize()
                .clipToBounds()
                .onSizeChanged { nextSize ->
                    val prevHeight = previousCanvasHeight
                    val prevWidth = previousCanvasWidth
                    if (nextSize.width != lastCanvasWidth) {
                        lastCanvasWidth = nextSize.width
                        maxCanvasHeightForWidth = nextSize.height
                    } else if (nextSize.height > maxCanvasHeightForWidth) {
                        maxCanvasHeightForWidth = nextSize.height
                    }
                    if (nextSize.height > 0) previousCanvasHeight = nextSize.height
                    if (nextSize.width > 0) previousCanvasWidth = nextSize.width
                    canvasSize = nextSize
                    if (prevHeight > 0 && nextSize.height > 0 && nextSize.width > 0 &&
                        (nextSize.height != prevHeight || nextSize.width != prevWidth) && latestIsConnected
                    ) {
                        latestOnScrollToBottom()
                    }
                }
                .terminalTouchInput(gestureState)
        ) {
            drawRect(color = Color(frame.defaultBgArgb))
            val xOrigin = layout.horizontalPadPx - clampedPanX

            // Pass 1: pixel-snapped cell backgrounds so Powerline segments join seamlessly.
            for (cell in frame.cells) {
                if (cell.bgArgb == frame.defaultBgArgb) continue
                val x = xOrigin + cell.col * cellWidthPx
                val y = cell.row * cellHeightPx - viewportOffsetY
                val w = cellWidthPx * cell.spanCols
                if (y + cellHeightPx < 0f || y > size.height || x + w < 0f || x > size.width) continue
                val left = floor(x)
                val top = floor(y)
                val right = ceil(x + w)
                val bottom = ceil(y + cellHeightPx)
                drawRect(
                    color = Color(cell.bgArgb),
                    topLeft = Offset(left, top),
                    size = Size(right - left, bottom - top)
                )
            }

            // Pass 2: glyphs and decorations so Powerline arrows never get clipped by adjacent cells.
            for (cell in frame.cells) {
                val x = xOrigin + cell.col * cellWidthPx
                val y = cell.row * cellHeightPx - viewportOffsetY
                val w = cellWidthPx * cell.spanCols
                if (y + cellHeightPx < 0f || y > size.height || x + w < 0f || x > size.width) continue

                if (cell.text.isNotEmpty()) {
                    drawPaint.typeface = if (cell.isBold) typefaces.bold else typefaces.regular
                    drawPaint.color = cell.fgArgb
                    drawPaint.alpha = if (cell.isFaint) 160 else 255
                    drawPaint.isFakeBoldText = cell.isBold && !typefaces.hasNativeBold
                    drawPaint.textSkewX = if (cell.isItalic) -0.25f else 0f
                    drawPaint.isUnderlineText = cell.isUnderline
                    drawPaint.isStrikeThruText = cell.isStrikethrough
                    drawContext.canvas.nativeCanvas.drawText(
                        cell.text,
                        x,
                        y + baselineOffsetPx,
                        drawPaint
                    )
                } else if (cell.isUnderline || cell.isStrikethrough) {
                    val lineY = if (cell.isUnderline) y + cellHeightPx - 2f else y + cellHeightPx / 2f
                    drawLine(
                        color = Color(cell.fgArgb),
                        start = Offset(x, lineY),
                        end = Offset(x + w, lineY),
                        strokeWidth = 2f
                    )
                }
            }

            if (frame.cursorVisible) {
                val cx = xOrigin + frame.cursorX * cellWidthPx
                val cy = frame.cursorY * cellHeightPx - viewportOffsetY
                if (cy + cellHeightPx >= 0f && cy <= size.height && cx + cellWidthPx >= 0f && cx <= size.width) {
                    val cursorColor = Color(frame.cursorArgb).copy(alpha = 0.72f)
                    when (frame.cursorStyle) {
                        1 -> drawRect(cursorColor, Offset(cx, cy), Size(maxOf(2f, cellWidthPx * 0.18f), cellHeightPx))
                        2 -> drawRect(cursorColor, Offset(cx, cy + cellHeightPx - 3f), Size(cellWidthPx, 3f))
                        else -> drawRect(cursorColor, Offset(cx, cy), Size(cellWidthPx, cellHeightPx))
                    }
                }
            }

            val sel = activeSelection
            if (sel != null) {
                val s = sel.start
                val e = sel.end
                val selColor = Color(0x66F5A97F)
                val minRow = s.row.coerceIn(0, maxOf(0, frame.rows - 1))
                val maxRow = e.row.coerceIn(0, maxOf(0, frame.rows - 1))
                for (r in minRow..maxRow) {
                    val y = r * cellHeightPx - viewportOffsetY
                    if (y + cellHeightPx < 0f || y > size.height) continue
                    val colStart = if (r == s.row) s.col.coerceIn(0, maxOf(0, frame.cols - 1)) else 0
                    val colEnd = if (r == e.row) e.col.coerceIn(0, maxOf(0, frame.cols - 1)) else maxOf(0, frame.cols - 1)
                    if (colEnd >= colStart) {
                        val x = xOrigin + colStart * cellWidthPx
                        val w = (colEnd - colStart + 1) * cellWidthPx
                        drawRect(color = selColor, topLeft = Offset(x, y), size = Size(w, cellHeightPx))
                    }
                }
            }
        }

        val currentSel = activeSelection
        if (currentSel != null) {
            Surface(
                color = Color(0xEE1A1E27),
                shape = RoundedCornerShape(16.dp),
                border = BorderStroke(1.dp, SolarAccent),
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 8.dp)
            ) {
                Row(
                    horizontalArrangement = Arrangement.spacedBy(2.dp),
                    modifier = Modifier.padding(horizontal = 6.dp, vertical = 4.dp)
                ) {
                    Text(
                        text = "Copy",
                        color = SolarAccent,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold,
                        modifier = Modifier
                            .clickable {
                                val text = TerminalTextExtractor.extractSelectedText(frame, currentSel)
                                if (text.isNotEmpty()) {
                                    onCopySelection(text)
                                    copiedBannerVisible = true
                                }
                                activeSelection = null
                            }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                    Text(
                        text = "Line",
                        color = Color(0xFFE6E9EF),
                        fontSize = 12.sp,
                        modifier = Modifier
                            .clickable {
                                activeSelection = TerminalTextExtractor.selectLineAt(frame, currentSel.start.row)
                            }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                    Text(
                        text = "All",
                        color = Color(0xFFE6E9EF),
                        fontSize = 12.sp,
                        modifier = Modifier
                            .clickable {
                                activeSelection = TerminalTextExtractor.selectAll(frame)
                            }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                    Text(
                        text = "Clear",
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp,
                        modifier = Modifier
                            .clickable { activeSelection = null }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                }
            }
        } else if (copiedBannerVisible) {
            Surface(
                color = Color(0xEE1B3326),
                shape = RoundedCornerShape(14.dp),
                border = BorderStroke(1.dp, Color(0xFF4ADE80)),
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .padding(top = 8.dp)
            ) {
                Text(
                    text = "Copied",
                    color = Color(0xFF4ADE80),
                    fontSize = 12.sp,
                    fontWeight = FontWeight.SemiBold,
                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 5.dp)
                )
            }
        }

        if (zoomFactor > 1.01f) {
            Surface(
                color = Color(0xE01A1E27),
                shape = RoundedCornerShape(14.dp),
                border = BorderStroke(1.dp, Color(0xFF343E52)),
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .padding(end = 10.dp, top = 8.dp)
                    .clickable {
                        panXPx = 0f
                        onZoomFactorChange(1f)
                    }
            ) {
                Text(
                    text = "${(zoomFactor * 100f).roundToInt()}% · Reset",
                    color = SolarAccent,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp)
                )
            }
        }

        if (frame.isViewportScrolledUp) {
            Surface(
                color = Color(0xE01A1E27),
                shape = RoundedCornerShape(16.dp),
                border = BorderStroke(1.dp, Color(0xFF343E52)),
                modifier = Modifier
                    .align(Alignment.BottomEnd)
                    .padding(end = 12.dp, bottom = 10.dp)
                    .clickable(onClick = onScrollToBottom)
            ) {
                Text(
                    text = "↓ Bottom",
                    color = SolarAccent,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.SemiBold,
                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp)
                )
            }
        }
    }
}
