package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.Send
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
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
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.TextFieldValue
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.PromptInputController
import com.ghosttyunion.android.input.QuickKeyItem
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.StickyAltState
import com.ghosttyunion.android.input.StickyCtrlState

@Composable
private fun InputModeChip(
    bufferedPromptMode: Boolean,
    onToggle: () -> Unit
) {
    val bg = if (bufferedPromptMode) Color(0xFF28344B) else Color(0xFF242A36)
    val border = if (bufferedPromptMode) Color(0xFF47608E) else Color(0xFF343E52)
    val fg = if (bufferedPromptMode) Color(0xFF93C5FD) else Color(0xFFD1D5DB)
    val weight = if (bufferedPromptMode) FontWeight.SemiBold else FontWeight.Medium
    Surface(
        color = bg,
        shape = RoundedCornerShape(10.dp),
        border = BorderStroke(1.dp, border),
        modifier = Modifier
            .height(40.dp)
            .clickable(onClick = onToggle)
    ) {
        Box(
            contentAlignment = Alignment.Center,
            modifier = Modifier.padding(horizontal = 9.dp)
        ) {
            Text(
                text = PromptInputController.modeChipLabel(bufferedPromptMode),
                color = fg,
                fontSize = 11.sp,
                fontWeight = weight,
                maxLines = 1
            )
        }
    }
}

@Composable
internal fun DirectInputStrip(
    value: TextFieldValue,
    placeholder: String,
    focusRequester: FocusRequester,
    onValueChange: (TextFieldValue) -> Unit,
    onAccessoryKey: (AccessoryKey) -> Unit,
    onToggleMode: () -> Unit
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF161A22))
            .padding(horizontal = 8.dp, vertical = 4.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        InputModeChip(bufferedPromptMode = false, onToggle = onToggleMode)
        Spacer(Modifier.width(6.dp))
        Box(
            modifier = Modifier.weight(1f),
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
                        .padding(horizontal = 16.dp)
                )
            }
        }
    }
}

@Composable
internal fun InlinePromptBar(
    text: String,
    placeholder: String,
    canSend: Boolean,
    focusRequester: FocusRequester,
    onTextChange: (String) -> Unit,
    onSend: () -> Unit,
    onClear: () -> Unit,
    onToggleMode: () -> Unit
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF161A22))
            .padding(horizontal = 8.dp, vertical = 4.dp),
        verticalAlignment = Alignment.Bottom
    ) {
        InputModeChip(bufferedPromptMode = true, onToggle = onToggleMode)
        Spacer(Modifier.width(6.dp))
        OutlinedTextField(
            value = text,
            onValueChange = onTextChange,
            minLines = 1,
            maxLines = 4,
            keyboardOptions = KeyboardOptions(
                capitalization = KeyboardCapitalization.None,
                autoCorrectEnabled = true,
                keyboardType = KeyboardType.Text,
                imeAction = ImeAction.Default
            ),
            placeholder = {
                Text(
                    text = placeholder,
                    color = Color(0xFF9AA4B2),
                    fontSize = 12.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            },
            trailingIcon = if (text.isNotEmpty()) {
                {
                    IconButton(onClick = onClear) {
                        Icon(
                            imageVector = Icons.Rounded.Close,
                            contentDescription = "Clear prompt",
                            tint = Color(0xFF9AA4B2),
                            modifier = Modifier.size(18.dp)
                        )
                    }
                }
            } else {
                null
            },
            modifier = Modifier
                .weight(1f)
                .focusRequester(focusRequester)
        )
        Spacer(Modifier.width(6.dp))
        val sendBg = if (canSend) SolarAccent else Color(0xFF242A36)
        val sendTint = if (canSend) Color(0xFF111318) else Color(0xFF6B7280)
        Surface(
            color = sendBg,
            shape = RoundedCornerShape(10.dp),
            modifier = Modifier
                .size(42.dp)
                .then(if (canSend) Modifier.clickable(onClick = onSend) else Modifier)
        ) {
            Box(contentAlignment = Alignment.Center) {
                Icon(
                    imageVector = Icons.AutoMirrored.Rounded.Send,
                    contentDescription = "Send prompt",
                    tint = sendTint,
                    modifier = Modifier.size(20.dp)
                )
            }
        }
    }
}

@Composable
internal fun ThumbAccessoryBar(
    ctrlState: StickyCtrlState,
    altState: StickyAltState = StickyAltState.OFF,
    stripConfig: QuickKeyStripConfig = QuickKeyStripConfig.defaultConfig(),
    onTapCtrl: () -> Unit,
    onTapAlt: () -> Unit = {},
    onAccessoryKey: (AccessoryKey) -> Unit,
    onSnippet: (text: String, sendEnter: Boolean) -> Unit = { _, _ -> },
    onPasteClipboard: () -> Unit,
    onToggleKeyboard: () -> Unit = {},
    onCustomizeStrip: () -> Unit = {}
) {
    val ctrlColor = when (ctrlState) {
        StickyCtrlState.OFF -> Color(0xFF242A36)
        StickyCtrlState.ARMED_ONCE -> Color(0xFFB45309)
        StickyCtrlState.LOCKED -> Color(0xFFDC2626)
    }
    val altColor = when (altState) {
        StickyAltState.OFF -> Color(0xFF242A36)
        StickyAltState.ARMED_ONCE -> Color(0xFFB45309)
        StickyAltState.LOCKED -> Color(0xFFDC2626)
    }
    LazyRow(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF141820))
            .padding(horizontal = 6.dp, vertical = 6.dp),
        horizontalArrangement = Arrangement.spacedBy(5.dp)
    ) {
        items(stripConfig.items, key = { it.id }) { item ->
            when (item) {
                is QuickKeyItem.BuiltIn -> when (item.id) {
                    QuickKeyStripConfig.ID_KEYBOARD -> AccKeyButton("⌨", onClick = onToggleKeyboard)
                    QuickKeyStripConfig.ID_CTRL -> AccKeyButton(
                        label = if (ctrlState == StickyCtrlState.LOCKED) "CTRL*" else "Ctrl",
                        bgColor = ctrlColor,
                        onClick = onTapCtrl
                    )
                    QuickKeyStripConfig.ID_ALT -> AccKeyButton(
                        label = if (altState == StickyAltState.LOCKED) "ALT*" else "Alt",
                        bgColor = altColor,
                        onClick = onTapAlt
                    )
                    QuickKeyStripConfig.ID_PASTE -> AccKeyButton("Paste", onClick = onPasteClipboard)
                    else -> {
                        val spec = QuickKeyStripConfig.ALL_BUILT_IN_BY_ID[item.id]
                        val key = spec?.accessoryKey
                        if (spec != null && key != null) {
                            AccKeyButton(spec.label) { onAccessoryKey(key) }
                        }
                    }
                }
                is QuickKeyItem.Snippet -> AccKeyButton(
                    label = item.label,
                    bgColor = Color(0xFF28344B),
                    onClick = { onSnippet(item.text, item.sendEnter) }
                )
            }
        }
        item(key = "__customize__") {
            AccKeyButton("✎", bgColor = Color(0xFF1E2430), onClick = onCustomizeStrip)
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
