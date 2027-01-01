package com.ghosttyunion.android.ui

import com.ghosttyunion.android.model.TerminalRenderFrame

data class TerminalCellPos(val col: Int, val row: Int) : Comparable<TerminalCellPos> {
    override fun compareTo(other: TerminalCellPos): Int =
        if (row != other.row) row.compareTo(other.row) else col.compareTo(other.col)
}

data class TerminalSelection(
    val anchor: TerminalCellPos,
    val focus: TerminalCellPos
) {
    val start: TerminalCellPos get() = if (anchor <= focus) anchor else focus
    val end: TerminalCellPos get() = if (anchor <= focus) focus else anchor

    fun contains(col: Int, row: Int): Boolean {
        val pos = TerminalCellPos(col, row)
        return pos >= start && pos <= end
    }
}

/**
 * Pure-Kotlin terminal grid text selection and extraction over [TerminalRenderFrame].
 */
object TerminalTextExtractor {
    private fun rowTextMap(frame: TerminalRenderFrame, row: Int): Map<Int, String> {
        val map = HashMap<Int, String>()
        for (cell in frame.cells) {
            if (cell.row == row && cell.text.isNotEmpty()) {
                map[cell.col] = cell.text
            }
        }
        return map
    }

    private fun isWordChar(text: String): Boolean {
        if (text.isEmpty()) return false
        return text.all { !it.isWhitespace() && it != '|' && it != ',' && it != ';' && it != '(' && it != ')' && it != '[' && it != ']' && it != '{' && it != '}' && it != '"' && it != '\'' }
    }

    fun selectWordAt(frame: TerminalRenderFrame, col: Int, row: Int): TerminalSelection {
        val clampedRow = row.coerceIn(0, maxOf(0, frame.rows - 1))
        val clampedCol = col.coerceIn(0, maxOf(0, frame.cols - 1))
        val chars = rowTextMap(frame, clampedRow)
        val seed = chars[clampedCol].orEmpty()
        if (!isWordChar(seed)) {
            val p = TerminalCellPos(clampedCol, clampedRow)
            return TerminalSelection(p, p)
        }
        var startCol = clampedCol
        while (startCol > 0 && isWordChar(chars[startCol - 1].orEmpty())) {
            startCol--
        }
        var endCol = clampedCol
        while (endCol + 1 < frame.cols && isWordChar(chars[endCol + 1].orEmpty())) {
            endCol++
        }
        return TerminalSelection(
            anchor = TerminalCellPos(startCol, clampedRow),
            focus = TerminalCellPos(endCol, clampedRow)
        )
    }

    fun selectLineAt(frame: TerminalRenderFrame, row: Int): TerminalSelection {
        val clampedRow = row.coerceIn(0, maxOf(0, frame.rows - 1))
        return TerminalSelection(
            anchor = TerminalCellPos(0, clampedRow),
            focus = TerminalCellPos(maxOf(0, frame.cols - 1), clampedRow)
        )
    }

    fun selectAll(frame: TerminalRenderFrame): TerminalSelection = TerminalSelection(
        anchor = TerminalCellPos(0, 0),
        focus = TerminalCellPos(maxOf(0, frame.cols - 1), maxOf(0, frame.rows - 1))
    )

    fun extractSelectedText(frame: TerminalRenderFrame, selection: TerminalSelection): String {
        val s = selection.start
        val e = selection.end
        val minRow = s.row.coerceIn(0, maxOf(0, frame.rows - 1))
        val maxRow = e.row.coerceIn(0, maxOf(0, frame.rows - 1))

        val byRow = HashMap<Int, MutableMap<Int, Pair<String, Int>>>()
        for (cell in frame.cells) {
            if (cell.row in minRow..maxRow) {
                byRow.getOrPut(cell.row) { HashMap() }[cell.col] = cell.text to maxOf(1, cell.spanCols)
            }
        }

        val lines = ArrayList<String>(maxRow - minRow + 1)
        for (row in minRow..maxRow) {
            val rowStartCol = if (row == s.row) s.col.coerceIn(0, maxOf(0, frame.cols - 1)) else 0
            val rowEndCol = if (row == e.row) e.col.coerceIn(0, maxOf(0, frame.cols - 1)) else maxOf(0, frame.cols - 1)
            val rowCells = byRow[row]
            val sb = StringBuilder()
            var col = rowStartCol
            while (col <= rowEndCol) {
                val entry = rowCells?.get(col)
                if (entry != null && entry.first.isNotEmpty()) {
                    sb.append(entry.first)
                    col += entry.second
                } else {
                    sb.append(' ')
                    col++
                }
            }
            lines.add(sb.toString().trimEnd())
        }
        return lines.joinToString("\n").trimEnd('\n')
    }
}
