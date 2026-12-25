package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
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
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.TabGroup
import com.ghosttyunion.android.model.paneDisplayLabel
import com.ghosttyunion.android.model.paneLeaseBadgeLabel
import com.ghosttyunion.android.model.paneSecondaryContext

private val SolarAccent = Color(0xFFF5A97F)
private val AmberAttentionDot = Color(0xFFFBBF24)
private val TabActiveBg = Color(0xFF2D3648)
private val TabInactiveBg = Color(0xFF1F2430)
private val TabInactiveBorder = Color(0xFF2B3242)
private val PickerSurfaceBg = Color(0xFF1E232E)
private val PickerBorder = Color(0xFF2E3647)
private val PickerActiveRowBg = Color(0xFF283142)

@Composable
internal fun TabStripBar(
    tabs: List<TabGroup>,
    activePaneId: String?,
    onSelectPane: (String) -> Unit
) {
    var openPickerTabId by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(tabs) {
        if (openPickerTabId != null && tabs.none { it.tabId == openPickerTabId }) {
            openPickerTabId = null
        }
    }

    LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        items(tabs, key = { it.tabId }) { tab ->
            TabChipWithPicker(
                tab = tab,
                activePaneId = activePaneId,
                expanded = openPickerTabId == tab.tabId,
                onOpen = { openPickerTabId = tab.tabId },
                onDismiss = {
                    if (openPickerTabId == tab.tabId) openPickerTabId = null
                },
                onSelectPane = { paneId ->
                    openPickerTabId = null
                    onSelectPane(paneId)
                }
            )
        }
    }
}

@Composable
private fun TabChipWithPicker(
    tab: TabGroup,
    activePaneId: String?,
    expanded: Boolean,
    onOpen: () -> Unit,
    onDismiss: () -> Unit,
    onSelectPane: (String) -> Unit
) {
    Box {
        TabChip(tab = tab, onClick = onOpen)
        TabPaneDropdownMenu(
            tab = tab,
            activePaneId = activePaneId,
            expanded = expanded,
            onDismiss = onDismiss,
            onSelectPane = onSelectPane
        )
    }
}

@Composable
private fun TabChip(tab: TabGroup, onClick: () -> Unit) {
    val bg = if (tab.hasActivePane) TabActiveBg else TabInactiveBg
    val borderColor = if (tab.hasActivePane) SolarAccent else TabInactiveBorder
    val titleColor = if (tab.hasActivePane) Color.White else Color(0xFFB4BCC8)
    val badgeBg = if (tab.hasActivePane) Color(0xFF3C475E) else Color(0xFF2A3140)

    Surface(
        color = bg,
        shape = RoundedCornerShape(8.dp),
        border = BorderStroke(1.dp, borderColor),
        modifier = Modifier.clickable(onClick = onClick)
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp)
        ) {
            if (tab.hasWaitingNotification) {
                Box(
                    Modifier
                        .size(7.dp)
                        .clip(CircleShape)
                        .background(AmberAttentionDot)
                )
                Spacer(Modifier.width(6.dp))
            }
            Text(
                text = tab.tabTitle,
                color = titleColor,
                fontSize = 12.sp,
                fontWeight = if (tab.hasActivePane) FontWeight.SemiBold else FontWeight.Medium,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.widthIn(max = 160.dp)
            )
            if (tab.paneCount > 1) {
                Spacer(Modifier.width(6.dp))
                Surface(color = badgeBg, shape = RoundedCornerShape(10.dp)) {
                    Text(
                        text = tab.paneCount.toString(),
                        color = if (tab.hasActivePane) SolarAccent else Color(0xFF9AA4B2),
                        fontSize = 10.sp,
                        fontWeight = FontWeight.SemiBold,
                        modifier = Modifier.padding(horizontal = 5.dp, vertical = 1.dp)
                    )
                }
            }
            Spacer(Modifier.width(3.dp))
            Icon(
                imageVector = Icons.Rounded.KeyboardArrowDown,
                contentDescription = "Open panes for ${tab.tabTitle}",
                tint = if (tab.hasActivePane) SolarAccent else Color(0xFF7B8494),
                modifier = Modifier.size(14.dp)
            )
        }
    }
}

@Composable
private fun TabPaneDropdownMenu(
    tab: TabGroup,
    activePaneId: String?,
    expanded: Boolean,
    onDismiss: () -> Unit,
    onSelectPane: (String) -> Unit
) {
    DropdownMenu(
        expanded = expanded,
        onDismissRequest = onDismiss,
        containerColor = PickerSurfaceBg,
        border = BorderStroke(1.dp, PickerBorder),
        shape = RoundedCornerShape(10.dp),
        modifier = Modifier.widthIn(min = 248.dp, max = 328.dp)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 12.dp, vertical = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text(
                text = tab.tabTitle,
                color = Color(0xFF9AA4B2),
                fontSize = 11.sp,
                fontWeight = FontWeight.SemiBold,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f)
            )
            Spacer(Modifier.width(8.dp))
            Text(
                text = if (tab.paneCount == 1) "1 pane" else "${tab.paneCount} panes",
                color = Color(0xFF6B7280),
                fontSize = 10.sp
            )
        }
        HorizontalDivider(color = PickerBorder)
        tab.panes.forEach { pane ->
            PanePickerRow(
                pane = pane,
                isActive = pane.paneId == activePaneId,
                onClick = { onSelectPane(pane.paneId) }
            )
        }
    }
}

@Composable
private fun PanePickerRow(
    pane: PaneSummary,
    isActive: Boolean,
    onClick: () -> Unit
) {
    val primaryLabel = paneDisplayLabel(pane)
    val secondaryText = paneSecondaryContext(pane)
    val isWaiting = pane.promptState == PromptState.WAITING_FOR_INPUT
    val rowBg = if (isActive) PickerActiveRowBg else Color.Transparent

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(rowBg)
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 9.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box(
            modifier = Modifier.width(18.dp),
            contentAlignment = Alignment.CenterStart
        ) {
            if (isActive) {
                Icon(
                    imageVector = Icons.Rounded.Check,
                    contentDescription = "Active pane",
                    tint = SolarAccent,
                    modifier = Modifier.size(15.dp)
                )
            }
        }
        Column(modifier = Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    text = primaryLabel,
                    color = if (isActive) Color.White else Color(0xFFE6E9EF),
                    fontSize = 13.sp,
                    fontFamily = FontFamily.Monospace,
                    fontWeight = FontWeight.SemiBold,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false)
                )
                if (isWaiting) {
                    Spacer(Modifier.width(6.dp))
                    Box(
                        Modifier
                            .size(7.dp)
                            .clip(CircleShape)
                            .background(AmberAttentionDot)
                    )
                }
            }
            if (secondaryText.isNotEmpty()) {
                Text(
                    text = secondaryText,
                    color = Color(0xFF9AA4B2),
                    fontSize = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }
        Spacer(Modifier.width(8.dp))
        LeaseBadge(pane = pane)
    }
}

@Composable
private fun LeaseBadge(pane: PaneSummary) {
    val label = paneLeaseBadgeLabel(pane)
    val (bg, fg) = when {
        !pane.alive -> Color(0xFF3E1E24) to Color(0xFFF87171)
        pane.leaseHolder == LeaseHolder.MOBILE -> Color(0xFF1B3326) to Color(0xFF4ADE80)
        pane.leaseHolder == LeaseHolder.DESKTOP -> Color(0xFF3A2D1E) to SolarAccent
        else -> Color(0xFF262932) to Color(0xFF9CA3AF)
    }
    Surface(color = bg, shape = RoundedCornerShape(10.dp)) {
        Text(
            text = label,
            color = fg,
            fontSize = 10.sp,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
            modifier = Modifier.padding(horizontal = 7.dp, vertical = 2.dp)
        )
    }
}
