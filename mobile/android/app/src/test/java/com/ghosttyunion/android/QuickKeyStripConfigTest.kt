package com.ghosttyunion.android

import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.QuickKeyItem
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.StickyAltState
import com.ghosttyunion.android.input.TerminalKeyEncoder
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class QuickKeyStripConfigTest {

    @Test
    fun roundTripsToggleReorderAndSanitizedSnippets() {
        var cfg = QuickKeyStripConfig.defaultConfig()
        assertTrue(cfg.items.any { it is QuickKeyItem.BuiltIn && it.id == QuickKeyStripConfig.ID_ALT })

        cfg = cfg.withBuiltInEnabled(QuickKeyStripConfig.ID_CTRL_C, true)
        cfg = cfg.withBuiltInEnabled(QuickKeyStripConfig.ID_PGUP, false)
        cfg = cfg.withItemMoved(1, 1)
        cfg = cfg.withSnippetAdded("gs\n", "git status\u0000", sendEnter = true)

        val encoded = cfg.encode()
        val decoded = QuickKeyStripConfig.decode(encoded)
        assertEquals(cfg.items, decoded.items)
        assertFalse(decoded.items.any { it is QuickKeyItem.BuiltIn && it.id == QuickKeyStripConfig.ID_PGUP })
        val snip = decoded.items.filterIsInstance<QuickKeyItem.Snippet>().single()
        assertEquals("gs", snip.label)
        assertEquals("git status", snip.text)
        assertTrue(snip.sendEnter)

        // Corrupt input falls back safely to defaults.
        assertEquals(QuickKeyStripConfig.defaultConfig(), QuickKeyStripConfig.decode("garbage"))
    }

    @Test
    fun stickyAltPrefixesEscapeForTextAndAccessoryKeys() {
        val enc = TerminalKeyEncoder()
        assertEquals(StickyAltState.ARMED_ONCE, enc.tapAlt())
        assertArrayEquals("\u001Bf".toByteArray(), enc.encodeTextInput("f"))
        assertEquals(StickyAltState.OFF, enc.altState)

        assertEquals(StickyAltState.LOCKED, enc.tapAlt(doubleTap = true))
        assertArrayEquals("\u001B\u001B[D".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_LEFT))
        assertEquals(StickyAltState.LOCKED, enc.altState)
        assertEquals(StickyAltState.OFF, enc.tapAlt())

        assertArrayEquals(byteArrayOf(0x03), enc.encodeAccessory(AccessoryKey.CTRL_C))
        assertArrayEquals(byteArrayOf(0x04), enc.encodeAccessory(AccessoryKey.CTRL_D))
        assertArrayEquals("|".toByteArray(), enc.encodeAccessory(AccessoryKey.PIPE))
    }
}
