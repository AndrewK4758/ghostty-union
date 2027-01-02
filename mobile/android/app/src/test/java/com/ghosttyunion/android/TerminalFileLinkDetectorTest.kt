package com.ghosttyunion.android

import com.ghosttyunion.android.model.RenderCell
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.ui.TerminalFileLinkDetector
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class TerminalFileLinkDetectorTest {
    private fun frameFromLines(lines: List<String>, cols: Int = 40): TerminalRenderFrame {
        val cells = mutableListOf<RenderCell>()
        lines.forEachIndexed { row, line ->
            line.forEachIndexed { col, ch ->
                if (col < cols && ch != ' ') {
                    cells.add(
                        RenderCell(
                            row = row,
                            col = col,
                            spanCols = 1,
                            styleFlags = 0,
                            fgArgb = 0xFFFFFFFF.toInt(),
                            bgArgb = 0xFF000000.toInt(),
                            text = ch.toString()
                        )
                    )
                }
            }
        }
        return TerminalRenderFrame(
            cols = cols,
            rows = maxOf(1, lines.size),
            defaultBgArgb = 0xFF000000.toInt(),
            defaultFgArgb = 0xFFFFFFFF.toInt(),
            cursorArgb = 0xFFFFFFFF.toInt(),
            cursorX = 0,
            cursorY = 0,
            cursorVisible = true,
            cursorStyle = 0,
            modeFlags = 0,
            cells = cells
        )
    }

    @Test
    fun detectsAbsoluteTildeRelativeFileUriAndBareKnownExtensions() {
        val absFrame = frameFromLines(listOf("open \"/tmp/report.html\","))
        assertEquals("/tmp/report.html", TerminalFileLinkDetector.extractFilePathAt(absFrame, 10, 0))
        assertEquals("report.html", TerminalFileLinkDetector.displayBasename("/tmp/report.html"))

        val tildeFrame = frameFromLines(listOf("saved ~/docs/summary.pdf."))
        assertEquals("~/docs/summary.pdf", TerminalFileLinkDetector.extractFilePathAt(tildeFrame, 10, 0))
        assertEquals("summary.pdf", TerminalFileLinkDetector.displayBasename("~/docs/summary.pdf"))

        val relFrame = frameFromLines(listOf("see (./report.html:12:3);"))
        assertEquals("./report.html:12:3", TerminalFileLinkDetector.extractFilePathAt(relFrame, 8, 0))
        assertEquals("report.html", TerminalFileLinkDetector.displayBasename("./report.html:12:3"))

        val uriFrame = frameFromLines(listOf("file:///tmp/a.pdf"))
        assertEquals("file:///tmp/a.pdf", TerminalFileLinkDetector.extractFilePathAt(uriFrame, 4, 0))
        assertEquals("a.pdf", TerminalFileLinkDetector.displayBasename("file:///tmp/a.pdf"))

        val bareFrame = frameFromLines(listOf("edited notes.md!"))
        assertEquals("notes.md", TerminalFileLinkDetector.extractFilePathAt(bareFrame, 9, 0))
        assertEquals("notes.md", TerminalFileLinkDetector.displayBasename("notes.md#L12-L20"))
    }

    @Test
    fun joinsSoftWrappedLinesAndIgnoresUrlsOrPlainWords() {
        val longPath = "/home/user/very/long/output/folder/report.html"
        val cols = 20
        val lines = longPath.chunked(cols)
        val wrapped = frameFromLines(lines, cols = cols)
        assertEquals(longPath, TerminalFileLinkDetector.extractFilePathAt(wrapped, 5, 0))
        assertEquals(longPath, TerminalFileLinkDetector.extractFilePathAt(wrapped, 5, 1))
        assertEquals(longPath, TerminalFileLinkDetector.extractFilePathAt(wrapped, 2, 2))

        val urlFrame = frameFromLines(listOf("https://example.com/report.html"))
        assertNull(TerminalFileLinkDetector.extractFilePathAt(urlFrame, 10, 0))

        val wordFrame = frameFromLines(listOf("hello world"))
        assertNull(TerminalFileLinkDetector.extractFilePathAt(wordFrame, 2, 0))
        assertNull(TerminalFileLinkDetector.extractFilePathAt(wordFrame, 5, 0))
    }
}
