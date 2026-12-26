package com.ghosttyunion.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isAltPressed
import androidx.compose.ui.input.key.isMetaPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.StickyCtrlState

@Composable
internal fun DirectInputStrip(
    value: TextFieldValue,
    placeholder: String,
    focusRequester: FocusRequester,
    onValueChange: (TextFieldValue) -> Unit,
    onAccessoryKey: (AccessoryKey) -> Unit
) {
    Box(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF161A22)),
        contentAlignment = Alignment.CenterStart
    ) {
        OutlinedTextField(
            value = value,
            onValueChange = onValueChange,
            singleLine = true,
            keyboardOptions = KeyboardOptions(
                autoCorrectEnabled = false,
                capitalization = KeyboardCapitalization.None,
                keyboardType = KeyboardType.Ascii,
                imeAction = ImeAction.Send
            ),
            keyboardActions = KeyboardActions(
                onSend = { onAccessoryKey(AccessoryKey.ENTER) },
                onDone = { onAccessoryKey(AccessoryKey.ENTER) }
            ),
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 8.dp, vertical = 4.dp)
                .focusRequester(focusRequester)
                .onPreviewKeyEvent { event ->
                    if (event.type == KeyEventType.KeyDown &&
                        !event.isAltPressed &&
                        !event.isMetaPressed
                    ) {
                        when (event.key) {
                            Key.Backspace -> {
                                onAccessoryKey(AccessoryKey.BACKSPACE)
                                true
                            }
                            Key.Enter, Key.NumPadEnter -> {
                                onAccessoryKey(AccessoryKey.ENTER)
                                true
                            }
                            else -> false
                        }
                    } else {
                        false
                    }
                }
        )
        // Material 3 hides OutlinedTextField's placeholder whenever value.text is non-empty,
        // which would suppress the hint while the zero-width sentinel sits in the field.
        if (value.text == DirectInputProcessor.SENTINEL && value.composition == null) {
            Text(
                text = placeholder,
                color = Color(0xFF9AA4B2),
                fontSize = 12.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 24.dp)
            )
        }
    }
}

@Composable
internal fun MultilinePromptComposer(
    text: String,
    focusRequester: FocusRequester,
    onTextChange: (String) -> Unit,
    onSend: () -> Unit,
    onClear: () -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF1A1F2B))
            .padding(8.dp)
    ) {
        OutlinedTextField(
            value = text,
            onValueChange = onTextChange,
            minLines = 2,
            maxLines = 5,
            keyboardOptions = KeyboardOptions(
                capitalization = KeyboardCapitalization.Sentences,
                autoCorrectEnabled = true
            ),
            placeholder = { Text("Multiline prompt (IME, autocorrect & voice-to-text)...") },
            modifier = Modifier
                .fillMaxWidth()
                .focusRequester(focusRequester)
        )
        Spacer(Modifier.height(6.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.End
        ) {
            TextButton(onClick = onClear) { Text("Clear") }
            Spacer(Modifier.width(8.dp))
            Button(onClick = onSend) { Text("Send Prompt") }
        }
    }
}

@Composable
internal fun ThumbAccessoryBar(
    ctrlState: StickyCtrlState,
    composerOpen: Boolean,
    onTapCtrl: () -> Unit,
    onAccessoryKey: (AccessoryKey) -> Unit,
    onPasteClipboard: () -> Unit,
    onToggleComposer: () -> Unit,
    onToggleKeyboard: () -> Unit = {}
) {
    val ctrlColor = when (ctrlState) {
        StickyCtrlState.OFF -> Color(0xFF242A36)
        StickyCtrlState.ARMED_ONCE -> Color(0xFFB45309)
        StickyCtrlState.LOCKED -> Color(0xFFDC2626)
    }
    LazyRow(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF141820))
            .padding(horizontal = 6.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(5.dp)
    ) {
        item { AccKeyButton("⌨", onClick = onToggleKeyboard) }
        item { AccKeyButton("Esc") { onAccessoryKey(AccessoryKey.ESC) } }
        item { AccKeyButton("Tab") { onAccessoryKey(AccessoryKey.TAB) } }
        item {
            AccKeyButton(
                label = if (ctrlState == StickyCtrlState.LOCKED) "CTRL*" else "Ctrl",
                bgColor = ctrlColor,
                onClick = onTapCtrl
            )
        }
        item { AccKeyButton("⌫") { onAccessoryKey(AccessoryKey.BACKSPACE) } }
        item { AccKeyButton("↵") { onAccessoryKey(AccessoryKey.ENTER) } }
        item { AccKeyButton("←") { onAccessoryKey(AccessoryKey.ARROW_LEFT) } }
        item { AccKeyButton("↓") { onAccessoryKey(AccessoryKey.ARROW_DOWN) } }
        item { AccKeyButton("↑") { onAccessoryKey(AccessoryKey.ARROW_UP) } }
        item { AccKeyButton("→") { onAccessoryKey(AccessoryKey.ARROW_RIGHT) } }
        item { AccKeyButton("PgUp") { onAccessoryKey(AccessoryKey.PAGE_UP) } }
        item { AccKeyButton("PgDn") { onAccessoryKey(AccessoryKey.PAGE_DOWN) } }
        item { AccKeyButton("Paste", onClick = onPasteClipboard) }
        item {
            AccKeyButton(
                label = if (composerOpen) "Keys" else "Compose",
                bgColor = if (composerOpen) Color(0xFF2563EB) else Color(0xFF242A36),
                onClick = onToggleComposer
            )
        }
    }
}

@Composable
private fun AccKeyButton(
    label: String,
    bgColor: Color = Color(0xFF242A36),
    onClick: () -> Unit
) {
    Button(
        onClick = onClick,
        shape = RoundedCornerShape(8.dp),
        colors = ButtonDefaults.buttonColors(containerColor = bgColor, contentColor = Color.White),
        contentPadding = PaddingValues(horizontal = 11.dp, vertical = 6.dp),
        modifier = Modifier.height(38.dp)
    ) {
        Text(text = label, fontSize = 12.sp, fontFamily = FontFamily.Monospace)
    }
}
