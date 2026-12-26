package com.ghosttyunion.android.ui

import android.graphics.Paint
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectTransformGestures
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntSize
import com.ghosttyunion.android.input.TerminalKeyEncoder
import com.ghosttyunion.android.model.TerminalRenderFrame
import kotlinx.coroutines.delay
import kotlin.math.ceil

@Composable
fun TerminalCanvas(
    frame: TerminalRenderFrame,
    fontSizeSp: Float,
    isConnected: Boolean,
    activePaneId: String?,
    onFontSizeChange: (Float) -> Unit,
    onScrollDelta: (Int) -> Unit,
    onDebouncedGridResize: (cols: Int, rows: Int) -> Unit,
    onTapCanvas: () -> Unit = {},
    onScrollToBottom: () -> Unit = {},
    modifier: Modifier = Modifier
) {
    val density = LocalDensity.current
    val context = LocalContext.current
    val typefaces = remember(context) { TerminalTypeface.load(context) }
    var canvasSize by remember { mutableStateOf(IntSize.Zero) }
    var previousCanvasHeight by remember { mutableIntStateOf(0) }
    var scrollRemainderPx by remember { mutableFloatStateOf(0f) }
    val latestOnTapCanvas by rememberUpdatedState(onTapCanvas)
    val latestOnScrollToBottom by rememberUpdatedState(onScrollToBottom)
    val latestIsConnected by rememberUpdatedState(isConnected)

    val fontPx = with(density) { fontSizeSp * fontScale * this.density }
    val basePaint = remember(fontPx, typefaces) {
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = typefaces.regular
            textSize = fontPx
        }
    }
    val cellWidthPx = remember(basePaint) {
        maxOf(4f, basePaint.measureText("W"))
    }
    val fontMetrics = remember(basePaint) { basePaint.fontMetrics }
    val cellHeightPx = remember(fontMetrics) {
        maxOf(8f, ceil(fontMetrics.descent - fontMetrics.ascent + fontMetrics.leading))
    }
    val baselineOffsetPx = remember(fontMetrics) { -fontMetrics.ascent }

    val (targetCols, targetRows) = remember(canvasSize, cellWidthPx, cellHeightPx) {
        TerminalKeyEncoder.computeGridDimensions(
            viewportWidthPx = canvasSize.width.toFloat(),
            viewportHeightPx = canvasSize.height.toFloat(),
            cellWidthPx = cellWidthPx,
            cellHeightPx = cellHeightPx
        )
    }

    var lastEmittedCols by remember { mutableIntStateOf(0) }
    var lastEmittedRows by remember { mutableIntStateOf(0) }
    LaunchedEffect(isConnected, activePaneId) {
        lastEmittedCols = 0
        lastEmittedRows = 0
    }
    LaunchedEffect(targetCols, targetRows, isConnected, activePaneId) {
        if (!isConnected || activePaneId == null || canvasSize.width == 0 || canvasSize.height == 0) {
            return@LaunchedEffect
        }
        delay(120L)
        if (targetCols != lastEmittedCols || targetRows != lastEmittedRows) {
            lastEmittedCols = targetCols
            lastEmittedRows = targetRows
            onDebouncedGridResize(targetCols, targetRows)
        }
    }

    val drawPaint = remember(fontPx, typefaces) {
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            typeface = typefaces.regular
            textSize = fontPx
        }
    }

    Canvas(
        modifier = modifier
            .fillMaxSize()
            .clipToBounds()
            .onSizeChanged { nextSize ->
                val prevHeight = previousCanvasHeight
                if (nextSize.height > 0) {
                    previousCanvasHeight = nextSize.height
                }
                canvasSize = nextSize
                if (prevHeight > 0 && nextSize.height in 1 until prevHeight && latestIsConnected) {
                    latestOnScrollToBottom()
                }
            }
            .pointerInput(Unit) {
                detectTapGestures(
                    onTap = {
                        latestOnScrollToBottom()
                        latestOnTapCanvas()
                    }
                )
            }
            .pointerInput(cellHeightPx, fontSizeSp) {
                detectTransformGestures { _, pan, zoom, _ ->
                    if (zoom != 1f) {
                        val next = TerminalKeyEncoder.clampFontSizeSp(fontSizeSp * zoom)
                        if (next != fontSizeSp) onFontSizeChange(next)
                    } else if (pan.y != 0f) {
                        scrollRemainderPx += pan.y
                        val lines = (scrollRemainderPx / cellHeightPx).toInt()
                        if (lines != 0) {
                            scrollRemainderPx -= lines * cellHeightPx
                            // Dragging finger down scrolls back (negative delta) into scrollback history.
                            onScrollDelta(-lines)
                        }
                    }
                }
            }
    ) {
        val viewportOffsetY = computeCursorViewportOffsetPx(
            canvasHeightPx = size.height,
            cellHeightPx = cellHeightPx,
            frameRows = frame.rows,
            cursorRow = frame.cursorY,
            cursorVisible = frame.cursorVisible
        )
        drawRect(color = Color(frame.defaultBgArgb))

        for (cell in frame.cells) {
            val x = cell.col * cellWidthPx
            val y = cell.row * cellHeightPx - viewportOffsetY
            if (y + cellHeightPx < 0f || y > size.height || x > size.width) continue

            if (cell.bgArgb != frame.defaultBgArgb) {
                drawRect(
                    color = Color(cell.bgArgb),
                    topLeft = Offset(x, y),
                    size = Size(cellWidthPx * cell.spanCols, cellHeightPx)
                )
            }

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
                    end = Offset(x + cellWidthPx * cell.spanCols, lineY),
                    strokeWidth = 2f
                )
            }
        }

        if (frame.cursorVisible) {
            val cx = frame.cursorX * cellWidthPx
            val cy = frame.cursorY * cellHeightPx - viewportOffsetY
            if (cy + cellHeightPx >= 0f && cy <= size.height) {
                val cursorColor = Color(frame.cursorArgb).copy(alpha = 0.72f)
                when (frame.cursorStyle) {
                    1 -> drawRect(cursorColor, Offset(cx, cy), Size(maxOf(2f, cellWidthPx * 0.18f), cellHeightPx))
                    2 -> drawRect(cursorColor, Offset(cx, cy + cellHeightPx - 3f), Size(cellWidthPx, 3f))
                    else -> drawRect(cursorColor, Offset(cx, cy), Size(cellWidthPx, cellHeightPx))
                }
            }
        }
    }
}
