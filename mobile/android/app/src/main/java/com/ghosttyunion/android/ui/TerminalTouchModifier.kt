package com.ghosttyunion.android.ui

import androidx.compose.animation.core.AnimationState
import androidx.compose.animation.core.animateDecay
import androidx.compose.animation.core.exponentialDecay
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.input.pointer.util.VelocityTracker
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.TerminalDisplaySettings
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.hypot

internal class TerminalGestureState(
    val scope: CoroutineScope,
    val frame: () -> TerminalRenderFrame,
    val isConnected: () -> Boolean,
    val activePaneId: () -> String?,
    val displaySettings: () -> TerminalDisplaySettings,
    val zoomFactor: () -> Float,
    val cellWidthPx: () -> Float,
    val cellHeightPx: () -> Float,
    val horizontalPadPx: () -> Float,
    val maxPanXPx: () -> Float,
    val viewportOffsetYPx: () -> Float,
    val getPanXPx: () -> Float,
    val setPanXPx: (Float) -> Unit,
    val onZoomFactorChange: (Float) -> Unit,
    val onFontSizeDpChange: (Float) -> Unit,
    val onScrollDelta: (Int) -> Unit,
    val onSendMouseEvent: (action: Int, button: Int, col: Int, row: Int, mods: Int) -> Unit,
    val onSendRawInput: (ByteArray) -> Unit,
    val onTapCanvas: () -> Unit,
    val onDetectFileLink: (String?) -> Unit = {},
    val onScrollToBottom: () -> Unit,
    val getSelection: () -> TerminalSelection? = { null },
    val setSelection: (TerminalSelection?) -> Unit = {},
    val getFlingJob: () -> Job?,
    val setFlingJob: (Job?) -> Unit
) {
    fun mapCell(xPx: Float, yPx: Float): Pair<Int, Int> {
        val f = frame()
        return TerminalTouchController.mapTouchToCell(
            xPx = xPx,
            yPx = yPx,
            horizontalPadPx = horizontalPadPx(),
            panXPx = getPanXPx(),
            viewportOffsetYPx = viewportOffsetYPx(),
            cellWidthPx = cellWidthPx(),
            cellHeightPx = cellHeightPx(),
            cols = f.cols,
            rows = f.rows
        )
    }

    fun dispatchScroll(lines: Int, col: Int, row: Int) {
        if (!isConnected()) return
        when (val action = TerminalTouchController.routeVerticalScroll(frame(), lines, col, row)) {
            is TouchScrollAction.MouseWheel -> {
                repeat(action.steps) {
                    onSendMouseEvent(
                        TerminalTouchController.MOUSE_ACTION_PRESS,
                        action.button,
                        action.col,
                        action.row,
                        0
                    )
                }
            }
            is TouchScrollAction.RawInput -> onSendRawInput(action.bytes)
            is TouchScrollAction.LocalScrollback -> onScrollDelta(action.deltaLines)
            TouchScrollAction.None -> Unit
        }
    }
}

internal fun Modifier.terminalTouchInput(state: TerminalGestureState): Modifier =
    pointerInput(Unit) {
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false)
            state.getFlingJob()?.cancel()
            state.setFlingJob(null)

            val downPos = down.position
            var lastPos = down.position
            var totalDx = 0f
            var totalDy = 0f
            var axisLock = DragAxisLock.UNDECIDED
            var hadMultiTouch = false
            var movedBeyondSlop = false
            var selectingMode = false
            var selectionAnchor: TerminalCellPos? = null
            var longPressJob: Job? = null
            var scrollRemainderPx = 0f
            var liveZoom = state.zoomFactor()
            var liveFontDp = state.displaySettings().fontSizeDp
            val velocityTracker = VelocityTracker()
            velocityTracker.addPosition(down.uptimeMillis, down.position)

            longPressJob = state.scope.launch {
                delay(450L)
                if (!hadMultiTouch && !movedBeyondSlop) {
                    val (c, r) = state.mapCell(downPos.x, downPos.y)
                    val wordSel = TerminalTextExtractor.selectWordAt(state.frame(), c, r)
                    selectingMode = true
                    selectionAnchor = wordSel.anchor
                    state.setSelection(wordSel)
                }
            }

            while (true) {
                val event = awaitPointerEvent()
                val pressed = event.changes.filter { it.pressed }
                if (pressed.isEmpty()) break

                if (pressed.size >= 2) {
                    longPressJob?.cancel()
                    longPressJob = null
                    selectingMode = false
                    if (!hadMultiTouch) {
                        liveZoom = state.zoomFactor()
                        liveFontDp = state.displaySettings().fontSizeDp
                    }
                    hadMultiTouch = true
                    movedBeyondSlop = true
                    val zoom = event.calculateZoom()
                    val pan = event.calculatePan()
                    if (zoom != 1f && zoom.isFinite()) {
                        val settings = state.displaySettings()
                        if (settings.fitWidth) {
                            val nextZoom = TerminalLayoutPolicy.clampZoomFactor(liveZoom * zoom)
                            if (nextZoom != liveZoom) {
                                liveZoom = nextZoom
                                state.onZoomFactorChange(nextZoom)
                            }
                        } else {
                            val nextDp = MobileUiPreferences.clampFontSizeDp(liveFontDp * zoom)
                            if (nextDp != liveFontDp) {
                                liveFontDp = nextDp
                                state.onFontSizeDpChange(nextDp)
                            }
                        }
                    }
                    val maxPan = state.maxPanXPx()
                    if (pan.x != 0f && maxPan > 0f) {
                        state.setPanXPx(
                            TerminalTouchController.applyHorizontalPan(state.getPanXPx(), pan.x, maxPan)
                        )
                    }
                    event.changes.forEach { if (it.positionChanged()) it.consume() }
                    continue
                }

                val change = pressed[0]
                if (hadMultiTouch) {
                    lastPos = change.position
                    if (change.positionChanged()) change.consume()
                    continue
                }

                val delta = change.position - lastPos
                lastPos = change.position
                totalDx += delta.x
                totalDy += delta.y
                velocityTracker.addPosition(change.uptimeMillis, change.position)

                if (selectingMode) {
                    val anchor = selectionAnchor
                    if (anchor != null) {
                        val (c, r) = state.mapCell(change.position.x, change.position.y)
                        state.setSelection(TerminalSelection(anchor, TerminalCellPos(c, r)))
                    }
                    if (change.positionChanged()) change.consume()
                    continue
                }

                if (!movedBeyondSlop && hypot(totalDx, totalDy) >= viewConfiguration.touchSlop) {
                    movedBeyondSlop = true
                    longPressJob?.cancel()
                    longPressJob = null
                }
                if (axisLock == DragAxisLock.UNDECIDED) {
                    axisLock = TerminalTouchController.resolveDragAxis(
                        totalDxPx = totalDx,
                        totalDyPx = totalDy,
                        touchSlopPx = viewConfiguration.touchSlop,
                        canPanHorizontal = state.maxPanXPx() > 0f
                    )
                }
                when (axisLock) {
                    DragAxisLock.HORIZONTAL -> {
                        state.setPanXPx(
                            TerminalTouchController.applyHorizontalPan(
                                state.getPanXPx(),
                                delta.x,
                                state.maxPanXPx()
                            )
                        )
                        if (change.positionChanged()) change.consume()
                    }
                    DragAxisLock.VERTICAL -> {
                        val cellH = state.cellHeightPx()
                        scrollRemainderPx += delta.y
                        val lines = (scrollRemainderPx / cellH).toInt()
                        if (lines != 0) {
                            scrollRemainderPx -= lines * cellH
                            val (col, row) = state.mapCell(change.position.x, change.position.y)
                            state.dispatchScroll(lines, col, row)
                        }
                        if (change.positionChanged()) change.consume()
                    }
                    DragAxisLock.UNDECIDED -> Unit
                }
            }

            longPressJob?.cancel()
            longPressJob = null

            if (selectingMode) {
                return@awaitEachGesture
            }

            if (!hadMultiTouch && !movedBeyondSlop) {
                if (state.getSelection() != null) {
                    state.setSelection(null)
                    return@awaitEachGesture
                }
                val (col, row) = state.mapCell(downPos.x, downPos.y)
                when (val tap = TerminalTouchController.routeTap(state.frame(), col, row)) {
                    is TouchTapAction.MouseClick -> {
                        state.onSendMouseEvent(
                            TerminalTouchController.MOUSE_ACTION_PRESS,
                            TerminalTouchController.MOUSE_BUTTON_LEFT,
                            tap.col,
                            tap.row,
                            0
                        )
                        state.onSendMouseEvent(
                            TerminalTouchController.MOUSE_ACTION_RELEASE,
                            TerminalTouchController.MOUSE_BUTTON_LEFT,
                            tap.col,
                            tap.row,
                            0
                        )
                    }
                    TouchTapAction.FocusKeyboard -> {
                        state.onDetectFileLink(
                            TerminalFileLinkDetector.extractFilePathAt(state.frame(), col, row)
                        )
                        state.onScrollToBottom()
                        state.onTapCanvas()
                    }
                }
            } else if (!hadMultiTouch && axisLock == DragAxisLock.VERTICAL) {
                val velocityY = velocityTracker.calculateVelocity().y
                val cellH = state.cellHeightPx()
                val initialGuard = FlingGuardSnapshot.capture(
                    isConnected = state.isConnected(),
                    activePaneId = state.activePaneId(),
                    frame = state.frame()
                )
                if (initialGuard.isConnected && abs(velocityY) > cellH * 2.5f) {
                    val (col, row) = state.mapCell(lastPos.x, lastPos.y)
                    state.setFlingJob(
                        state.scope.launch {
                            var prevValue = 0f
                            var remainder = 0f
                            AnimationState(0f, velocityY).animateDecay(
                                exponentialDecay(frictionMultiplier = 1.6f)
                            ) {
                                val currentGuard = FlingGuardSnapshot.capture(
                                    isConnected = state.isConnected(),
                                    activePaneId = state.activePaneId(),
                                    frame = state.frame()
                                )
                                if (!TerminalTouchController.shouldContinueVerticalFling(
                                        initialGuard,
                                        currentGuard
                                    )
                                ) {
                                    cancelAnimation()
                                    return@animateDecay
                                }
                                remainder += (value - prevValue)
                                prevValue = value
                                val currentCellH = state.cellHeightPx()
                                val lines = (remainder / currentCellH).toInt()
                                if (lines != 0) {
                                    remainder -= lines * currentCellH
                                    state.dispatchScroll(lines, col, row)
                                }
                            }
                        }
                    )
                }
            } else if (!hadMultiTouch && axisLock == DragAxisLock.HORIZONTAL && state.maxPanXPx() > 0f) {
                val velocityX = velocityTracker.calculateVelocity().x
                val initialPaneId = state.activePaneId()
                if (state.isConnected() && abs(velocityX) > 150f) {
                    state.setFlingJob(
                        state.scope.launch {
                            var prevValue = 0f
                            AnimationState(0f, velocityX).animateDecay(
                                exponentialDecay(frictionMultiplier = 1.8f)
                            ) {
                                if (!state.isConnected() ||
                                    state.activePaneId() != initialPaneId ||
                                    state.maxPanXPx() <= 0f
                                ) {
                                    cancelAnimation()
                                    return@animateDecay
                                }
                                val dx = value - prevValue
                                prevValue = value
                                state.setPanXPx(
                                    TerminalTouchController.applyHorizontalPan(
                                        state.getPanXPx(),
                                        dx,
                                        state.maxPanXPx()
                                    )
                                )
                            }
                        }
                    )
                }
            }
        }
    }
