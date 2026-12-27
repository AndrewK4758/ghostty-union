package com.ghosttyunion.android

import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.ui.DragAxisLock
import com.ghosttyunion.android.ui.FlingGuardSnapshot
import com.ghosttyunion.android.ui.TerminalTouchController
import com.ghosttyunion.android.ui.TouchScrollAction
import com.ghosttyunion.android.ui.TouchTapAction
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class TerminalTouchControllerTest {

    private fun frameWithFlags(flags: Int, cols: Int = 80, rows: Int = 24): TerminalRenderFrame =
        TerminalRenderFrame.EMPTY.copy(cols = cols, rows = rows, modeFlags = flags)

    @Test
    fun mouseTrackingRoutesVerticalScrollToWheelUpAndDownAndTapToMouseClick() {
        val frame = frameWithFlags(
            TerminalRenderFrame.FLAG_ALT_SCREEN or TerminalRenderFrame.FLAG_MOUSE_TRACKING
        )

        val scrollUp = TerminalTouchController.routeVerticalScroll(frame, lines = 3, col = 12, row = 6)
        assertEquals(
            TouchScrollAction.MouseWheel(
                button = TerminalTouchController.MOUSE_BUTTON_WHEEL_UP,
                col = 12,
                row = 6,
                steps = 3
            ),
            scrollUp
        )

        val scrollDown = TerminalTouchController.routeVerticalScroll(frame, lines = -2, col = 999, row = -5)
        assertEquals(
            TouchScrollAction.MouseWheel(
                button = TerminalTouchController.MOUSE_BUTTON_WHEEL_DOWN,
                col = 79,
                row = 0,
                steps = 2
            ),
            scrollDown
        )

        val tap = TerminalTouchController.routeTap(frame, col = 15, row = 10)
        assertEquals(TouchTapAction.MouseClick(col = 15, row = 10), tap)
    }

    @Test
    fun alternateScreenWithoutMouseRoutesToNormalOrDecckmArrowSequences() {
        val altNormal = frameWithFlags(TerminalRenderFrame.FLAG_ALT_SCREEN)
        val upNormal = TerminalTouchController.routeVerticalScroll(altNormal, lines = 2, col = 4, row = 4)
        assertTrue(upNormal is TouchScrollAction.RawInput)
        assertArrayEquals("\u001B[A\u001B[A".toByteArray(), (upNormal as TouchScrollAction.RawInput).bytes)

        val downNormal = TerminalTouchController.routeVerticalScroll(altNormal, lines = -2, col = 4, row = 4)
        assertArrayEquals("\u001B[B\u001B[B".toByteArray(), (downNormal as TouchScrollAction.RawInput).bytes)

        val altDecckm = frameWithFlags(
            TerminalRenderFrame.FLAG_ALT_SCREEN or TerminalRenderFrame.FLAG_APP_CURSOR_KEYS
        )
        val upApp = TerminalTouchController.routeVerticalScroll(altDecckm, lines = 2, col = 4, row = 4)
        assertArrayEquals("\u001BOA\u001BOA".toByteArray(), (upApp as TouchScrollAction.RawInput).bytes)

        val downApp = TerminalTouchController.routeVerticalScroll(altDecckm, lines = -3, col = 4, row = 4)
        assertArrayEquals("\u001BOB\u001BOB\u001BOB".toByteArray(), (downApp as TouchScrollAction.RawInput).bytes)

        assertEquals(TouchTapAction.FocusKeyboard, TerminalTouchController.routeTap(altDecckm, 4, 4))
    }

    @Test
    fun primaryScreenRoutesVerticalScrollToLocalScrollbackAndTapToKeyboardFocus() {
        val primary = frameWithFlags(TerminalRenderFrame.FLAG_HAS_SCROLLBACK)

        // Finger down (+4) -> natural scroll up into scrollback history (-4).
        assertEquals(
            TouchScrollAction.LocalScrollback(deltaLines = -4),
            TerminalTouchController.routeVerticalScroll(primary, lines = 4, col = 0, row = 0)
        )
        // Finger up (-3) -> natural scroll down toward bottom (+3).
        assertEquals(
            TouchScrollAction.LocalScrollback(deltaLines = 3),
            TerminalTouchController.routeVerticalScroll(primary, lines = -3, col = 0, row = 0)
        )
        assertEquals(
            TouchScrollAction.None,
            TerminalTouchController.routeVerticalScroll(primary, lines = 0, col = 0, row = 0)
        )
        assertEquals(TouchTapAction.FocusKeyboard, TerminalTouchController.routeTap(primary, 10, 5))

        // Extreme burst caps cleanly to MAX_SCROLL_STEPS_PER_TICK.
        val capped = TerminalTouchController.routeVerticalScroll(primary, lines = 500, col = 0, row = 0)
        assertEquals(
            TouchScrollAction.LocalScrollback(-TerminalTouchController.MAX_SCROLL_STEPS_PER_TICK),
            capped
        )
    }

    @Test
    fun mapTouchToCellAccountsForPadPanAndViewportOffsetAndClamps() {
        val (col, row) = TerminalTouchController.mapTouchToCell(
            xPx = 11f + 5f * 13f + 4f,
            yPx = 2f * 28f + 10f,
            horizontalPadPx = 11f,
            panXPx = 26f, // panned right by 2 columns
            viewportOffsetYPx = 56f, // shifted up by 2 rows for IME
            cellWidthPx = 13f,
            cellHeightPx = 28f,
            cols = 80,
            rows = 24
        )
        assertEquals(7, col)
        assertEquals(4, row)

        // Out-of-bounds clamp and invalid inputs guard.
        assertEquals(0 to 0, TerminalTouchController.mapTouchToCell(-50f, -20f, 10f, 0f, 0f, 10f, 20f, 80, 24))
        assertEquals(79 to 23, TerminalTouchController.mapTouchToCell(9999f, 9999f, 0f, 0f, 0f, 10f, 20f, 80, 24))
        assertEquals(0 to 0, TerminalTouchController.mapTouchToCell(Float.NaN, 10f, 0f, 0f, 0f, 10f, 20f, 80, 24))
    }

    @Test
    fun axisLockAndHorizontalPanClampingBehaveDeterministically() {
        assertEquals(
            DragAxisLock.UNDECIDED,
            TerminalTouchController.resolveDragAxis(4f, 5f, touchSlopPx = 16f, canPanHorizontal = true)
        )
        assertEquals(
            DragAxisLock.HORIZONTAL,
            TerminalTouchController.resolveDragAxis(40f, 10f, touchSlopPx = 16f, canPanHorizontal = true)
        )
        assertEquals(
            DragAxisLock.VERTICAL,
            TerminalTouchController.resolveDragAxis(10f, 30f, touchSlopPx = 16f, canPanHorizontal = true)
        )
        // Horizontal drag must NOT lock horizontal when maxPanXPx == 0.
        assertEquals(
            DragAxisLock.UNDECIDED,
            TerminalTouchController.resolveDragAxis(40f, 5f, touchSlopPx = 16f, canPanHorizontal = false)
        )

        // Dragging finger left (negative dx) increases panXPx up to maxPanXPx.
        assertEquals(120f, TerminalTouchController.applyHorizontalPan(100f, dragDeltaXPx = -20f, maxPanXPx = 300f), 0.001f)
        assertEquals(300f, TerminalTouchController.applyHorizontalPan(290f, dragDeltaXPx = -50f, maxPanXPx = 300f), 0.001f)
        assertEquals(0f, TerminalTouchController.applyHorizontalPan(10f, dragDeltaXPx = 50f, maxPanXPx = 300f), 0.001f)
        assertEquals(0f, TerminalTouchController.applyHorizontalPan(100f, dragDeltaXPx = -20f, maxPanXPx = 0f), 0.001f)
    }

    @Test
    fun renderFrameDecodeExtractsAllFiveModeFlagsFromHeaderOffset22() {
        val flags = TerminalRenderFrame.FLAG_ALT_SCREEN or
            TerminalRenderFrame.FLAG_MOUSE_TRACKING or
            TerminalRenderFrame.FLAG_APP_CURSOR_KEYS or
            TerminalRenderFrame.FLAG_HAS_SCROLLBACK or
            TerminalRenderFrame.FLAG_VIEWPORT_SCROLLED_UP
        val bb = ByteBuffer.allocate(28).order(ByteOrder.LITTLE_ENDIAN)
        bb.putShort(80).putShort(24)
        bb.putInt(0xFF111318.toInt()).putInt(0xFFE6E9EF.toInt()).putInt(0xFFF5A97F.toInt())
        bb.putShort(0).putShort(0).put(1).put(0)
        bb.putShort(flags.toShort())
        bb.putInt(0)

        val decoded = TerminalRenderFrame.decode(bb.array())
        assertTrue(decoded.isAlternateScreen)
        assertTrue(decoded.isMouseTracking)
        assertTrue(decoded.isAppCursorKeys)
        assertTrue(decoded.hasScrollback)
        assertTrue(decoded.isViewportScrolledUp)

        val plain = TerminalRenderFrame.EMPTY
        assertFalse(plain.isAlternateScreen)
        assertFalse(plain.isMouseTracking)
        assertFalse(plain.isAppCursorKeys)
        assertFalse(plain.hasScrollback)
        assertFalse(plain.isViewportScrolledUp)
    }

    @Test
    fun verticalFlingGuardCancelsOnDisconnectPaneSwitchAndModeExit() {
        val tuiFrame = frameWithFlags(
            TerminalRenderFrame.FLAG_ALT_SCREEN or TerminalRenderFrame.FLAG_MOUSE_TRACKING
        )
        val altOnlyFrame = frameWithFlags(TerminalRenderFrame.FLAG_ALT_SCREEN)
        val primaryFrame = frameWithFlags(TerminalRenderFrame.FLAG_HAS_SCROLLBACK)

        val initial = FlingGuardSnapshot.capture(isConnected = true, activePaneId = "pane-1", frame = tuiFrame)

        // Same connected pane & mode continues smoothly.
        assertTrue(
            TerminalTouchController.shouldContinueVerticalFling(
                initial,
                FlingGuardSnapshot.capture(isConnected = true, activePaneId = "pane-1", frame = tuiFrame)
            )
        )
        // Switching active pane cancels immediately so fling never leaks or steals leases on pane-2.
        assertFalse(
            TerminalTouchController.shouldContinueVerticalFling(
                initial,
                FlingGuardSnapshot.capture(isConnected = true, activePaneId = "pane-2", frame = tuiFrame)
            )
        )
        // Disconnecting / roaming cancels immediately.
        assertFalse(
            TerminalTouchController.shouldContinueVerticalFling(
                initial,
                FlingGuardSnapshot.capture(isConnected = false, activePaneId = "pane-1", frame = tuiFrame)
            )
        )
        // Exiting mouse tracking or alternate screen mid-fling cancels immediately.
        assertFalse(
            TerminalTouchController.shouldContinueVerticalFling(
                initial,
                FlingGuardSnapshot.capture(isConnected = true, activePaneId = "pane-1", frame = altOnlyFrame)
            )
        )
        assertFalse(
            TerminalTouchController.shouldContinueVerticalFling(
                initial,
                FlingGuardSnapshot.capture(isConnected = true, activePaneId = "pane-1", frame = primaryFrame)
            )
        )
        // Fling initiated while disconnected is rejected immediately.
        val disconnected = FlingGuardSnapshot.capture(isConnected = false, activePaneId = "pane-1", frame = primaryFrame)
        assertFalse(TerminalTouchController.shouldContinueVerticalFling(disconnected, disconnected))
    }
}
