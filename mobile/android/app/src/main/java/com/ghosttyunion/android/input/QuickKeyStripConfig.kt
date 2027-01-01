package com.ghosttyunion.android.input

import java.util.UUID

sealed class QuickKeyItem {
    abstract val id: String

    data class BuiltIn(override val id: String) : QuickKeyItem()

    data class Snippet(
        override val id: String,
        val label: String,
        val text: String,
        val sendEnter: Boolean = false
    ) : QuickKeyItem()
}

data class BuiltInQuickKeySpec(
    val id: String,
    val label: String,
    val accessoryKey: AccessoryKey? = null
)

/**
 * Pure-Kotlin customizable quick-key strip configuration with deterministic
 * length-prefixed serialization (safe without Android JSON stubs).
 */
data class QuickKeyStripConfig(
    val items: List<QuickKeyItem> = defaultItems()
) {
    fun withItemMoved(index: Int, delta: Int): QuickKeyStripConfig {
        val target = index + delta
        if (index !in items.indices || target !in items.indices) return this
        val copy = items.toMutableList()
        val moved = copy.removeAt(index)
        copy.add(target, moved)
        return QuickKeyStripConfig(copy)
    }

    fun withBuiltInEnabled(id: String, enabled: Boolean): QuickKeyStripConfig {
        if (id !in ALL_BUILT_IN_BY_ID) return this
        val exists = items.any { it is QuickKeyItem.BuiltIn && it.id == id }
        return when {
            enabled && !exists -> QuickKeyStripConfig(items + QuickKeyItem.BuiltIn(id))
            !enabled && exists -> QuickKeyStripConfig(items.filterNot { it is QuickKeyItem.BuiltIn && it.id == id })
            else -> this
        }
    }

    fun withSnippetAdded(label: String, text: String, sendEnter: Boolean): QuickKeyStripConfig {
        val cleanLabel = sanitizeField(label, MAX_SNIPPET_LABEL_LEN)
        val cleanText = sanitizeField(text, MAX_SNIPPET_TEXT_LEN)
        if (cleanLabel.isEmpty() || cleanText.isEmpty()) return this
        val snippetCount = items.count { it is QuickKeyItem.Snippet }
        if (snippetCount >= MAX_SNIPPETS) return this
        val item = QuickKeyItem.Snippet(
            id = "snip-${UUID.randomUUID().toString().take(8)}",
            label = cleanLabel,
            text = cleanText,
            sendEnter = sendEnter
        )
        return QuickKeyStripConfig(items + item)
    }

    fun withSnippetRemoved(id: String): QuickKeyStripConfig =
        QuickKeyStripConfig(items.filterNot { it is QuickKeyItem.Snippet && it.id == id })

    fun encode(): String {
        val sb = StringBuilder()
        sb.append("qks1\n")
        for (item in items) {
            when (item) {
                is QuickKeyItem.BuiltIn -> {
                    if (item.id !in ALL_BUILT_IN_BY_ID) continue
                    sb.append("B|").append(item.id.length).append(':').append(item.id).append('\n')
                }
                is QuickKeyItem.Snippet -> {
                    val cleanLabel = sanitizeField(item.label, MAX_SNIPPET_LABEL_LEN)
                    val cleanText = sanitizeField(item.text, MAX_SNIPPET_TEXT_LEN)
                    if (cleanLabel.isEmpty() || cleanText.isEmpty()) continue
                    val cleanId = sanitizeField(item.id, 64).ifEmpty { "snip" }
                    sb.append("S|")
                        .append(cleanId.length).append(':').append(cleanId).append('|')
                        .append(cleanLabel.length).append(':').append(cleanLabel).append('|')
                        .append(cleanText.length).append(':').append(cleanText).append('|')
                        .append(if (item.sendEnter) '1' else '0')
                        .append('\n')
                }
            }
        }
        return sb.toString()
    }

    companion object {
        const val ID_KEYBOARD = "keyboard"
        const val ID_ESC = "esc"
        const val ID_TAB = "tab"
        const val ID_CTRL = "ctrl"
        const val ID_ALT = "alt"
        const val ID_BACKSPACE = "backspace"
        const val ID_ENTER = "enter"
        const val ID_LEFT = "left"
        const val ID_DOWN = "down"
        const val ID_UP = "up"
        const val ID_RIGHT = "right"
        const val ID_PGUP = "pgup"
        const val ID_PGDN = "pgdn"
        const val ID_HOME = "home"
        const val ID_END = "end"
        const val ID_CTRL_C = "ctrl_c"
        const val ID_CTRL_D = "ctrl_d"
        const val ID_CTRL_Z = "ctrl_z"
        const val ID_CTRL_L = "ctrl_l"
        const val ID_SLASH = "slash"
        const val ID_PIPE = "pipe"
        const val ID_DASH = "dash"
        const val ID_TILDE = "tilde"
        const val ID_PASTE = "paste"

        const val MAX_SNIPPETS = 16
        const val MAX_SNIPPET_LABEL_LEN = 24
        const val MAX_SNIPPET_TEXT_LEN = 128

        val ALL_BUILT_IN: List<BuiltInQuickKeySpec> = listOf(
            BuiltInQuickKeySpec(ID_KEYBOARD, "⌨"),
            BuiltInQuickKeySpec(ID_ESC, "Esc", AccessoryKey.ESC),
            BuiltInQuickKeySpec(ID_TAB, "Tab", AccessoryKey.TAB),
            BuiltInQuickKeySpec(ID_CTRL, "Ctrl"),
            BuiltInQuickKeySpec(ID_ALT, "Alt"),
            BuiltInQuickKeySpec(ID_BACKSPACE, "⌫", AccessoryKey.BACKSPACE),
            BuiltInQuickKeySpec(ID_ENTER, "↵", AccessoryKey.ENTER),
            BuiltInQuickKeySpec(ID_LEFT, "←", AccessoryKey.ARROW_LEFT),
            BuiltInQuickKeySpec(ID_DOWN, "↓", AccessoryKey.ARROW_DOWN),
            BuiltInQuickKeySpec(ID_UP, "↑", AccessoryKey.ARROW_UP),
            BuiltInQuickKeySpec(ID_RIGHT, "→", AccessoryKey.ARROW_RIGHT),
            BuiltInQuickKeySpec(ID_PGUP, "PgUp", AccessoryKey.PAGE_UP),
            BuiltInQuickKeySpec(ID_PGDN, "PgDn", AccessoryKey.PAGE_DOWN),
            BuiltInQuickKeySpec(ID_HOME, "Home", AccessoryKey.HOME),
            BuiltInQuickKeySpec(ID_END, "End", AccessoryKey.END),
            BuiltInQuickKeySpec(ID_CTRL_C, "^C", AccessoryKey.CTRL_C),
            BuiltInQuickKeySpec(ID_CTRL_D, "^D", AccessoryKey.CTRL_D),
            BuiltInQuickKeySpec(ID_CTRL_Z, "^Z", AccessoryKey.CTRL_Z),
            BuiltInQuickKeySpec(ID_CTRL_L, "^L", AccessoryKey.CTRL_L),
            BuiltInQuickKeySpec(ID_SLASH, "/", AccessoryKey.SLASH),
            BuiltInQuickKeySpec(ID_PIPE, "|", AccessoryKey.PIPE),
            BuiltInQuickKeySpec(ID_DASH, "-", AccessoryKey.DASH),
            BuiltInQuickKeySpec(ID_TILDE, "~", AccessoryKey.TILDE),
            BuiltInQuickKeySpec(ID_PASTE, "Paste")
        )

        val ALL_BUILT_IN_BY_ID: Map<String, BuiltInQuickKeySpec> =
            ALL_BUILT_IN.associateBy { it.id }

        fun defaultItems(): List<QuickKeyItem> = listOf(
            ID_KEYBOARD, ID_ESC, ID_TAB, ID_CTRL, ID_ALT,
            ID_BACKSPACE, ID_ENTER, ID_LEFT, ID_DOWN, ID_UP, ID_RIGHT,
            ID_PGUP, ID_PGDN, ID_PASTE
        ).map { QuickKeyItem.BuiltIn(it) }

        fun defaultConfig(): QuickKeyStripConfig = QuickKeyStripConfig(defaultItems())

        fun sanitizeField(raw: String, maxLen: Int): String =
            raw.filter { it != '\u0000' && it != '\r' && it != '\n' }.trim().take(maxLen)

        fun decode(raw: String): QuickKeyStripConfig {
            if (raw.isBlank()) return defaultConfig()
            val lines = raw.split('\n')
            if (lines.firstOrNull() != "qks1") return defaultConfig()
            val out = ArrayList<QuickKeyItem>()
            var snippetCount = 0
            val seenBuiltIn = HashSet<String>()
            for (line in lines.drop(1)) {
                if (line.isEmpty()) continue
                when {
                    line.startsWith("B|") -> {
                        val parsed = readLengthPrefixed(line, 2) ?: return defaultConfig()
                        val id = parsed.first
                        if (id in ALL_BUILT_IN_BY_ID && seenBuiltIn.add(id)) {
                            out.add(QuickKeyItem.BuiltIn(id))
                        }
                    }
                    line.startsWith("S|") -> {
                        if (snippetCount >= MAX_SNIPPETS) continue
                        val pId = readLengthPrefixed(line, 2) ?: return defaultConfig()
                        if (pId.second >= line.length || line[pId.second] != '|') return defaultConfig()
                        val pLabel = readLengthPrefixed(line, pId.second + 1) ?: return defaultConfig()
                        if (pLabel.second >= line.length || line[pLabel.second] != '|') return defaultConfig()
                        val pText = readLengthPrefixed(line, pLabel.second + 1) ?: return defaultConfig()
                        if (pText.second >= line.length || line[pText.second] != '|') return defaultConfig()
                        val enterIdx = pText.second + 1
                        if (enterIdx >= line.length) return defaultConfig()
                        val sendEnter = when (line[enterIdx]) {
                            '1' -> true
                            '0' -> false
                            else -> return defaultConfig()
                        }
                        val label = sanitizeField(pLabel.first, MAX_SNIPPET_LABEL_LEN)
                        val text = sanitizeField(pText.first, MAX_SNIPPET_TEXT_LEN)
                        if (label.isNotEmpty() && text.isNotEmpty()) {
                            out.add(QuickKeyItem.Snippet(sanitizeField(pId.first, 64).ifEmpty { "snip-$snippetCount" }, label, text, sendEnter))
                            snippetCount++
                        }
                    }
                    else -> return defaultConfig()
                }
            }
            return if (out.isEmpty()) defaultConfig() else QuickKeyStripConfig(out)
        }

        private fun readLengthPrefixed(line: String, startPos: Int): Pair<String, Int>? {
            val colon = line.indexOf(':', startPos)
            if (colon <= startPos) return null
            val len = line.substring(startPos, colon).toIntOrNull() ?: return null
            if (len < 0) return null
            val valueStart = colon + 1
            val valueEnd = valueStart + len
            if (valueEnd > line.length) return null
            return line.substring(valueStart, valueEnd) to valueEnd
        }
    }
}
