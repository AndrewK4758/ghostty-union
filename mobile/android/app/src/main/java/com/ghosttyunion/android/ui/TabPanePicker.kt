package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material3.Icon
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.model.TabGroup

internal val SolarAccent = Color(0xFFF5A97F)
internal val AmberAttentionDot = Color(0xFFFBBF24)
private val TabActiveBg = Color(0xFF2D3648)
private val TabInactiveBg = Color(0xFF1F2430)
private val TabInactiveBorder = Color(0xFF2B3242)

@Composable
internal fun TabStripBar(
    tabs: List<TabGroup>,
    onOpenTabSheet: (tabId: String) -> Unit
) {
    LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        items(tabs, key = { it.tabId }) { tab ->
            TabChip(
                tab = tab,
                onClick = { onOpenTabSheet(tab.tabId) }
            )
        }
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
