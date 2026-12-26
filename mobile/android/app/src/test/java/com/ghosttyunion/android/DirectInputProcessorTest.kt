package com.ghosttyunion.android

import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.input.TextFieldValue
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.DirectInputAction
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.input.TerminalKeyEncoder
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class DirectInputProcessorTest {

    private fun assertResetToSentinel(value: TextFieldValue) {
        assertEquals(DirectInputProcessor.SENTINEL, value.text)
        assertEquals(TextRange(1), value.selection)
        assertNull(value.composition)
    }

    @Test
    fun emitsSingleTypedCharacterAndResetsSentinel() {
        val result = DirectInputProcessor.process(TextFieldValue("\u200Ba", TextRange(2)))
        assertEquals(DirectInputAction.Text("a"), result.action)
        assertResetToSentinel(result.value)
    }

    @Test
    fun emitsMultiCharCommitSymbolsAndUnicodeAndResetsSentinel() {
        val input = "\u200Bls -la | grep \"foo_1\" && echo ok!"
        val result = DirectInputProcessor.process(TextFieldValue(input, TextRange(input.length)))
        assertEquals(DirectInputAction.Text("ls -la | grep \"foo_1\" && echo ok!"), result.action)
        assertResetToSentinel(result.value)
    }

    @Test
    fun emitsBackspaceWhenSentinelIsDeletedToEmptyAndEncodesDelByte() {
        val result = DirectInputProcessor.process(TextFieldValue("", TextRange(0)))
        assertEquals(DirectInputAction.Backspace, result.action)
        assertResetToSentinel(result.value)

        val encoder = TerminalKeyEncoder()
        assertArrayEquals(byteArrayOf(0x7F), encoder.encodeAccessory(AccessoryKey.BACKSPACE))
        assertArrayEquals(byteArrayOf(0x0D), encoder.encodeAccessory(AccessoryKey.ENTER))
    }

    @Test
    fun normalizesLfAndCrlfNewlinesToSingleCr() {
        val lfResult = DirectInputProcessor.process(TextFieldValue("\u200Bls\n", TextRange(4)))
        assertEquals(DirectInputAction.Text("ls\r"), lfResult.action)
        assertResetToSentinel(lfResult.value)

        val crlfResult = DirectInputProcessor.process(TextFieldValue("\u200Bls\r\n", TextRange(5)))
        assertEquals(DirectInputAction.Text("ls\r"), crlfResult.action)
        assertResetToSentinel(crlfResult.value)
    }

    @Test
    fun treatsPureOrDuplicateSentinelsAsNoOpAndResetsSentinel() {
        val single = DirectInputProcessor.process(TextFieldValue("\u200B", TextRange(1)))
        assertEquals(DirectInputAction.None, single.action)
        assertResetToSentinel(single.value)

        val duplicate = DirectInputProcessor.process(TextFieldValue("\u200B\u200B", TextRange(2)))
        assertEquals(DirectInputAction.None, duplicate.action)
        assertResetToSentinel(duplicate.value)
    }

    @Test
    fun resetsMovedCursorSelectionAndStaleComposition() {
        val movedCursor = DirectInputProcessor.process(TextFieldValue("\u200B", TextRange(0)))
        assertEquals(DirectInputAction.None, movedCursor.action)
        assertResetToSentinel(movedCursor.value)

        val selected = DirectInputProcessor.process(TextFieldValue("\u200B", TextRange(0, 1)))
        assertEquals(DirectInputAction.None, selected.action)
        assertResetToSentinel(selected.value)

        val composingEmpty = DirectInputProcessor.process(
            TextFieldValue("\u200B", TextRange(1), composition = TextRange(0, 1))
        )
        assertEquals(DirectInputAction.None, composingEmpty.action)
        assertResetToSentinel(composingEmpty.value)
    }

    @Test
    fun stripsSentinelBeforeOrBetweenTypedCharacters() {
        val before = DirectInputProcessor.process(TextFieldValue("x\u200B", TextRange(1)))
        assertEquals(DirectInputAction.Text("x"), before.action)
        assertResetToSentinel(before.value)

        val middle = DirectInputProcessor.process(TextFieldValue("a\u200Bb", TextRange(3)))
        assertEquals(DirectInputAction.Text("ab"), middle.action)
        assertResetToSentinel(middle.value)
    }

    @Test
    fun worksWithStickyCtrlArmedOnceAndLocked() {
        val encoder = TerminalKeyEncoder()
        assertEquals(StickyCtrlState.ARMED_ONCE, encoder.tapCtrl())

        val ctrlCResult = DirectInputProcessor.process(TextFieldValue("\u200Bc", TextRange(2)))
        assertTrue(ctrlCResult.action is DirectInputAction.Text)
        val ctrlCText = (ctrlCResult.action as DirectInputAction.Text).text
        assertArrayEquals(byteArrayOf(0x03), encoder.encodeTextInput(ctrlCText))
        assertEquals(StickyCtrlState.OFF, encoder.ctrlState)
        assertResetToSentinel(ctrlCResult.value)

        assertEquals(StickyCtrlState.LOCKED, encoder.tapCtrl(doubleTap = true))
        val lockedC = (DirectInputProcessor.process(TextFieldValue("\u200Bc", TextRange(2))).action as DirectInputAction.Text).text
        val lockedD = (DirectInputProcessor.process(TextFieldValue("\u200Bd", TextRange(2))).action as DirectInputAction.Text).text
        assertArrayEquals(byteArrayOf(0x03), encoder.encodeTextInput(lockedC))
        assertEquals(StickyCtrlState.LOCKED, encoder.ctrlState)
        assertArrayEquals(byteArrayOf(0x04), encoder.encodeTextInput(lockedD))
        assertEquals(StickyCtrlState.LOCKED, encoder.ctrlState)
    }
}
