package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material3.BottomSheetDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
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
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.CommandHistoryEntry
import com.ghosttyunion.android.input.CommandHistoryState

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun CommandHistorySheet(
    history: CommandHistoryState,
    recordingEnabled: Boolean,
    onSelectToEdit: (String) -> Unit,
    onRunNow: (String) -> Unit,
    onPinAsSnippet: (String) -> Unit,
    onDeleteEntry: (String) -> Unit,
    onClearAll: () -> Unit,
    onDismiss: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    var query by remember { mutableStateOf("") }
    val filtered = remember(history, query) { history.filter(query, limit = 100) }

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
                .padding(bottom = 18.dp)
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "Command History (${history.entries.size})",
                    color = Color.White,
                    fontSize = 16.sp,
                    fontWeight = FontWeight.SemiBold,
                    modifier = Modifier.weight(1f)
                )
                if (history.entries.isNotEmpty()) {
                    TextButton(
                        onClick = onClearAll,
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
                    ) {
                        Text("Clear All", color = Color(0xFFF87171), fontSize = 12.sp)
                    }
                }
            }

            OutlinedTextField(
                value = query,
                onValueChange = { query = it },
                singleLine = true,
                placeholder = {
                    Text("Filter commands...", color = Color(0xFF9AA4B2), fontSize = 13.sp)
                },
                trailingIcon = if (query.isNotEmpty()) {
                    {
                        IconButton(onClick = { query = "" }) {
                            Icon(
                                imageVector = Icons.Rounded.Close,
                                contentDescription = "Clear filter",
                                tint = Color(0xFF9AA4B2),
                                modifier = Modifier.size(18.dp)
                            )
                        }
                    }
                } else {
                    null
                },
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 6.dp)
            )

            HorizontalDivider(color = Color(0xFF2A3140))

            if (filtered.isEmpty()) {
                val emptyMessage = when {
                    history.entries.isEmpty() && !recordingEnabled ->
                        "Command history recording is paused in Settings."
                    history.entries.isEmpty() ->
                        "No commands saved yet. Commands sent from Prompt mode appear here (obvious secrets are skipped)."
                    else ->
                        "No saved commands match \"$query\"."
                }
                Text(
                    text = emptyMessage,
                    color = Color(0xFF9AA4B2),
                    fontSize = 13.sp,
                    lineHeight = 18.sp,
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 20.dp)
                )
            } else {
                LazyColumn(
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(max = 380.dp)
                        .padding(horizontal = 12.dp, vertical = 8.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    items(filtered, key = { it.command }) { entry ->
                        CommandHistoryRow(
                            entry = entry,
                            onSelectToEdit = {
                                onSelectToEdit(entry.command)
                                onDismiss()
                            },
                            onRunNow = {
                                onRunNow(entry.command)
                                onDismiss()
                            },
                            onPinAsSnippet = { onPinAsSnippet(entry.command) },
                            onDelete = { onDeleteEntry(entry.command) }
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun CommandHistoryRow(
    entry: CommandHistoryEntry,
    onSelectToEdit: () -> Unit,
    onRunNow: () -> Unit,
    onPinAsSnippet: () -> Unit,
    onDelete: () -> Unit
) {
    Surface(
        color = Color(0xFF222836),
        shape = RoundedCornerShape(10.dp),
        border = BorderStroke(1.dp, Color(0xFF313A4E)),
        modifier = Modifier
            .fillMaxWidth()
            .clickable(onClick = onSelectToEdit)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(start = 12.dp, end = 4.dp, top = 6.dp, bottom = 6.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    text = entry.command.replace('\n', '↵'),
                    color = Color(0xFFE6E9EF),
                    fontSize = 12.sp,
                    fontFamily = FontFamily.Monospace,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis
                )
                if (entry.useCount > 1) {
                    Spacer(Modifier.height(2.dp))
                    Text(
                        text = "Used ${entry.useCount}x",
                        color = Color(0xFF9AA4B2),
                        fontSize = 10.sp
                    )
                }
            }
            Spacer(Modifier.width(4.dp))
            IconButton(
                onClick = onRunNow,
                modifier = Modifier.size(34.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.PlayArrow,
                    contentDescription = "Run command now",
                    tint = SolarAccent,
                    modifier = Modifier.size(19.dp)
                )
            }
            IconButton(
                onClick = onPinAsSnippet,
                modifier = Modifier.size(32.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.Add,
                    contentDescription = "Pin to quick-key strip",
                    tint = Color(0xFF93C5FD),
                    modifier = Modifier.size(17.dp)
                )
            }
            IconButton(
                onClick = onDelete,
                modifier = Modifier.size(32.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.Close,
                    contentDescription = "Delete history entry",
                    tint = Color(0xFF9AA4B2),
                    modifier = Modifier.size(16.dp)
                )
            }
        }
    }
}
