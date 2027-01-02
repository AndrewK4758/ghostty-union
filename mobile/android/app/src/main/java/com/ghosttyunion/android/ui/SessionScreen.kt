package com.ghosttyunion.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.DirectInputAction
import com.ghosttyunion.android.input.DirectInputProcessor
import com.ghosttyunion.android.input.PromptInputController
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.groupPanesByTab
import com.ghosttyunion.android.viewmodel.SessionUiState

@Composable
fun SessionScreen(
    state: SessionUiState,
    actions: SessionActions
) {
    val snapshot = state.snapshot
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

    LaunchedEffect(state.composerDraft) {
        val draft = state.composerDraft
        if (draft != null) {
            composerText = draft
            if (!state.bufferedPromptMode) actions.onBufferedPromptModeChange(true)
            actions.onComposerDraftConsumed()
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
            onTakeControl = actions.onTakeControl,
            onReconnect = actions.onReconnect,
            onOpenSettings = actions.onOpenSettings,
            onOpenHostSwitcher = actions.onOpenHostSwitcher
        )

        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
        ) {
            TerminalCanvas(
                frame = snapshot.renderFrame,
                displaySettings = state.displaySettings,
                zoomFactor = state.zoomFactor,
                isConnected = snapshot.status == ConnectionStatus.CONNECTED,
                hasPanes = snapshot.panes.isNotEmpty(),
                activePaneId = snapshot.activePaneId,
                onZoomFactorChange = actions.onZoomFactorChange,
                onFontSizeDpChange = actions.onFontSizeDpChange,
                onScrollDelta = actions.onScrollDelta,
                onSendMouseEvent = actions.onSendMouseEvent,
                onSendRawInput = actions.onSendRawInput,
                onViewportDimensionsMeasured = actions.onViewportDimensionsMeasured,
                onDebouncedGridResize = actions.onDebouncedResize,
                onTapCanvas = focusAndShowKeyboard,
                onDetectFileLink = { pendingFileLink = it },
                onScrollToBottom = actions.onScrollToBottom,
                onCopySelection = actions.onCopySelection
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
            snapshot.fileTransferStatus?.let { transferStatus ->
                FileTransferStatusBanner(
                    transferStatus = transferStatus,
                    onDismiss = actions.onDismissFileTransferStatus,
                    modifier = Modifier.align(Alignment.TopCenter)
                )
            }
            pendingFileLink?.takeIf { snapshot.status == ConnectionStatus.CONNECTED }?.let { detectedLink ->
                DetectedFileLinkBanner(
                    detectedLink = detectedLink,
                    onOpen = {
                        actions.onRequestOpenFile(detectedLink)
                        pendingFileLink = null
                    },
                    onDismiss = { pendingFileLink = null },
                    modifier = Modifier.align(Alignment.BottomCenter)
                )
            }
        }

        val paneAlive = activePane?.alive ?: true
        val isDesktopLease = activePane?.leaseHolder == LeaseHolder.DESKTOP
        val inputPlaceholder = PromptInputController.placeholder(state.bufferedPromptMode, paneAlive, isDesktopLease)
        if (state.bufferedPromptMode) {
            val suggestions = remember(state.commandHistory, composerText) {
                state.commandHistory.inlineSuggestions(composerText)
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
                hasHistory = state.commandHistory.entries.isNotEmpty(),
                focusRequester = inputFocusRequester,
                onTextChange = { next ->
                    val change = PromptInputController.onDraftChanged(composerText, next, state.ctrlState)
                    composerText = change.draft
                    change.immediateControlChar?.let(actions.onQuickText)
                },
                onSend = {
                    if (PromptInputController.canSend(composerText, paneAlive)) {
                        actions.onSubmitComposer(composerText)
                        composerText = ""
                    }
                },
                onClear = { composerText = "" },
                onOpenHistory = { historySheetOpen = true },
                onToggleMode = { actions.onBufferedPromptModeChange(false) }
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
                        DirectInputAction.Backspace -> actions.onAccessoryKey(AccessoryKey.BACKSPACE)
                        is DirectInputAction.Text -> actions.onQuickText(result.action.text)
                        DirectInputAction.None -> Unit
                    }
                },
                onAccessoryKey = actions.onAccessoryKey,
                onToggleMode = { actions.onBufferedPromptModeChange(true) }
            )
        }

        ThumbAccessoryBar(
            ctrlState = state.ctrlState,
            altState = state.altState,
            stripConfig = state.quickKeyStripConfig,
            accessoryBarMode = state.accessoryBarMode,
            onAccessoryBarModeChange = actions.onAccessoryBarModeChange,
            onTapCtrl = actions.onTapCtrl,
            onTapAlt = actions.onTapAlt,
            onAccessoryKey = actions.onAccessoryKey,
            onSnippet = actions.onSnippet,
            onPasteClipboard = actions.onPasteClipboard,
            onToggleKeyboard = focusAndShowKeyboard,
            onCustomizeStrip = actions.onOpenSettings
        )
    }

    if (workspaceSheetOpen && tabs.isNotEmpty()) {
        WorkspaceBottomSheet(
            tabs = tabs,
            activePaneId = snapshot.activePaneId,
            focusedTabId = sheetFocusedTabId,
            onSelectPane = actions.onSelectPane,
            onCreateTab = actions.onCreateTab,
            onSplitPane = actions.onSplitPane,
            onCloseExitedPane = actions.onCloseExitedPane,
            onDismiss = { workspaceSheetOpen = false }
        )
    }

    if (historySheetOpen) {
        CommandHistorySheet(
            history = state.commandHistory,
            recordingEnabled = state.recordCommandHistory,
            onSelectToEdit = { picked ->
                composerText = picked
                if (!state.bufferedPromptMode) actions.onBufferedPromptModeChange(true)
                focusAndShowKeyboard()
            },
            onRunNow = actions.onRunHistoryCommand,
            onPinAsSnippet = actions.onPinHistoryAsSnippet,
            onDeleteEntry = actions.onDeleteHistoryEntry,
            onClearAll = actions.onClearHistory,
            onDismiss = { historySheetOpen = false }
        )
    }
}
