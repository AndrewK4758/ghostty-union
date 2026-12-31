package com.ghosttyunion.android

import com.ghosttyunion.android.ui.TerminalTypeface
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class NerdFontAssetTest {
    private val assetsDir = File("src/main/assets")

    private val bmpRequiredGlyphs = listOf(
        0x0041 to "ASCII 'A'",
        0xE0B0 to "Powerline right arrow",
        0xE0A0 to "Powerline git branch",
        0xF115 to "Font Awesome folder-open",
        0xF09B to "Font Awesome GitHub"
    )

    private val plane15RequiredGlyphs = listOf(
        0xF024B to "Material Design folder",
        0xF0318 to "Material Design icon U+F0318"
    )

    @Test
    fun regularAndBoldAssetsContainRequiredBmpAndPlane15Glyphs() {
        val fontPaths = listOf(
            TerminalTypeface.REGULAR_ASSET_PATH,
            TerminalTypeface.BOLD_ASSET_PATH
        )
        for (relPath in fontPaths) {
            val fontFile = File(assetsDir, relPath)
            assertTrue("Missing font asset at ${fontFile.path}", fontFile.isFile)
            assertTrue("Empty font asset at ${fontFile.path}", fontFile.length() > 0L)

            val cmap = parseCmapTables(fontFile.readBytes())
            assertTrue("$relPath must include cmap format 4 subtable", cmap.hasFormat4)
            assertTrue("$relPath must include cmap format 12 subtable", cmap.hasFormat12)

            for ((cp, label) in bmpRequiredGlyphs) {
                val gid4 = cmap.lookupFormat4(cp)
                val gid12 = cmap.lookupFormat12(cp)
                assertTrue(
                    "$relPath missing BMP glyph $label (U+${cp.toString(16).uppercase()}) in format 4",
                    gid4 != 0
                )
                assertEquals(
                    "$relPath format 4/12 mismatch for $label (U+${cp.toString(16).uppercase()})",
                    gid4,
                    gid12
                )
            }

            for ((cp, label) in plane15RequiredGlyphs) {
                val gid12 = cmap.lookupFormat12(cp)
                assertTrue(
                    "$relPath missing Plane-15 glyph $label (U+${cp.toString(16).uppercase()}) in format 12",
                    gid12 != 0
                )
            }
        }
    }

    @Test
    fun silOpenFontLicenseAssetIsBundledAndNonEmpty() {
        val licenseFile = File(assetsDir, "fonts/OFL-FiraCode-NerdFont.txt")
        assertTrue("Missing OFL attribution at ${licenseFile.path}", licenseFile.isFile)
        val text = licenseFile.readText(Charsets.UTF_8)
        assertTrue("OFL attribution must be non-empty", text.isNotBlank())
        assertTrue("OFL attribution must identify SIL OFL 1.1", text.contains("SIL OPEN FONT LICENSE Version 1.1"))
        assertTrue("OFL attribution must credit Fira Code authors", text.contains("Fira Code Project Authors"))
        assertTrue("OFL attribution must credit Nerd Fonts", text.contains("Nerd Fonts"))
    }

    private data class ParsedCmap(
        val buf: ByteBuffer,
        val format4Offset: Int?,
        val format12Offset: Int?
    ) {
        val hasFormat4: Boolean get() = format4Offset != null
        val hasFormat12: Boolean get() = format12Offset != null

        fun lookupFormat4(codepoint: Int): Int {
            val pos = format4Offset ?: return 0
            if (codepoint !in 0..0xFFFF || pos + 16 > buf.capacity()) return 0
            val segCount = (buf.getShort(pos + 6).toInt() and 0xFFFF) / 2
            val endCodesPos = pos + 14
            val startCodesPos = endCodesPos + 2 * segCount + 2
            val idDeltasPos = startCodesPos + 2 * segCount
            val idRangeOffsetsPos = idDeltasPos + 2 * segCount
            if (idRangeOffsetsPos + 2 * segCount > buf.capacity()) return 0

            for (i in 0 until segCount) {
                val endCode = buf.getShort(endCodesPos + 2 * i).toInt() and 0xFFFF
                if (codepoint > endCode) continue
                val startCode = buf.getShort(startCodesPos + 2 * i).toInt() and 0xFFFF
                if (codepoint < startCode) return 0
                val idDelta = buf.getShort(idDeltasPos + 2 * i).toInt()
                val rangeOffPos = idRangeOffsetsPos + 2 * i
                val rangeOff = buf.getShort(rangeOffPos).toInt() and 0xFFFF
                return if (rangeOff == 0) {
                    (codepoint + idDelta) and 0xFFFF
                } else {
                    val glyphOffset = rangeOffPos + rangeOff + 2 * (codepoint - startCode)
                    if (glyphOffset + 2 > buf.capacity()) return 0
                    val glyphId = buf.getShort(glyphOffset).toInt() and 0xFFFF
                    if (glyphId == 0) 0 else (glyphId + idDelta) and 0xFFFF
                }
            }
            return 0
        }

        fun lookupFormat12(codepoint: Int): Int {
            val pos = format12Offset ?: return 0
            if (codepoint !in 0..0x10FFFF || pos + 16 > buf.capacity()) return 0
            val numGroups = buf.getInt(pos + 12).toLong() and 0xFFFFFFFFL
            val groupsPos = pos + 16
            var lo = 0L
            var hi = numGroups - 1L
            while (lo <= hi) {
                val mid = (lo + hi) ushr 1
                val entryPos = groupsPos + (mid * 12L).toInt()
                if (entryPos < 0 || entryPos + 12 > buf.capacity()) return 0
                val startChar = buf.getInt(entryPos).toLong() and 0xFFFFFFFFL
                val endChar = buf.getInt(entryPos + 4).toLong() and 0xFFFFFFFFL
                val cp = codepoint.toLong()
                when {
                    cp < startChar -> hi = mid - 1L
                    cp > endChar -> lo = mid + 1L
                    else -> {
                        val startGlyphId = buf.getInt(entryPos + 8).toLong() and 0xFFFFFFFFL
                        return (startGlyphId + (cp - startChar)).toInt()
                    }
                }
            }
            return 0
        }
    }

    private fun parseCmapTables(bytes: ByteArray): ParsedCmap {
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.BIG_ENDIAN)
        require(bytes.size >= 12) { "Truncated SFNT header" }
        val sfntVersion = buf.getInt(0)
        require(sfntVersion == 0x00010000 || sfntVersion == 0x4F54544F) {
            "Unsupported SFNT version: 0x${sfntVersion.toString(16)}"
        }
        val numTables = buf.getShort(4).toInt() and 0xFFFF
        var cmapOffset = -1
        for (i in 0 until numTables) {
            val recPos = 12 + i * 16
            require(recPos + 16 <= bytes.size) { "Truncated table directory" }
            val tag = String(bytes, recPos, 4, Charsets.US_ASCII)
            if (tag == "cmap") {
                cmapOffset = buf.getInt(recPos + 8)
                break
            }
        }
        require(cmapOffset >= 0 && cmapOffset + 4 <= bytes.size) { "Missing cmap table" }

        val numSubtables = buf.getShort(cmapOffset + 2).toInt() and 0xFFFF
        var format4Offset: Int? = null
        var format12Offset: Int? = null
        for (i in 0 until numSubtables) {
            val recPos = cmapOffset + 4 + i * 8
            require(recPos + 8 <= bytes.size) { "Truncated cmap encoding record" }
            val platformId = buf.getShort(recPos).toInt() and 0xFFFF
            val encodingId = buf.getShort(recPos + 2).toInt() and 0xFFFF
            val subtableOff = cmapOffset + buf.getInt(recPos + 4)
            if (subtableOff + 2 > bytes.size) continue
            val format = buf.getShort(subtableOff).toInt() and 0xFFFF
            val isUnicodeBmp = (platformId == 3 && encodingId == 1) || (platformId == 0 && encodingId == 3)
            val isUnicodeFull = (platformId == 3 && encodingId == 10) || (platformId == 0 && encodingId == 4)
            if (isUnicodeBmp && format == 4 && format4Offset == null) {
                format4Offset = subtableOff
            } else if (isUnicodeFull && format == 12 && format12Offset == null) {
                format12Offset = subtableOff
            }
        }
        return ParsedCmap(buf, format4Offset, format12Offset)
    }
}
