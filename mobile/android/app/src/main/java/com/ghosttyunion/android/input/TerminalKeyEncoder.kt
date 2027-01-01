package com.ghosttyunion.android.input

enum class StickyCtrlState {
    OFF,
    ARMED_ONCE,
    LOCKED
}

enum class StickyAltState {
    OFF,
    ARMED_ONCE,
    LOCKED
}

enum class AccessoryKey {
    ESC,
    TAB,
    ARROW_UP,
    ARROW_DOWN,
    ARROW_LEFT,
    ARROW_RIGHT,
    HOME,
    END,
    PAGE_UP,
    PAGE_DOWN,
    ENTER,
    BACKSPACE,
    CTRL_C,
    CTRL_D,
    CTRL_Z,
    CTRL_L,
    SLASH,
    PIPE,
    DASH,
    TILDE
}

class TerminalKeyEncoder {
    var ctrlState: StickyCtrlState = StickyCtrlState.OFF
        private set
    var altState: StickyAltState = StickyAltState.OFF
        private set

    fun tapCtrl(doubleTap: Boolean = false): StickyCtrlState {
        ctrlState = when {
            doubleTap -> if (ctrlState == StickyCtrlState.LOCKED) StickyCtrlState.OFF else StickyCtrlState.LOCKED
            ctrlState == StickyCtrlState.OFF -> StickyCtrlState.ARMED_ONCE
            ctrlState == StickyCtrlState.ARMED_ONCE -> StickyCtrlState.LOCKED
            else -> StickyCtrlState.OFF
        }
        return ctrlState
    }

    fun tapAlt(doubleTap: Boolean = false): StickyAltState {
        altState = when {
            doubleTap -> if (altState == StickyAltState.LOCKED) StickyAltState.OFF else StickyAltState.LOCKED
            altState == StickyAltState.OFF -> StickyAltState.ARMED_ONCE
            altState == StickyAltState.ARMED_ONCE -> StickyAltState.LOCKED
            else -> StickyAltState.OFF
        }
        return altState
    }

    fun resetCtrl() {
        ctrlState = StickyCtrlState.OFF
    }

    fun resetAlt() {
        altState = StickyAltState.OFF
    }

    fun encodeAccessory(key: AccessoryKey, appCursorKeys: Boolean = false): ByteArray {
        val raw = when (key) {
            AccessoryKey.ESC -> byteArrayOf(0x1B)
            AccessoryKey.TAB -> byteArrayOf(0x09)
            AccessoryKey.ARROW_UP -> (if (appCursorKeys) "\u001BOA" else "\u001B[A").toByteArray(Charsets.US_ASCII)
            AccessoryKey.ARROW_DOWN -> (if (appCursorKeys) "\u001BOB" else "\u001B[B").toByteArray(Charsets.US_ASCII)
            AccessoryKey.ARROW_RIGHT -> (if (appCursorKeys) "\u001BOC" else "\u001B[C").toByteArray(Charsets.US_ASCII)
            AccessoryKey.ARROW_LEFT -> (if (appCursorKeys) "\u001BOD" else "\u001B[D").toByteArray(Charsets.US_ASCII)
            AccessoryKey.HOME -> "\u001B[H".toByteArray(Charsets.US_ASCII)
            AccessoryKey.END -> "\u001B[F".toByteArray(Charsets.US_ASCII)
            AccessoryKey.PAGE_UP -> "\u001B[5~".toByteArray(Charsets.US_ASCII)
            AccessoryKey.PAGE_DOWN -> "\u001B[6~".toByteArray(Charsets.US_ASCII)
            AccessoryKey.ENTER -> byteArrayOf(0x0D)
            AccessoryKey.BACKSPACE -> byteArrayOf(0x7F)
            AccessoryKey.CTRL_C -> byteArrayOf(0x03)
            AccessoryKey.CTRL_D -> byteArrayOf(0x04)
            AccessoryKey.CTRL_Z -> byteArrayOf(0x1A)
            AccessoryKey.CTRL_L -> byteArrayOf(0x0C)
            AccessoryKey.SLASH -> "/".toByteArray(Charsets.US_ASCII)
            AccessoryKey.PIPE -> "|".toByteArray(Charsets.US_ASCII)
            AccessoryKey.DASH -> "-".toByteArray(Charsets.US_ASCII)
            AccessoryKey.TILDE -> "~".toByteArray(Charsets.US_ASCII)
        }
        val bytes = if (altState != StickyAltState.OFF && key != AccessoryKey.ESC) {
            byteArrayOf(0x1B) + raw
        } else {
            raw
        }
        if (ctrlState == StickyCtrlState.ARMED_ONCE) ctrlState = StickyCtrlState.OFF
        if (altState == StickyAltState.ARMED_ONCE) altState = StickyAltState.OFF
        return bytes
    }

    fun encodeTextInput(text: String): ByteArray {
        if (text.isEmpty()) return ByteArray(0)
        val useAlt = altState != StickyAltState.OFF
        val base = if (ctrlState == StickyCtrlState.OFF) {
            text.replace("\n", "\r").toByteArray(Charsets.UTF_8)
        } else {
            val first = text[0]
            val ctrlByte = controlByteFor(first)
            if (ctrlState == StickyCtrlState.ARMED_ONCE) {
                ctrlState = StickyCtrlState.OFF
            }
            if (ctrlByte != null) {
                val rest = text.substring(1).replace("\n", "\r").toByteArray(Charsets.UTF_8)
                byteArrayOf(ctrlByte) + rest
            } else {
                text.replace("\n", "\r").toByteArray(Charsets.UTF_8)
            }
        }
        if (altState == StickyAltState.ARMED_ONCE) {
            altState = StickyAltState.OFF
        }
        return if (useAlt && base.isNotEmpty()) byteArrayOf(0x1B) + base else base
    }

    fun encodePromptComposerSubmit(promptText: String, submitEnter: Boolean = true): ByteArray {
        if (promptText.isEmpty()) return if (submitEnter) byteArrayOf(0x0D) else ByteArray(0)
        // Strip raw ESC and NUL so pasted drafts can never break out of bracketed paste.
        val normalized = promptText
            .replace("\r\n", "\n")
            .replace('\r', '\n')
            .filter { it != '\u001B' && it != '\u0000' }
        val body = if (normalized.contains('\n')) {
            // Wrap multiline prompts in bracketed paste so interactive CLIs receive all lines cleanly.
            "\u001B[200~$normalized\u001B[201~"
        } else {
            normalized
        }
        val payload = if (submitEnter) "$body\r" else body
        return payload.toByteArray(Charsets.UTF_8)
    }

    private fun controlByteFor(c: Char): Byte? = when (c) {
        in 'a'..'z' -> (c.code - 'a'.code + 1).toByte()
        in 'A'..'Z' -> (c.code - 'A'.code + 1).toByte()
        '@' -> 0x00.toByte()
        '[' -> 0x1B.toByte()
        '\\' -> 0x1C.toByte()
        ']' -> 0x1D.toByte()
        '^' -> 0x1E.toByte()
        '_' -> 0x1F.toByte()
        '?' -> 0x7F.toByte()
        else -> null
    }

    companion object {
        const val MIN_FONT_SP = 10f
        const val MAX_FONT_SP = 24f

        fun clampFontSizeSp(sp: Float): Float = sp.coerceIn(MIN_FONT_SP, MAX_FONT_SP)

        fun computeGridDimensions(
            viewportWidthPx: Float,
            viewportHeightPx: Float,
            cellWidthPx: Float,
            cellHeightPx: Float
        ): Pair<Int, Int> {
            if (viewportWidthPx <= 0f || viewportHeightPx <= 0f ||
                cellWidthPx <= 0f || cellHeightPx <= 0f
            ) {
                return 80 to 24
            }
            val cols = (viewportWidthPx / cellWidthPx).toInt().coerceIn(20, 240)
            val rows = (viewportHeightPx / cellHeightPx).toInt().coerceIn(8, 120)
            return cols to rows
        }
    }
}
