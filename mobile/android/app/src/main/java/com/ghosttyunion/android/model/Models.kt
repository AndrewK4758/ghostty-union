package com.ghosttyunion.android.model

import java.nio.ByteBuffer
import java.nio.ByteOrder

enum class PromptState(val wireCode: Int) {
    UNKNOWN(0),
    RUNNING(1),
    WAITING_FOR_INPUT(2);

    companion object {
        fun fromWire(code: Int): PromptState = when (code) {
            1 -> RUNNING
            2 -> WAITING_FOR_INPUT
            else -> UNKNOWN
        }
    }
}

enum class LeaseHolder(val wireCode: Int) {
    NONE(0),
    DESKTOP(1),
    MOBILE(2);

    companion object {
        fun fromWire(code: Int): LeaseHolder = when (code) {
            1 -> DESKTOP
            2 -> MOBILE
            else -> NONE
        }
    }
}

enum class ConnectionStatus {
    DISCONNECTED,
    PAIRING,
    CONNECTING,
    CONNECTED,
    RECONNECTING,
    ROAMING,
    PAUSED_SCREEN_OFF,
    AUTH_ERROR,
    ROLE_REPLACED
}

enum class ActiveTransportMode {
    NONE,
    DIRECT,
    RELAY
}

enum class ObservabilitySeamType {
    UNSOUND_CONDITION,
    RULE_DIVERGENCE,
    BOUNDARY_FAULT,
    DELTA_AUDIT_GAP
}

data class ObservabilityEvent(
    val seamType: ObservabilitySeamType,
    val eventName: String,
    val detail: String
)

data class PairedHostProfile(
    val hostId: String,
    val hostName: String,
    val relayUrl: String,
    val admitHex64: String,
    val hostStaticPubB64Url: String,
    val roomSecretB64Url: String,
    val clientPrivateKeyB64Url: String,
    val clientPublicKeyB64Url: String,
    val pairedAtUtcSec: Long,
    val directEndpoint: String = ""
) {
    override fun toString(): String =
        "PairedHostProfile(hostId=$hostId, hostName=$hostName, relayUrl=$relayUrl, " +
            "directEndpoint=$directEndpoint, admitHex64=<redacted>, roomSecret=<redacted>, clientPrivateKey=<redacted>)"
}

data class PaneSummary(
    val paneId: String,
    val title: String,
    val cwd: String,
    val cols: Int,
    val rows: Int,
    val promptState: PromptState,
    val leaseHolder: LeaseHolder,
    val leaseEpoch: Long,
    val alive: Boolean,
    val tabId: String = DEFAULT_TAB_ID,
    val tabTitle: String = DEFAULT_TAB_TITLE,
    val tabIndex: UInt = 0u,
    val foregroundProcess: String = ""
) {
    companion object {
        const val DEFAULT_TAB_ID = "default"
        const val DEFAULT_TAB_TITLE = "Terminal"
    }
}

data class RenderCell(
    val row: Int,
    val col: Int,
    val spanCols: Int,
    val styleFlags: Int,
    val fgArgb: Int,
    val bgArgb: Int,
    val text: String
) {
    val isBold: Boolean get() = (styleFlags and 0x01) != 0
    val isItalic: Boolean get() = (styleFlags and 0x02) != 0
    val isFaint: Boolean get() = (styleFlags and 0x04) != 0
    val isUnderline: Boolean get() = (styleFlags and 0x08) != 0
    val isStrikethrough: Boolean get() = (styleFlags and 0x10) != 0
}

data class TerminalRenderFrame(
    val cols: Int,
    val rows: Int,
    val defaultBgArgb: Int,
    val defaultFgArgb: Int,
    val cursorArgb: Int,
    val cursorX: Int,
    val cursorY: Int,
    val cursorVisible: Boolean,
    val cursorStyle: Int,
    val cells: List<RenderCell>,
    val modeFlags: Int = 0
) {
    val isAlternateScreen: Boolean get() = (modeFlags and FLAG_ALT_SCREEN) != 0
    val isMouseTracking: Boolean get() = (modeFlags and FLAG_MOUSE_TRACKING) != 0
    val isAppCursorKeys: Boolean get() = (modeFlags and FLAG_APP_CURSOR_KEYS) != 0
    val hasScrollback: Boolean get() = (modeFlags and FLAG_HAS_SCROLLBACK) != 0
    val isViewportScrolledUp: Boolean get() = (modeFlags and FLAG_VIEWPORT_SCROLLED_UP) != 0

    companion object {
        const val FLAG_ALT_SCREEN = 0x0001
        const val FLAG_MOUSE_TRACKING = 0x0002
        const val FLAG_APP_CURSOR_KEYS = 0x0004
        const val FLAG_HAS_SCROLLBACK = 0x0008
        const val FLAG_VIEWPORT_SCROLLED_UP = 0x0010

        val EMPTY = TerminalRenderFrame(
            cols = 80,
            rows = 24,
            defaultBgArgb = 0xFF111318.toInt(),
            defaultFgArgb = 0xFFE6E9EF.toInt(),
            cursorArgb = 0xFFF5A97F.toInt(),
            cursorX = 0,
            cursorY = 0,
            cursorVisible = true,
            cursorStyle = 0,
            cells = emptyList()
        )

        fun decode(bytes: ByteArray): TerminalRenderFrame {
            if (bytes.size < 28) return EMPTY
            val bb = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
            val cols = bb.short.toInt() and 0xFFFF
            val rows = bb.short.toInt() and 0xFFFF
            val defBg = bb.int
            val defFg = bb.int
            val curArgb = bb.int
            val curX = bb.short.toInt() and 0xFFFF
            val curY = bb.short.toInt() and 0xFFFF
            val curVis = (bb.get().toInt() and 0xFF) != 0
            val curStyle = bb.get().toInt() and 0xFF
            val modeFlags = bb.short.toInt() and 0xFFFF
            val count = bb.int
            if (count < 0 || count > 262_144) return EMPTY

            val cells = ArrayList<RenderCell>(minOf(count, 4096))
            for (i in 0 until count) {
                if (bb.remaining() < 16) break
                val row = bb.short.toInt() and 0xFFFF
                val col = bb.short.toInt() and 0xFFFF
                val span = bb.get().toInt() and 0xFF
                val flags = bb.get().toInt() and 0xFF
                val fg = bb.int
                val bg = bb.int
                val ulen = bb.short.toInt() and 0xFFFF
                if (bb.remaining() < ulen) break
                val text = if (ulen > 0) {
                    val tmp = ByteArray(ulen)
                    bb.get(tmp)
                    String(tmp, Charsets.UTF_8)
                } else {
                    ""
                }
                cells.add(RenderCell(row, col, maxOf(1, span), flags, fg, bg, text))
            }
            return TerminalRenderFrame(
                cols = maxOf(1, cols),
                rows = maxOf(1, rows),
                defaultBgArgb = defBg,
                defaultFgArgb = defFg,
                cursorArgb = curArgb,
                cursorX = curX,
                cursorY = curY,
                cursorVisible = curVis,
                cursorStyle = curStyle,
                cells = cells,
                modeFlags = modeFlags
            )
        }
    }
}
