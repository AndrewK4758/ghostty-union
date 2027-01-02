package com.ghosttyunion.android.ui

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.KeyboardArrowDown
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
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
import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.input.DirectInputAction
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.PromptInputController
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.StickyAltState
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.TabGroup
import com.ghosttyunion.android.model.activeTopBarLabel
import com.ghosttyunion.android.model.groupPanesByTab
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.TerminalDisplaySettings

internal fun formatFileTransferError(code: String): String = when (code) {
    "remote_file_open_disabled" -> "Remote file open is disabled on desktop ([mobile].allow_remote_file_open)"
    "file_denied_by_policy" -> "Blocked by desktop secret-file policy"
    "file_exceeds_16mib_limit" -> "File exceeds 16 MiB transfer limit"
    "file_not_found" -> "File not found on desktop"
    "not_a_regular_file" -> "Path is not a regular file"
    "symlink_rejected" -> "Symlink rejected for safety"
    "checksum_mismatch" -> "File integrity check failed"
    else -> "File open failed: $code"
}

internal fun shouldShowRetryAction(status: ConnectionStatus): Boolean =
    status == ConnectionStatus.CONNECTING ||
        status == ConnectionStatus.RECONNECTING ||
        status == ConnectionStatus.ROAMING ||
        status == ConnectionStatus.ROLE_REPLACED

@Composable
fun SessionScreen(
    snapshot: SessionUiSnapshot,
    ctrlState: StickyCtrlState,
    altState: StickyAltState = StickyAltState.OFF,
    quickKeyStripConfig: QuickKeyStripConfig = QuickKeyStripConfig.defaultConfig(),
    commandHistory: CommandHistoryState = CommandHistoryState(),
    recordCommandHistory: Boolean = true,
    accessoryBarMode: AccessoryBarMode = AccessoryBarMode.KEYS,
    onAccessoryBarModeChange: (AccessoryBarMode) -> Unit = {},
    composerDraft: String?,
    displaySettings: TerminalDisplaySettings = TerminalDisplaySettings(),
    zoomFactor: Float = 1f,
    onComposerDraftConsumed: () -> Unit,
    onSelectPane: (String) -> Unit,
    onCreateTab: () -> Unit = {},
    onSplitPane: (String) -> Unit = {},
    onCloseExitedPane: (String) -> Unit = {},
    onTapCtrl: () -> Unit,
    onTapAlt: () -> Unit = {},
    onAccessoryKey: (AccessoryKey) -> Unit,
    onQuickText: (String) -> Unit,
    onSnippet: (text: String, sendEnter: Boolean) -> Unit = { _, _ -> },
    onSubmitComposer: (String) -> Unit,
    onRunHistoryCommand: (String) -> Unit = {},
    onDeleteHistoryEntry: (String) -> Unit = {},
    onClearHistory: () -> Unit = {},
    onPinHistoryAsSnippet: (String) -> Unit = {},
    onPasteClipboard: () -> Unit,
    onCopySelection: (String) -> Unit = {},
    onTakeControl: () -> Unit,
    onZoomFactorChange: (Float) -> Unit = {},
    onFontSizeDpChange: (Float) -> Unit = {},
    onScrollDelta: (Int) -> Unit,
    onSendMouseEvent: (action: Int, button: Int, col: Int, row: Int, mods: Int) -> Unit = { _, _, _, _, _ -> },
    onSendRawInput: (ByteArray) -> Unit = {},
    onScrollToBottom: () -> Unit = {},
    onViewportDimensionsMeasured: (Int, Int) -> Unit = { _, _ -> },
    onDebouncedResize: (Int, Int) -> Unit,
    onReconnect: () -> Unit = {},
    onOpenSettings: () -> Unit = {},
    onOpenHostSwitcher: () -> Unit = {},
    bufferedPromptMode: Boolean = true,
    onBufferedPromptModeChange: (Boolean) -> Unit = {},
    onRequestOpenFile: (String) -> Unit = {},
    onDismissFileTransferStatus: () -> Unit = {},
    onDisconnect: () -> Unit
) {
    var composerText by remember { mutableStateOf("") }
    var directInputValue by remember { mutableStateOf(DirectInputProcessor.initialValue()) }
    var workspaceSheetOpen by remember { mutableStateOf(false) }
    var historySheetOpen by remember { mutableStateOf(false) }
    var sheetFocusedTabId by remember { mutableStateOf<String?>(null) }
    var pendingFileLink by remember(snapshot.activePaneId, snapshot.status) { mutableStateOf<String?>(null) }
    val inputFocusRequester = remember { FocusRequester() }
    val keyboardController = LocalSoftwareKeyboardController.current
    val focusAndShowKeyboard: () -> Unit = {
        runCatching { inputFocusRequester.requestFocus() }
            .onSuccess { keyboardController?.show() }
    }

    LaunchedEffect(composerDraft) {
        if (composerDraft != null) {
            composerText = composerDraft
            if (!bufferedPromptMode) onBufferedPromptModeChange(true)
            onComposerDraftConsumed()
        }
    }

    val activePane = snapshot.panes.find { it.paneId == snapshot.activePaneId }
    val tabs = remember(snapshot.panes, snapshot.activePaneId) {
        groupPanesByTab(snapshot.panes, snapshot.activePaneId)
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(Color(0xFF111318))
            .safeDrawingPadding()
    ) {
        TopStatusAndTabsBar(
            snapshot = snapshot,
            tabs = tabs,
            activePane = activePane,
            onOpenWorkspaceSheet = {
                sheetFocusedTabId = null
                workspaceSheetOpen = true
            },
            onOpenTabSheet = { tabId ->
                sheetFocusedTabId = tabId
                workspaceSheetOpen = true
            },
            onTakeControl = onTakeControl,
            onReconnect = onReconnect,
            onOpenSettings = onOpenSettings,
            onOpenHostSwitcher = onOpenHostSwitcher,
            onDisconnect = onDisconnect
        )

        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
        ) {
            TerminalCanvas(
                frame = snapshot.renderFrame,
                displaySettings = displaySettings,
                zoomFactor = zoomFactor,
                isConnected = snapshot.status == ConnectionStatus.CONNECTED,
                hasPanes = snapshot.panes.isNotEmpty(),
                activePaneId = snapshot.activePaneId,
                onZoomFactorChange = onZoomFactorChange,
                onFontSizeDpChange = onFontSizeDpChange,
                onScrollDelta = onScrollDelta,
                onSendMouseEvent = onSendMouseEvent,
                onSendRawInput = onSendRawInput,
                onViewportDimensionsMeasured = onViewportDimensionsMeasured,
                onDebouncedGridResize = onDebouncedResize,
                onTapCanvas = focusAndShowKeyboard,
                onDetectFileLink = { pendingFileLink = it },
                onScrollToBottom = onScrollToBottom,
                onCopySelection = onCopySelection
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
            val transferStatus = snapshot.fileTransferStatus
            if (transferStatus != null) {
                Surface(
                    color = if (transferStatus.error != null) Color(0xEE3E1E24) else Color(0xEE1A1E27),
                    shape = RoundedCornerShape(14.dp),
                    border = BorderStroke(
                        1.dp,
                        if (transferStatus.error != null) Color(0xFFF87171) else Color(0xFF343E52)
                    ),
                    modifier = Modifier
                        .align(Alignment.TopCenter)
                        .padding(horizontal = 12.dp, vertical = 8.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                    ) {
                        val statusText = if (transferStatus.error != null) {
                            formatFileTransferError(transferStatus.error)
                        } else if (transferStatus.totalBytes > 0L) {
                            val rxKb = transferStatus.receivedBytes / 1024L
                            val totalKb = (transferStatus.totalBytes + 1023L) / 1024L
                            "Receiving ${transferStatus.filename} ($rxKb/$totalKb KiB)"
                        } else {
                            "Requesting ${transferStatus.filename}..."
                        }
                        Text(
                            text = statusText,
                            color = if (transferStatus.error != null) Color(0xFFFCA5A5) else Color(0xFFE6E9EF),
                            fontSize = 12.sp,
                            maxLines = 2,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f, fill = false)
                        )
                        Spacer(Modifier.width(8.dp))
                        Text(
                            text = "×",
                            color = Color(0xFF9AA4B2),
                            fontSize = 14.sp,
                            fontWeight = FontWeight.Bold,
                            modifier = Modifier
                                .clickable(onClick = onDismissFileTransferStatus)
                                .padding(horizontal = 4.dp)
                        )
                    }
                }
            }
            val detectedLink = pendingFileLink
            if (detectedLink != null && snapshot.status == ConnectionStatus.CONNECTED) {
                Surface(
                    color = Color(0xEE1A1E27),
                    shape = RoundedCornerShape(14.dp),
                    border = BorderStroke(1.dp, SolarAccent),
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .padding(horizontal = 12.dp, vertical = 10.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                    ) {
                        Text(
                            text = "Open ${TerminalFileLinkDetector.displayBasename(detectedLink)} on phone",
                            color = Color(0xFFE6E9EF),
                            fontSize = 12.sp,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f, fill = false)
                        )
                        Spacer(Modifier.width(8.dp))
                        Surface(
                            color = SolarAccent,
                            shape = RoundedCornerShape(10.dp),
                            modifier = Modifier.clickable {
                                onRequestOpenFile(detectedLink)
                                pendingFileLink = null
                            }
                        ) {
                            Text(
                                text = "Open",
                                color = Color(0xFF111318),
                                fontSize = 11.sp,
                                fontWeight = FontWeight.SemiBold,
                                modifier = Modifier.padding(horizontal = 10.dp, vertical = 4.dp)
                            )
                        }
                        Spacer(Modifier.width(6.dp))
                        Text(
                            text = "×",
                            color = Color(0xFF9AA4B2),
                            fontSize = 14.sp,
                            fontWeight = FontWeight.Bold,
                            modifier = Modifier
                                .clickable { pendingFileLink = null }
                                .padding(horizontal = 4.dp)
                        )
                    }
                }
            }
        }

        val paneAlive = activePane?.alive ?: true
        val isDesktopLease = activePane?.leaseHolder == LeaseHolder.DESKTOP
        val inputPlaceholder = PromptInputController.placeholder(bufferedPromptMode, paneAlive, isDesktopLease)
        if (bufferedPromptMode) {
            val suggestions = remember(commandHistory, composerText) {
                commandHistory.inlineSuggestions(composerText)
            }
            if (suggestions.isNotEmpty()) {
                InlineHistorySuggestionsRow(
                    suggestions = suggestions,
                    onPick = { picked ->
                        composerText = picked
                        focusAndShowKeyboard()
                    }
                )
            }
            val canSend = PromptInputController.canSend(composerText, paneAlive)
            InlinePromptBar(
                text = composerText,
                placeholder = inputPlaceholder,
                canSend = canSend,
                hasHistory = commandHistory.entries.isNotEmpty(),
                focusRequester = inputFocusRequester,
                onTextChange = { next ->
                    val change = PromptInputController.onDraftChanged(composerText, next, ctrlState)
                    composerText = change.draft
                    change.immediateControlChar?.let(onQuickText)
                },
                onSend = {
                    if (PromptInputController.canSend(composerText, paneAlive)) {
                        onSubmitComposer(composerText)
                        composerText = ""
                    }
                },
                onClear = { composerText = "" },
                onOpenHistory = { historySheetOpen = true },
                onToggleMode = { onBufferedPromptModeChange(false) }
            )
        } else {
            DirectInputStrip(
                value = directInputValue,
                placeholder = inputPlaceholder,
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
                onAccessoryKey = onAccessoryKey,
                onToggleMode = { onBufferedPromptModeChange(true) }
            )
        }

        ThumbAccessoryBar(
            ctrlState = ctrlState,
            altState = altState,
            stripConfig = quickKeyStripConfig,
            accessoryBarMode = accessoryBarMode,
            onAccessoryBarModeChange = onAccessoryBarModeChange,
            onTapCtrl = onTapCtrl,
            onTapAlt = onTapAlt,
            onAccessoryKey = onAccessoryKey,
            onSnippet = onSnippet,
            onPasteClipboard = onPasteClipboard,
            onToggleKeyboard = focusAndShowKeyboard,
            onCustomizeStrip = onOpenSettings
        )
    }

    if (workspaceSheetOpen && tabs.isNotEmpty()) {
        WorkspaceBottomSheet(
            tabs = tabs,
            activePaneId = snapshot.activePaneId,
            focusedTabId = sheetFocusedTabId,
            onSelectPane = onSelectPane,
            onCreateTab = onCreateTab,
            onSplitPane = onSplitPane,
            onCloseExitedPane = onCloseExitedPane,
            onDismiss = { workspaceSheetOpen = false }
        )
    }

    if (historySheetOpen) {
        CommandHistorySheet(
            history = commandHistory,
            recordingEnabled = recordCommandHistory,
            onSelectToEdit = { picked ->
                composerText = picked
                if (!bufferedPromptMode) onBufferedPromptModeChange(true)
                focusAndShowKeyboard()
            },
            onRunNow = onRunHistoryCommand,
            onPinAsSnippet = onPinHistoryAsSnippet,
            onDeleteEntry = onDeleteHistoryEntry,
            onClearAll = onClearHistory,
            onDismiss = { historySheetOpen = false }
        )
    }
}

@Composable
private fun TopStatusAndTabsBar(
    snapshot: SessionUiSnapshot,
    tabs: List<TabGroup>,
    activePane: PaneSummary?,
    onOpenWorkspaceSheet: () -> Unit,
    onOpenTabSheet: (String) -> Unit,
    onTakeControl: () -> Unit,
    onReconnect: () -> Unit,
    onOpenSettings: () -> Unit,
    onOpenHostSwitcher: () -> Unit,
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
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(
                modifier = Modifier.weight(1f),
                verticalAlignment = Alignment.CenterVertically
            ) {
                StatusPill(snapshot.status, snapshot.statusDetail)
                val activeLabel = activeTopBarLabel(tabs, activePane)
                if (activeLabel.isNotEmpty()) {
                    Spacer(Modifier.width(6.dp))
                    Surface(
                        color = Color(0xFF242B3A),
                        shape = RoundedCornerShape(12.dp),
                        border = BorderStroke(1.dp, Color(0xFF343E52)),
                        modifier = Modifier
                            .weight(1f, fill = false)
                            .clickable(onClick = onOpenWorkspaceSheet)
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                        ) {
                            Text(
                                text = activeLabel,
                                color = Color(0xFFE6E9EF),
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Medium,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier.weight(1f, fill = false)
                            )
                            Spacer(Modifier.width(2.dp))
                            Icon(
                                imageVector = Icons.Rounded.KeyboardArrowDown,
                                contentDescription = "Open workspace tabs",
                                tint = SolarAccent,
                                modifier = Modifier.size(14.dp)
                            )
                        }
                    }
                }
                if (shouldShowRetryAction(snapshot.status)) {
                    Spacer(Modifier.width(6.dp))
                    Surface(
                        color = Color(0xFF28344B),
                        shape = RoundedCornerShape(12.dp),
                        border = BorderStroke(1.dp, Color(0xFF47608E)),
                        modifier = Modifier.clickable(onClick = onReconnect)
                    ) {
                        Text(
                            text = "Retry",
                            color = Color(0xFF93C5FD),
                            fontSize = 11.sp,
                            fontWeight = FontWeight.SemiBold,
                            maxLines = 1,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                        )
                    }
                }
                if (activePane != null && activePane.alive && activePane.leaseHolder == LeaseHolder.DESKTOP) {
                    Spacer(Modifier.width(6.dp))
                    Surface(
                        color = Color(0xFF3A2D1E),
                        shape = RoundedCornerShape(12.dp),
                        modifier = Modifier.clickable { onTakeControl() }
                    ) {
                        Text(
                            text = "Take Control",
                            color = SolarAccent,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.SemiBold,
                            maxLines = 1,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                        )
                    }
                }
            }
            Spacer(Modifier.width(4.dp))
            IconButton(
                onClick = onOpenSettings,
                modifier = Modifier.size(34.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.Settings,
                    contentDescription = "Settings",
                    tint = Color(0xFF9AA4B2),
                    modifier = Modifier.size(18.dp)
                )
            }
            TextButton(
                onClick = onOpenHostSwitcher,
                contentPadding = PaddingValues(horizontal = 8.dp, vertical = 0.dp)
            ) {
                val transportTag = when (snapshot.activeTransportMode) {
                    ActiveTransportMode.DIRECT -> " · D"
                    ActiveTransportMode.RELAY -> " · R"
                    ActiveTransportMode.NONE -> ""
                }
                Text(
                    text = (snapshot.hostName.ifBlank { "Hosts" }) + transportTag + " ▾",
                    color = Color(0xFFB4BCC8),
                    fontSize = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }

        if (tabs.isNotEmpty()) {
            Spacer(Modifier.height(4.dp))
            TabStripBar(
                tabs = tabs,
                onOpenTabSheet = onOpenTabSheet
            )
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
