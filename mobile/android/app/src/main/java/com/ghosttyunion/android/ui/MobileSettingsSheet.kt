package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.BottomSheetDefaults
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.QuickKeyItem
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.TerminalDisplaySettings
import kotlin.math.abs
import kotlin.math.roundToInt

@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
fun MobileSettingsSheet(
    allowScreenshots: Boolean,
    onAllowScreenshotsChange: (Boolean) -> Unit,
    notificationSettings: NotificationSettings = NotificationSettings(),
    onNotificationSettingsChange: (NotificationSettings) -> Unit = {},
    displaySettings: TerminalDisplaySettings = TerminalDisplaySettings(),
    zoomFactor: Float = 1f,
    quickKeyStripConfig: QuickKeyStripConfig = QuickKeyStripConfig.defaultConfig(),
    accessoryBarMode: AccessoryBarMode = AccessoryBarMode.KEYS,
    recordCommandHistory: Boolean = true,
    commandHistoryCount: Int = 0,
    onQuickKeyStripConfigChange: (QuickKeyStripConfig) -> Unit = {},
    onAccessoryBarModeChange: (AccessoryBarMode) -> Unit = {},
    onRecordCommandHistoryChange: (Boolean) -> Unit = {},
    onClearCommandHistory: () -> Unit = {},
    onFitWidthChange: (Boolean) -> Unit = {},
    onMinColumnsChange: (Int) -> Unit = {},
    onFontSizeDpChange: (Float) -> Unit = {},
    onResetZoom: () -> Unit = {},
    onDismiss: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var snippetLabel by remember { mutableStateOf("") }
    var snippetText by remember { mutableStateOf("") }
    var snippetSendEnter by remember { mutableStateOf(false) }
    val switchColors = SwitchDefaults.colors(
        checkedThumbColor = Color(0xFF111318),
        checkedTrackColor = SolarAccent,
        uncheckedThumbColor = Color(0xFF9AA4B2),
        uncheckedTrackColor = Color(0xFF2B3242)
    )

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = Color(0xFF1A1E27),
        contentColor = Color(0xFFE6E9EF),
        dragHandle = { BottomSheetDefaults.DragHandle(color = Color(0xFF4B5565)) }
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(bottom = 20.dp)
        ) {
            Text(
                text = "Settings",
                color = Color.White,
                fontSize = 16.sp,
                fontWeight = FontWeight.SemiBold,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)
            )
            HorizontalDivider(color = Color(0xFF2A3140))

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable { onAllowScreenshotsChange(!allowScreenshots) }
                    .heightIn(min = 56.dp)
                    .padding(horizontal = 16.dp, vertical = 14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = "Allow screenshots",
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.Medium
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = "Off by default for security. Enabling this allows Android screenshots, " +
                            "screen recordings, and app-switcher (Recents) thumbnails to capture " +
                            "live terminal output and pairing screens.",
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp,
                        lineHeight = 17.sp
                    )
                }
                Spacer(Modifier.width(12.dp))
                Switch(
                    checked = allowScreenshots,
                    onCheckedChange = onAllowScreenshotsChange,
                    colors = switchColors
                )
            }

            HorizontalDivider(color = Color(0xFF2A3140))

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable { onFitWidthChange(!displaySettings.fitWidth) }
                    .heightIn(min = 56.dp)
                    .padding(horizontal = 16.dp, vertical = 14.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = "Fit width to screen",
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.Medium
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = "Automatically scale text so minimum columns fit cleanly across " +
                            "portrait screens without wrapping prompts.",
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp,
                        lineHeight = 17.sp
                    )
                }
                Spacer(Modifier.width(12.dp))
                Switch(
                    checked = displaySettings.fitWidth,
                    onCheckedChange = onFitWidthChange,
                    colors = switchColors
                )
            }

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp)
            ) {
                Text(
                    text = "Minimum columns",
                    color = Color.White,
                    fontSize = 14.sp,
                    fontWeight = FontWeight.Medium
                )
                Spacer(Modifier.height(8.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    for (option in MobileUiPreferences.MIN_COLUMN_OPTIONS) {
                        val selected = displaySettings.minColumns == option
                        val label = if (option == 0) "Auto" else option.toString()
                        Surface(
                            color = if (selected) Color(0xFF3A2D1E) else Color(0xFF242B3A),
                            shape = RoundedCornerShape(10.dp),
                            border = BorderStroke(
                                1.dp,
                                if (selected) SolarAccent else Color(0xFF343E52)
                            ),
                            modifier = Modifier
                                .weight(1f)
                                .clickable { onMinColumnsChange(option) }
                        ) {
                            Text(
                                text = label,
                                color = if (selected) SolarAccent else Color(0xFFE6E9EF),
                                fontSize = 13.sp,
                                fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                modifier = Modifier
                                    .padding(vertical = 9.dp)
                                    .fillMaxWidth(),
                                textAlign = androidx.compose.ui.text.style.TextAlign.Center
                            )
                        }
                    }
                }
            }

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp)
            ) {
                val roundedTenth = (displaySettings.fontSizeDp * 10f).roundToInt() / 10f
                val formattedDp = if (roundedTenth % 1f == 0f) {
                    "${roundedTenth.roundToInt()} dp"
                } else {
                    String.format(java.util.Locale.US, "%.1f dp", roundedTenth)
                }
                val isZoomed = abs(zoomFactor - 1f) >= 0.01f
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = "Font size: $formattedDp",
                        color = Color.White,
                        fontSize = 14.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.weight(1f)
                    )
                    TextButton(
                        onClick = onResetZoom,
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
                    ) {
                        Text(
                            text = if (isZoomed) {
                                "Reset zoom (${(zoomFactor * 100f).roundToInt()}%)"
                            } else {
                                "Reset zoom"
                            },
                            color = if (isZoomed) SolarAccent else Color(0xFF9AA4B2),
                            fontSize = 12.sp
                        )
                    }
                }
                Slider(
                    value = displaySettings.fontSizeDp,
                    onValueChange = { raw ->
                        val snapped = (raw * 2f).roundToInt() / 2f
                        onFontSizeDpChange(MobileUiPreferences.clampFontSizeDp(snapped))
                    },
                    valueRange = MobileUiPreferences.MIN_FONT_SIZE_DP..MobileUiPreferences.MAX_FONT_SIZE_DP,
                    steps = 27,
                    colors = SliderDefaults.colors(
                        thumbColor = SolarAccent,
                        activeTrackColor = SolarAccent,
                        inactiveTrackColor = Color(0xFF2B3242)
                    )
                )
            }

            HorizontalDivider(color = Color(0xFF2A3140))

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 12.dp)
            ) {
                Text(
                    text = "Accessory bar",
                    color = Color.White,
                    fontSize = 15.sp,
                    fontWeight = FontWeight.Medium
                )
                Spacer(Modifier.height(3.dp))
                Text(
                    text = "Swap anytime from the menu on the left edge of the accessory bar.",
                    color = Color(0xFF9AA4B2),
                    fontSize = 12.sp,
                    lineHeight = 16.sp
                )
                Spacer(Modifier.height(8.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    for ((mode, label) in listOf(
                        AccessoryBarMode.KEYS to "Quick Keys",
                        AccessoryBarMode.ARROWS to "Arrows"
                    )) {
                        val selected = accessoryBarMode == mode
                        Surface(
                            color = if (selected) Color(0xFF3A2D1E) else Color(0xFF242B3A),
                            shape = RoundedCornerShape(10.dp),
                            border = BorderStroke(
                                1.dp,
                                if (selected) SolarAccent else Color(0xFF343E52)
                            ),
                            modifier = Modifier
                                .weight(1f)
                                .clickable { onAccessoryBarModeChange(mode) }
                        ) {
                            Text(
                                text = label,
                                color = if (selected) SolarAccent else Color(0xFFE6E9EF),
                                fontSize = 13.sp,
                                fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                modifier = Modifier
                                    .padding(vertical = 9.dp)
                                    .fillMaxWidth(),
                                textAlign = androidx.compose.ui.text.style.TextAlign.Center
                            )
                        }
                    }
                }
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable { onRecordCommandHistoryChange(!recordCommandHistory) }
                    .heightIn(min = 56.dp)
                    .padding(horizontal = 16.dp, vertical = 12.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = "Save command history",
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.Medium
                    )
                    Spacer(Modifier.height(3.dp))
                    Text(
                        text = "Store up to 100 recent Prompt commands locally (obvious secrets skipped).",
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp,
                        lineHeight = 16.sp
                    )
                }
                Spacer(Modifier.width(8.dp))
                if (commandHistoryCount > 0) {
                    TextButton(
                        onClick = onClearCommandHistory,
                        contentPadding = PaddingValues(horizontal = 6.dp, vertical = 0.dp)
                    ) {
                        Text("Clear ($commandHistoryCount)", color = Color(0xFFF87171), fontSize = 11.sp)
                    }
                }
                Switch(
                    checked = recordCommandHistory,
                    onCheckedChange = onRecordCommandHistoryChange,
                    colors = switchColors
                )
            }

            HorizontalDivider(color = Color(0xFF2A3140))

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 12.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = "Quick-Key Strip",
                        color = Color.White,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.weight(1f)
                    )
                    TextButton(
                        onClick = { onQuickKeyStripConfigChange(QuickKeyStripConfig.defaultConfig()) },
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
                    ) {
                        Text("Reset", color = SolarAccent, fontSize = 12.sp)
                    }
                }
                Spacer(Modifier.height(6.dp))
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    for (spec in QuickKeyStripConfig.ALL_BUILT_IN) {
                        val enabled = quickKeyStripConfig.items.any {
                            it is QuickKeyItem.BuiltIn && it.id == spec.id
                        }
                        Surface(
                            color = if (enabled) Color(0xFF3A2D1E) else Color(0xFF242B3A),
                            shape = RoundedCornerShape(8.dp),
                            border = BorderStroke(
                                1.dp,
                                if (enabled) SolarAccent else Color(0xFF343E52)
                            ),
                            modifier = Modifier.clickable {
                                onQuickKeyStripConfigChange(
                                    quickKeyStripConfig.withBuiltInEnabled(spec.id, !enabled)
                                )
                            }
                        ) {
                            Text(
                                text = spec.label,
                                color = if (enabled) SolarAccent else Color(0xFFB4BCC8),
                                fontSize = 12.sp,
                                modifier = Modifier.padding(horizontal = 9.dp, vertical = 5.dp)
                            )
                        }
                    }
                }

                Spacer(Modifier.height(10.dp))
                val snippets = quickKeyStripConfig.items.filterIsInstance<QuickKeyItem.Snippet>()
                if (snippets.isNotEmpty()) {
                    for (snip in snippets) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(vertical = 2.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                text = "${snip.label}: ${snip.text}${if (snip.sendEnter) " ↵" else ""}",
                                color = Color(0xFFE6E9EF),
                                fontSize = 12.sp,
                                modifier = Modifier.weight(1f)
                            )
                            TextButton(
                                onClick = {
                                    onQuickKeyStripConfigChange(
                                        quickKeyStripConfig.withSnippetRemoved(snip.id)
                                    )
                                },
                                contentPadding = PaddingValues(horizontal = 6.dp, vertical = 0.dp)
                            ) {
                                Text("Remove", color = Color(0xFFF87171), fontSize = 11.sp)
                            }
                        }
                    }
                    Spacer(Modifier.height(6.dp))
                }
                if (quickKeyStripConfig.items.size > 1) {
                    Text(
                        text = "Reorder active keys",
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp
                    )
                    Spacer(Modifier.height(4.dp))
                    for ((idx, item) in quickKeyStripConfig.items.withIndex()) {
                        val lbl = when (item) {
                            is QuickKeyItem.BuiltIn ->
                                QuickKeyStripConfig.ALL_BUILT_IN_BY_ID[item.id]?.label ?: item.id
                            is QuickKeyItem.Snippet -> item.label
                        }
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(lbl, color = Color(0xFFE6E9EF), fontSize = 12.sp, modifier = Modifier.weight(1f))
                            TextButton(
                                onClick = { onQuickKeyStripConfigChange(quickKeyStripConfig.withItemMoved(idx, -1)) },
                                enabled = idx > 0,
                                contentPadding = PaddingValues(horizontal = 6.dp, vertical = 0.dp)
                            ) { Text("↑", fontSize = 12.sp) }
                            TextButton(
                                onClick = { onQuickKeyStripConfigChange(quickKeyStripConfig.withItemMoved(idx, 1)) },
                                enabled = idx < quickKeyStripConfig.items.lastIndex,
                                contentPadding = PaddingValues(horizontal = 6.dp, vertical = 0.dp)
                            ) { Text("↓", fontSize = 12.sp) }
                        }
                    }
                    Spacer(Modifier.height(8.dp))
                }
                OutlinedTextField(
                    value = snippetLabel,
                    onValueChange = { snippetLabel = it },
                    label = { Text("New snippet label") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth()
                )
                Spacer(Modifier.height(6.dp))
                OutlinedTextField(
                    value = snippetText,
                    onValueChange = { snippetText = it },
                    label = { Text("Snippet text") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth()
                )
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Checkbox(
                        checked = snippetSendEnter,
                        onCheckedChange = { snippetSendEnter = it }
                    )
                    Text("Send Enter", color = Color(0xFFE6E9EF), fontSize = 12.sp, modifier = Modifier.weight(1f))
                    Button(
                        onClick = {
                            onQuickKeyStripConfigChange(
                                quickKeyStripConfig.withSnippetAdded(
                                    snippetLabel, snippetText, snippetSendEnter
                                )
                            )
                            snippetLabel = ""
                            snippetText = ""
                            snippetSendEnter = false
                        },
                        enabled = snippetLabel.isNotBlank() && snippetText.isNotBlank(),
                        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 4.dp)
                    ) {
                        Text("Add", fontSize = 12.sp)
                    }
                }
            }

            HorizontalDivider(color = Color(0xFF2A3140))

            Text(
                text = "Notifications",
                color = Color.White,
                fontSize = 14.sp,
                fontWeight = FontWeight.SemiBold,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp)
            )
            NotificationToggleRow(
                title = "Enable terminal notifications",
                subtitle = "Post Android alerts when actions complete or panes need input.",
                checked = notificationSettings.notificationsEnabled,
                switchColors = switchColors,
                onToggle = {
                    onNotificationSettingsChange(
                        notificationSettings.copy(notificationsEnabled = !notificationSettings.notificationsEnabled)
                    )
                }
            )
            NotificationToggleRow(
                title = "Action finished alerts",
                subtitle = "Notify when long-running commands finish, fail, or a pane exits.",
                checked = notificationSettings.notifyActionFinished,
                enabled = notificationSettings.notificationsEnabled,
                switchColors = switchColors,
                onToggle = {
                    onNotificationSettingsChange(
                        notificationSettings.copy(notifyActionFinished = !notificationSettings.notifyActionFinished)
                    )
                }
            )
            NotificationToggleRow(
                title = "Needs human action alerts",
                subtitle = "Notify on terminal bell, secure input prompts, or OSC 9/777 alerts.",
                checked = notificationSettings.notifyNeedsAttention,
                enabled = notificationSettings.notificationsEnabled,
                switchColors = switchColors,
                onToggle = {
                    onNotificationSettingsChange(
                        notificationSettings.copy(notifyNeedsAttention = !notificationSettings.notifyNeedsAttention)
                    )
                }
            )
            NotificationToggleRow(
                title = "Keep alerts while screen is off",
                subtitle = "Keep the session connected when locked (uses more battery).",
                checked = notificationSettings.keepAlertsOnScreenOff,
                enabled = notificationSettings.notificationsEnabled,
                switchColors = switchColors,
                onToggle = {
                    onNotificationSettingsChange(
                        notificationSettings.copy(keepAlertsOnScreenOff = !notificationSettings.keepAlertsOnScreenOff)
                    )
                }
            )
        }
    }
}

@Composable
private fun NotificationToggleRow(
    title: String,
    subtitle: String,
    checked: Boolean,
    enabled: Boolean = true,
    switchColors: androidx.compose.material3.SwitchColors,
    onToggle: () -> Unit
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clickable(enabled = enabled) { onToggle() }
            .heightIn(min = 56.dp)
            .padding(horizontal = 16.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = title,
                color = if (enabled) Color.White else Color(0xFF6B7280),
                fontSize = 14.sp,
                fontWeight = FontWeight.Medium
            )
            Spacer(Modifier.height(2.dp))
            Text(
                text = subtitle,
                color = Color(0xFF9AA4B2),
                fontSize = 12.sp,
                lineHeight = 16.sp
            )
        }
        Spacer(Modifier.width(12.dp))
        Switch(
            checked = checked,
            enabled = enabled,
            onCheckedChange = { onToggle() },
            colors = switchColors
        )
    }
}
