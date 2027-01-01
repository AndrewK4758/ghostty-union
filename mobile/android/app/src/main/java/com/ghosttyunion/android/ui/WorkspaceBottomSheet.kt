package com.ghosttyunion.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.KeyboardArrowRight
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material3.BottomSheetDefaults
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.TabGroup
import com.ghosttyunion.android.model.initialExpandedTabIds
import com.ghosttyunion.android.model.paneDisplayLabel
import com.ghosttyunion.android.model.paneSecondaryContext
import com.ghosttyunion.android.model.workspaceSheetSummary

private val SheetSurfaceBg = Color(0xFF1A1E27)
private val SheetDivider = Color(0xFF2A3140)
private val SheetSectionHeaderBg = Color(0xFF202633)
private val SheetActiveRowBg = Color(0xFF283142)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun WorkspaceBottomSheet(
    tabs: List<TabGroup>,
    activePaneId: String?,
    focusedTabId: String?,
    onSelectPane: (String) -> Unit,
    onCreateTab: () -> Unit = {},
    onSplitPane: (String) -> Unit = {},
    onCloseExitedPane: (String) -> Unit = {},
    onDismiss: () -> Unit
) {
    val sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)
    val listState = rememberLazyListState()
    var expandedTabIds by remember(focusedTabId) {
        mutableStateOf(initialExpandedTabIds(tabs, focusedTabId))
    }

    LaunchedEffect(tabs) {
        if (tabs.isEmpty()) onDismiss()
    }

    LaunchedEffect(focusedTabId) {
        if (focusedTabId != null) {
            var itemIdx = 0
            var found = false
            for (tab in tabs) {
                if (tab.tabId == focusedTabId) {
                    found = true
                    break
                }
                itemIdx += 1 + if (tab.tabId in expandedTabIds) tab.panes.size else 0
            }
            if (found) {
                listState.scrollToItem(itemIdx)
            }
        }
    }

    ModalBottomSheet(
        onDismissRequest = onDismiss,
        sheetState = sheetState,
        containerColor = SheetSurfaceBg,
        contentColor = Color(0xFFE6E9EF),
        dragHandle = { BottomSheetDefaults.DragHandle(color = Color(0xFF4B5565)) }
    ) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
        ) {
            val exitedPaneIds = tabs.flatMap { it.panes }.filter { !it.alive }.map { it.paneId }
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = "Workspace Tabs",
                        color = Color.White,
                        fontSize = 16.sp,
                        fontWeight = FontWeight.SemiBold
                    )
                    Text(
                        text = workspaceSheetSummary(tabs),
                        color = Color(0xFF9AA4B2),
                        fontSize = 12.sp
                    )
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (exitedPaneIds.isNotEmpty()) {
                        TextButton(
                            onClick = {
                                exitedPaneIds.forEach(onCloseExitedPane)
                                onDismiss()
                            },
                            contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
                        ) {
                            Text("Clean Exited", color = Color(0xFFF87171), fontSize = 12.sp)
                        }
                    }
                    TextButton(
                        onClick = {
                            onCreateTab()
                            onDismiss()
                        },
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
                    ) {
                        Icon(
                            imageVector = Icons.Rounded.Add,
                            contentDescription = "New tab",
                            tint = SolarAccent,
                            modifier = Modifier.size(16.dp)
                        )
                        Spacer(Modifier.width(2.dp))
                        Text("Tab", color = SolarAccent, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
            }
            HorizontalDivider(color = SheetDivider)

            LazyColumn(
                state = listState,
                contentPadding = PaddingValues(bottom = 16.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                tabs.forEachIndexed { index, tab ->
                    val isExpanded = tab.tabId in expandedTabIds
                    item(key = "tab:${tab.tabId}") {
                        Column(modifier = Modifier.fillMaxWidth()) {
                            if (index > 0) {
                                HorizontalDivider(color = SheetDivider)
                            }
                            TabSectionHeader(
                                tab = tab,
                                expanded = isExpanded,
                                onToggle = {
                                    expandedTabIds = if (isExpanded) {
                                        expandedTabIds - tab.tabId
                                    } else {
                                        expandedTabIds + tab.tabId
                                    }
                                }
                            )
                        }
                    }
                    if (isExpanded) {
                        items(tab.panes, key = { "pane:${it.paneId}" }) { pane ->
                            WorkspacePaneRow(
                                pane = pane,
                                isActive = pane.paneId == activePaneId,
                                onSplit = {
                                    onSplitPane(pane.paneId)
                                    onDismiss()
                                },
                                onCloseExited = {
                                    onCloseExitedPane(pane.paneId)
                                    onDismiss()
                                },
                                onClick = {
                                    onSelectPane(pane.paneId)
                                    onDismiss()
                                }
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun TabSectionHeader(
    tab: TabGroup,
    expanded: Boolean,
    onToggle: () -> Unit
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(SheetSectionHeaderBg)
            .clickable(onClick = onToggle)
            .heightIn(min = 48.dp)
            .padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Icon(
            imageVector = if (expanded) {
                Icons.Rounded.KeyboardArrowDown
            } else {
                Icons.AutoMirrored.Rounded.KeyboardArrowRight
            },
            contentDescription = if (expanded) "Collapse ${tab.tabTitle}" else "Expand ${tab.tabTitle}",
            tint = if (tab.hasActivePane) SolarAccent else Color(0xFF9AA4B2),
            modifier = Modifier.size(20.dp)
        )
        Spacer(Modifier.width(8.dp))
        Text(
            text = tab.tabTitle,
            color = if (tab.hasActivePane) Color.White else Color(0xFFD5DAE3),
            fontSize = 14.sp,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f)
        )
        if (tab.hasWaitingNotification) {
            Spacer(Modifier.width(8.dp))
            Box(
                Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(AmberAttentionDot)
            )
        }
        Spacer(Modifier.width(8.dp))
        Text(
            text = if (tab.paneCount == 1) "1 pane" else "${tab.paneCount} panes",
            color = Color(0xFF8B94A6),
            fontSize = 12.sp
        )
    }
}

@Composable
private fun WorkspacePaneRow(
    pane: PaneSummary,
    isActive: Boolean,
    onSplit: () -> Unit,
    onCloseExited: () -> Unit,
    onClick: () -> Unit
) {
    val primaryLabel = paneDisplayLabel(pane)
    val secondaryText = paneSecondaryContext(pane)
    val isWaiting = pane.promptState == PromptState.WAITING_FOR_INPUT
    val rowBg = if (isActive) SheetActiveRowBg else Color.Transparent

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(rowBg)
            .clickable(onClick = onClick)
            .heightIn(min = 56.dp)
            .padding(start = 20.dp, end = 16.dp, top = 10.dp, bottom = 10.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box(
            modifier = Modifier.width(24.dp),
            contentAlignment = Alignment.CenterStart
        ) {
            if (isActive) {
                Icon(
                    imageVector = Icons.Rounded.Check,
                    contentDescription = "Active pane",
                    tint = SolarAccent,
                    modifier = Modifier.size(18.dp)
                )
            }
        }
        Column(modifier = Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    text = primaryLabel,
                    color = if (isActive) Color.White else Color(0xFFE6E9EF),
                    fontSize = 15.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false)
                )
                if (isWaiting) {
                    Spacer(Modifier.width(8.dp))
                    Box(
                        Modifier
                            .size(8.dp)
                            .clip(CircleShape)
                            .background(AmberAttentionDot)
                    )
                }
            }
            if (secondaryText.isNotEmpty()) {
                Text(
                    text = secondaryText,
                    color = Color(0xFF9AA4B2),
                    fontSize = 12.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }
        if (!pane.alive) {
            Spacer(Modifier.width(10.dp))
            Surface(
                color = Color(0xFF3E1E24),
                shape = RoundedCornerShape(10.dp),
                modifier = Modifier.clickable(onClick = onCloseExited)
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                ) {
                    Text(
                        text = "Clean",
                        color = Color(0xFFF87171),
                        fontSize = 11.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1
                    )
                    Spacer(Modifier.width(3.dp))
                    Icon(
                        imageVector = Icons.Rounded.Close,
                        contentDescription = "Remove exited pane",
                        tint = Color(0xFFF87171),
                        modifier = Modifier.size(12.dp)
                    )
                }
            }
        } else {
            Spacer(Modifier.width(8.dp))
            Surface(
                color = Color(0xFF28344B),
                shape = RoundedCornerShape(8.dp),
                modifier = Modifier.clickable(onClick = onSplit)
            ) {
                Text(
                    text = "Split",
                    color = Color(0xFF93C5FD),
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Medium,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
                )
            }
        }
    }
}
