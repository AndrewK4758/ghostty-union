package com.ghosttyunion.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.DirectInputAction
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.network.SessionUiSnapshot

@Composable
fun SessionScreen(
    snapshot: SessionUiSnapshot,
    ctrlState: StickyCtrlState,
    composerDraft: String?,
    onComposerDraftConsumed: () -> Unit,
    onSelectPane: (String) -> Unit,
    onTapCtrl: () -> Unit,
    onAccessoryKey: (AccessoryKey) -> Unit,
    onQuickText: (String) -> Unit,
    onSubmitComposer: (String) -> Unit,
    onPasteClipboard: () -> Unit,
    onTakeControl: () -> Unit,
    onScrollDelta: (Int) -> Unit,
    onDebouncedResize: (Int, Int) -> Unit,
    onDisconnect: () -> Unit
) {
    var fontSizeSp by remember { mutableFloatStateOf(14f) }
    var showComposer by remember { mutableStateOf(false) }
    var composerText by remember { mutableStateOf("") }
    var directInputValue by remember { mutableStateOf(DirectInputProcessor.initialValue()) }
    val inputFocusRequester = remember { FocusRequester() }
    val keyboardController = LocalSoftwareKeyboardController.current

    LaunchedEffect(composerDraft) {
        if (composerDraft != null) {
            composerText = composerDraft
            showComposer = true
            onComposerDraftConsumed()
        }
    }

    val activePane = snapshot.panes.find { it.paneId == snapshot.activePaneId }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Color(0xFF111318))
            .imePadding()
    ) {
        TopStatusAndTabsBar(
            snapshot = snapshot,
            activePane = activePane,
            onSelectPane = onSelectPane,
            onTakeControl = onTakeControl,
            onDisconnect = onDisconnect
        )

        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
        ) {
            TerminalCanvas(
                frame = snapshot.renderFrame,
                fontSizeSp = fontSizeSp,
                isConnected = snapshot.status == ConnectionStatus.CONNECTED,
                activePaneId = snapshot.activePaneId,
                onFontSizeChange = { fontSizeSp = it },
                onScrollDelta = onScrollDelta,
                onDebouncedGridResize = onDebouncedResize,
                onTapCanvas = {
                    runCatching { inputFocusRequester.requestFocus() }
                        .onSuccess { keyboardController?.show() }
                }
            )
            if (snapshot.status == ConnectionStatus.CONNECTED && snapshot.panes.isEmpty()) {
                Text(
                    text = "Connected — waiting for panes from desktop...",
                    color = Color(0xFF9AA4B2),
                    fontSize = 13.sp,
                    modifier = Modifier
                        .align(Alignment.Center)
                        .padding(horizontal = 24.dp)
                )
            }
        }

        if (showComposer) {
            MultilinePromptComposer(
                text = composerText,
                focusRequester = inputFocusRequester,
                onTextChange = { composerText = it },
                onSend = {
                    onSubmitComposer(composerText)
                    composerText = ""
                },
                onClear = { composerText = "" }
            )
        } else {
            val directInputPlaceholder = if (activePane?.leaseHolder == LeaseHolder.DESKTOP) {
                "Read-only — tap Take Control or start typing"
            } else {
                "Type command or tap Compose for multiline IME..."
            }
            DirectInputStrip(
                value = directInputValue,
                placeholder = directInputPlaceholder,
                focusRequester = inputFocusRequester,
                onValueChange = { next ->
                    val result = DirectInputProcessor.process(next)
                    directInputValue = result.value
                    when (result.action) {
                        DirectInputAction.Backspace -> onAccessoryKey(AccessoryKey.BACKSPACE)
                        is DirectInputAction.Text -> onQuickText(result.action.text)
                        DirectInputAction.None -> Unit
                    }
                },
                onAccessoryKey = onAccessoryKey
            )
        }

        ThumbAccessoryBar(
            ctrlState = ctrlState,
            composerOpen = showComposer,
            onTapCtrl = onTapCtrl,
            onAccessoryKey = onAccessoryKey,
            onPasteClipboard = onPasteClipboard,
            onToggleComposer = { showComposer = !showComposer }
        )
    }
}

@Composable
private fun TopStatusAndTabsBar(
    snapshot: SessionUiSnapshot,
    activePane: PaneSummary?,
    onSelectPane: (String) -> Unit,
    onTakeControl: () -> Unit,
    onDisconnect: () -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .background(Color(0xFF1A1E27))
            .padding(horizontal = 8.dp, vertical = 6.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                StatusPill(snapshot.status, snapshot.statusDetail)
                if (activePane != null && activePane.leaseHolder == LeaseHolder.DESKTOP) {
                    Spacer(Modifier.width(6.dp))
                    Surface(
                        color = Color(0xFF3A2D1E),
                        shape = RoundedCornerShape(12.dp),
                        modifier = Modifier.clickable { onTakeControl() }
                    ) {
                        Text(
                            text = "Take Control",
                            color = Color(0xFFF5A97F),
                            fontSize = 11.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                        )
                    }
                }
            }
            TextButton(
                onClick = onDisconnect,
                contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
            ) {
                Text("Hosts", color = Color(0xFF9AA4B2), fontSize = 12.sp)
            }
        }

        if (snapshot.panes.isNotEmpty()) {
            Spacer(Modifier.height(4.dp))
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                items(snapshot.panes, key = { it.paneId }) { pane ->
                    PaneTabChip(
                        pane = pane,
                        selected = pane.paneId == snapshot.activePaneId,
                        onClick = { onSelectPane(pane.paneId) }
                    )
                }
            }
        }
    }
}

@Composable
private fun StatusPill(status: ConnectionStatus, detail: String) {
    val (bg, dot, label) = when (status) {
        ConnectionStatus.CONNECTED -> Triple(Color(0xFF1B3326), Color(0xFF4ADE80), "Live")
        ConnectionStatus.ROAMING -> Triple(Color(0xFF33291A), Color(0xFFFBBF24), "Roaming")
        ConnectionStatus.RECONNECTING, ConnectionStatus.CONNECTING, ConnectionStatus.PAIRING ->
            Triple(Color(0xFF2B273A), Color(0xFF93C5FD), detail.ifBlank { "Connecting" })
        ConnectionStatus.PAUSED_SCREEN_OFF -> Triple(Color(0xFF262932), Color(0xFF9CA3AF), "Paused")
        ConnectionStatus.AUTH_ERROR -> Triple(Color(0xFF3E1E24), Color(0xFFF87171), "Re-pair")
        ConnectionStatus.ROLE_REPLACED -> Triple(Color(0xFF3E1E24), Color(0xFFF87171), "Replaced")
        ConnectionStatus.DISCONNECTED -> Triple(Color(0xFF262932), Color(0xFF9CA3AF), "Offline")
    }
    Surface(color = bg, shape = RoundedCornerShape(12.dp)) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
        ) {
            Box(Modifier.size(7.dp).clip(CircleShape).background(dot))
            Spacer(Modifier.width(5.dp))
            Text(text = label, color = Color(0xFFE6E9EF), fontSize = 11.sp, maxLines = 1)
        }
    }
}

@Composable
private fun PaneTabChip(pane: PaneSummary, selected: Boolean, onClick: () -> Unit) {
    val dotColor = when (pane.promptState) {
        PromptState.WAITING_FOR_INPUT -> Color(0xFF4ADE80)
        PromptState.RUNNING -> Color(0xFFFBBF24)
        PromptState.UNKNOWN -> Color(0xFF6B7280)
    }
    val bg = if (selected) Color(0xFF2D3648) else Color(0xFF1F2430)
    Surface(
        color = bg,
        shape = RoundedCornerShape(8.dp),
        modifier = Modifier.clickable(onClick = onClick)
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp)
        ) {
            Box(Modifier.size(8.dp).clip(CircleShape).background(dotColor))
            Spacer(Modifier.width(6.dp))
            Text(
                text = pane.title.ifBlank { pane.paneId.take(8) },
                color = if (selected) Color.White else Color(0xFFB4BCC8),
                fontSize = 12.sp,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }
    }
}
