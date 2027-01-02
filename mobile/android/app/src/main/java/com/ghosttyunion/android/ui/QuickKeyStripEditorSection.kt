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
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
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

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun QuickKeyStripEditorSection(
    quickKeyStripConfig: QuickKeyStripConfig,
    onQuickKeyStripConfigChange: (QuickKeyStripConfig) -> Unit
) {
    var snippetLabel by remember { mutableStateOf("") }
    var snippetText by remember { mutableStateOf("") }
    var snippetSendEnter by remember { mutableStateOf(false) }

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
}
