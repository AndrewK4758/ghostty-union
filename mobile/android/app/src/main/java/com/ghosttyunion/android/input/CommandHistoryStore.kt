package com.ghosttyunion.android.input

data class CommandHistoryEntry(
    val command: String,
    val lastUsedUtcSec: Long,
    val useCount: Int = 1
)

/**
 * Pure-Kotlin bounded LRU command history for Android Prompt mode.
 *
 * Filters out blank/single-character entries and obvious secret patterns,
 * deduplicates exact commands while promoting recency and incrementing
 * usage count, and serializes with length-prefixed framing so multiline
 * prompts round-trip cleanly without Android JSON dependencies.
 */
data class CommandHistoryState(
    val entries: List<CommandHistoryEntry> = emptyList()
) {
    fun record(
        rawCommand: String,
        nowUtcSec: Long = System.currentTimeMillis() / 1000L
    ): CommandHistoryState {
        val normalized = normalize(rawCommand)
        if (normalized.length < 2 || containsSensitiveSecret(normalized)) return this

        val existingIdx = entries.indexOfFirst { it.command == normalized }
        val updated = if (existingIdx >= 0) {
            val prev = entries[existingIdx]
            val promoted = CommandHistoryEntry(
                command = normalized,
                lastUsedUtcSec = maxOf(nowUtcSec, prev.lastUsedUtcSec),
                useCount = prev.useCount + 1
            )
            buildList(entries.size) {
                add(promoted)
                for (i in entries.indices) {
                    if (i != existingIdx) add(entries[i])
                }
            }
        } else {
            val added = CommandHistoryEntry(
                command = normalized,
                lastUsedUtcSec = nowUtcSec,
                useCount = 1
            )
            (listOf(added) + entries).take(MAX_ENTRIES)
        }
        return CommandHistoryState(updated)
    }

    fun remove(command: String): CommandHistoryState =
        CommandHistoryState(entries.filterNot { it.command == command })

    fun clear(): CommandHistoryState = CommandHistoryState(emptyList())

    fun filter(query: String, limit: Int = 50): List<CommandHistoryEntry> {
        if (limit <= 0) return emptyList()
        val q = query.trim().lowercase()
        if (q.isEmpty()) return entries.take(limit)

        val prefixMatches = ArrayList<CommandHistoryEntry>()
        val substringMatches = ArrayList<CommandHistoryEntry>()
        for (entry in entries) {
            val lower = entry.command.lowercase()
            when {
                lower.startsWith(q) -> prefixMatches.add(entry)
                lower.contains(q) -> substringMatches.add(entry)
            }
        }
        return (prefixMatches + substringMatches).take(limit)
    }

    fun inlineSuggestions(draft: String, limit: Int = 4): List<CommandHistoryEntry> {
        val q = draft.trim()
        if (q.length < 2 || limit <= 0) return emptyList()
        val qLower = q.lowercase()
        val prefixMatches = ArrayList<CommandHistoryEntry>()
        val substringMatches = ArrayList<CommandHistoryEntry>()
        for (entry in entries) {
            if (entry.command == q) continue
            val lower = entry.command.lowercase()
            when {
                lower.startsWith(qLower) -> prefixMatches.add(entry)
                lower.contains(qLower) -> substringMatches.add(entry)
            }
        }
        return (prefixMatches + substringMatches).take(limit)
    }

    fun encode(): String {
        val sb = StringBuilder()
        sb.append(HEADER).append('\n')
        for (entry in entries.take(MAX_ENTRIES)) {
            val cmd = normalize(entry.command)
            if (cmd.length < 2) continue
            sb.append(cmd.length).append(':').append(cmd)
                .append('|').append(entry.lastUsedUtcSec)
                .append('|').append(maxOf(1, entry.useCount))
                .append('\n')
        }
        return sb.toString()
    }

    companion object {
        private const val HEADER = "ch1"
        const val MAX_ENTRIES = 100
        const val MAX_COMMAND_LEN = 1024

        private val SECRET_SUBSTRINGS = listOf(
            "password=",
            "passwd=",
            "token=",
            "secret=",
            "api_key=",
            "apikey=",
            "authorization: bearer",
            "ghp_",
            "gho_",
            "github_pat_",
            "sk-",
            "-----begin "
        )

        private val EXPORT_SECRET_REGEX =
            Regex("""(?i)\b(?:export\s+)?[A-Z0-9_]*(TOKEN|SECRET|KEY|PASSWORD)=""")

        fun normalize(raw: String): String =
            raw.replace("\r\n", "\n")
                .replace('\r', '\n')
                .filter { it != '\u0000' && it != '\u001B' }
                .trim()
                .take(MAX_COMMAND_LEN)

        fun containsSensitiveSecret(command: String): Boolean {
            val lower = command.lowercase()
            if (SECRET_SUBSTRINGS.any { lower.contains(it) }) return true
            return EXPORT_SECRET_REGEX.containsMatchIn(command)
        }

        fun deriveSnippetLabel(command: String): String {
            val firstLine = normalize(command)
                .substringBefore('\n')
                .trim()
                .replace(Regex("""\s+"""), " ")
            if (firstLine.isEmpty()) return "cmd"
            return if (firstLine.length <= 16) firstLine else firstLine.take(15).trimEnd() + "…"
        }

        fun decode(raw: String): CommandHistoryState {
            if (raw.isBlank()) return CommandHistoryState()
            val headerEnd = raw.indexOf('\n')
            if (headerEnd < 0 || raw.substring(0, headerEnd) != HEADER) {
                return CommandHistoryState()
            }
            val parsed = ArrayList<CommandHistoryEntry>()
            val seen = HashSet<String>()
            var pos = headerEnd + 1
            while (pos < raw.length && parsed.size < MAX_ENTRIES) {
                if (raw[pos] == '\n') {
                    pos++
                    continue
                }
                val colon = raw.indexOf(':', pos)
                if (colon <= pos) return CommandHistoryState()
                val len = raw.substring(pos, colon).toIntOrNull() ?: return CommandHistoryState()
                if (len < 0 || len > MAX_COMMAND_LEN) return CommandHistoryState()
                val cmdStart = colon + 1
                val cmdEnd = cmdStart + len
                if (cmdEnd >= raw.length || raw[cmdEnd] != '|') return CommandHistoryState()
                val cmd = raw.substring(cmdStart, cmdEnd)
                val tsStart = cmdEnd + 1
                val tsPipe = raw.indexOf('|', tsStart)
                if (tsPipe <= tsStart) return CommandHistoryState()
                val ts = raw.substring(tsStart, tsPipe).toLongOrNull() ?: return CommandHistoryState()
                val countStart = tsPipe + 1
                val lineEnd = raw.indexOf('\n', countStart).let { if (it < 0) raw.length else it }
                val count = raw.substring(countStart, lineEnd).toIntOrNull() ?: return CommandHistoryState()
                val clean = normalize(cmd)
                if (clean.length >= 2 && seen.add(clean) && !containsSensitiveSecret(clean)) {
                    parsed.add(CommandHistoryEntry(clean, ts, maxOf(1, count)))
                }
                pos = lineEnd + 1
            }
            return CommandHistoryState(parsed)
        }
    }
}
