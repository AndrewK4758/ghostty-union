package com.ghosttyunion.android

import com.ghosttyunion.android.model.RenderCell
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.ui.TerminalCellPos
import com.ghosttyunion.android.ui.TerminalSelection
import com.ghosttyunion.android.ui.TerminalTextExtractor
import org.junit.Assert.assertEquals
import org.junit.Test

class TerminalTextSelectionTest {

    private fun frameFromLines(lines: List<String>, cols: Int = 20): TerminalRenderFrame {
        val cells = ArrayList<RenderCell>()
        for ((r, line) in lines.withIndex()) {
            for ((c, ch) in line.withIndex()) {
                cells.add(
                    RenderCell(
                        row = r,
                        col = c,
                        spanCols = 1,
                        styleFlags = 0,
                        fgArgb = 0xFFFFFFFF.toInt(),
                        bgArgb = 0xFF000000.toInt(),
                        text = ch.toString()
                    )
                )
            }
        }
        return TerminalRenderFrame(
            cols = cols,
            rows = maxOf(1, lines.size),
            defaultBgArgb = 0xFF000000.toInt(),
            defaultFgArgb = 0xFFFFFFFF.toInt(),
            cursorArgb = 0xFFF5A97F.toInt(),
            cursorX = 0,
            cursorY = 0,
            cursorVisible = true,
            cursorStyle = 0,
            cells = cells
        )
    }

    @Test
    fun selectsWordAndExtractsMultiLineAndHandlesWideCells() {
        val frame = frameFromLines(
            listOf(
                "git status --short",
                " M src/main.kt"
            )
        )
        val word = TerminalTextExtractor.selectWordAt(frame, 6, 0)
        assertEquals("status", TerminalTextExtractor.extractSelectedText(frame, word))

        val line0 = TerminalTextExtractor.selectLineAt(frame, 0)
        assertEquals("git status --short", TerminalTextExtractor.extractSelectedText(frame, line0))

        // Reverse anchor/focus normalizes cleanly across rows.
        val multi = TerminalSelection(TerminalCellPos(6, 1), TerminalCellPos(4, 0))
        assertEquals("status --short\n M src/", TerminalTextExtractor.extractSelectedText(frame, multi))

        // Wide glyph occupying 2 columns skips continuation cell cleanly.
        val wideFrame = TerminalRenderFrame(
            cols = 6,
            rows = 1,
            defaultBgArgb = 0,
            defaultFgArgb = 0,
            cursorArgb = 0,
            cursorX = 0,
            cursorY = 0,
            cursorVisible = false,
            cursorStyle = 0,
            cells = listOf(
                RenderCell(0, 0, 2, 0, 0, 0, "界"),
                RenderCell(0, 2, 1, 0, 0, 0, "!")
            )
        )
        val all = TerminalTextExtractor.selectAll(wideFrame)
        assertEquals("界!", TerminalTextExtractor.extractSelectedText(wideFrame, all))
    }
}
