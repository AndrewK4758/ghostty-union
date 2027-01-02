package com.ghosttyunion.android.ui

import com.ghosttyunion.android.model.TerminalRenderFrame

object TerminalFileLinkDetector {
    private val KNOWN_EXTENSIONS = setOf(
        "html", "htm", "pdf", "png", "jpg", "jpeg", "webp", "gif", "svg",
        "md", "markdown", "txt", "log", "json", "csv", "xml", "toml",
        "yaml", "yml", "ini", "cfg", "conf", "sh", "bash", "zsh", "ps1",
        "py", "c", "cc", "cpp", "cxx", "h", "hh", "hpp", "kt", "kts",
        "java", "swift", "ts", "tsx", "js", "jsx", "rs", "go", "sql",
        "css", "diff", "patch", "mp4", "mp3", "zip"
    )

    private val LEADING_TRIM = charArrayOf('"', '\'', '`', '(', '[', '{', '<')
    private val TRAILING_TRIM = charArrayOf('"', '\'', '`', ')', ']', '}', '>', ',', ';', '.', '!', '?')

    fun extractFilePathAt(frame: TerminalRenderFrame, col: Int, row: Int): String? {
        if (frame.cols <= 0 || frame.rows <= 0) return null
        if (row !in 0 until frame.rows || col !in 0 until frame.cols) return null

        val grid = Array(frame.rows) { CharArray(frame.cols) { ' ' } }
        for (cell in frame.cells) {
            if (cell.row in 0 until frame.rows && cell.col in 0 until frame.cols && cell.text.isNotEmpty()) {
                grid[cell.row][cell.col] = cell.text[0]
            }
        }

        // Join contiguous soft-wrapped lines touching column edges.
        var startRow = row
        while (startRow > 0 && !grid[startRow - 1][frame.cols - 1].isWhitespace() &&
            !grid[startRow][0].isWhitespace()
        ) {
            startRow--
        }
        var endRow = row
        while (endRow + 1 < frame.rows && !grid[endRow][frame.cols - 1].isWhitespace() &&
            !grid[endRow + 1][0].isWhitespace()
        ) {
            endRow++
        }

        val combined = StringBuilder((endRow - startRow + 1) * frame.cols)
        for (r in startRow..endRow) {
            combined.append(grid[r])
        }
        val flatIdx = (row - startRow) * frame.cols + col
        if (flatIdx !in combined.indices || combined[flatIdx].isWhitespace()) return null

        var left = flatIdx
        while (left > 0 && !combined[left - 1].isWhitespace()) left--
        var right = flatIdx + 1
        while (right < combined.length && !combined[right].isWhitespace()) right++

        var token = combined.substring(left, right)
        while (token.isNotEmpty() && token.first() in LEADING_TRIM) token = token.substring(1)
        while (token.isNotEmpty() && token.last() in TRAILING_TRIM) token = token.dropLast(1)
        if (token.length < 2) return null

        val lower = token.lowercase()
        if (lower.startsWith("http://") || lower.startsWith("https://") ||
            lower.startsWith("mailto:") || lower.startsWith("ghostty-union://")
        ) {
            return null
        }

        if (lower.startsWith("file://")) return token

        // Strip trailing :line[:col] or #L<line> strictly for classification; preserve raw token for daemon.
        val probe = stripLineSuffix(token)
        if (probe.isEmpty()) return null
        if (probe.startsWith("/") || probe.startsWith("~/") ||
            probe.startsWith("./") || probe.startsWith("../")
        ) {
            return if (probe.length >= 2) token else null
        }

        val base = probe.substringAfterLast('/')
        val dot = base.lastIndexOf('.')
        if (dot > 0 && dot < base.lastIndex) {
            val ext = base.substring(dot + 1).lowercase()
            if (ext in KNOWN_EXTENSIONS) {
                return token
            }
        }
        return null
    }

    fun displayBasename(rawPath: String): String {
        val noScheme = if (rawPath.lowercase().startsWith("file://")) {
            rawPath.substring(7).substringAfter('/')
        } else {
            rawPath
        }
        return stripLineSuffix(noScheme).substringAfterLast('/').substringAfterLast('\\')
            .ifBlank { rawPath }
    }

    private fun stripLineSuffix(path: String): String {
        val hashIdx = path.lastIndexOf("#L")
        if (hashIdx > 0) {
            val tail = path.substring(hashIdx + 2)
            if (tail.isNotEmpty() && tail.all { it.isDigit() || it == 'C' || it == '-' || it == 'L' }) {
                return path.substring(0, hashIdx)
            }
        }
        var end = path.length
        fun stripDigits(): Boolean {
            val colon = path.lastIndexOf(':', end - 1)
            if (colon <= 1) return false
            val seg = path.substring(colon + 1, end)
            if (seg.isEmpty() || !seg.all { it in '0'..'9' }) return false
            end = colon
            return true
        }
        if (end > 2 && stripDigits()) {
            if (end > 2) stripDigits()
            return path.substring(0, end)
        }
        return path
    }
}
