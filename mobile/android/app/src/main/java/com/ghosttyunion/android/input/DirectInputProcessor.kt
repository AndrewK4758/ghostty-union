package com.ghosttyunion.android.input

import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.input.TextFieldValue

sealed interface DirectInputAction {
    data object None : DirectInputAction
    data object Backspace : DirectInputAction
    data class Text(val text: String) : DirectInputAction
}

data class DirectInputResult(
    val value: TextFieldValue,
    val action: DirectInputAction
)

/**
 * Sentinel-backed direct input processor for Compose text fields.
 *
 * Keeping a zero-width space ("\u200B") as the resting field text ensures soft keyboards
 * such as Gboard always have a character to delete, turning soft Backspace into an empty
 * string callback instead of a dropped no-op.
 */
object DirectInputProcessor {
    const val SENTINEL: String = "\u200B"

    fun initialValue(): TextFieldValue = TextFieldValue(
        text = SENTINEL,
        selection = TextRange(SENTINEL.length),
        composition = null
    )

    fun process(next: TextFieldValue): DirectInputResult {
        val reset = initialValue()
        if (next.text.isEmpty()) {
            return DirectInputResult(value = reset, action = DirectInputAction.Backspace)
        }
        val cleaned = next.text
            .replace(SENTINEL, "")
            .replace("\r\n", "\r")
            .replace('\n', '\r')
        if (cleaned.isEmpty()) {
            return DirectInputResult(value = reset, action = DirectInputAction.None)
        }
        return DirectInputResult(value = reset, action = DirectInputAction.Text(cleaned))
    }
}
