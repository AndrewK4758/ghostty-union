package com.ghosttyunion.android.ui

import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.storage.AccessoryBarMode

data class SessionActions(
    val onAccessoryBarModeChange: (AccessoryBarMode) -> Unit = {},
    val onComposerDraftConsumed: () -> Unit = {},
    val onSelectPane: (String) -> Unit = {},
    val onCreateTab: () -> Unit = {},
    val onSplitPane: (String) -> Unit = {},
    val onCloseExitedPane: (String) -> Unit = {},
    val onTapCtrl: () -> Unit = {},
    val onTapAlt: () -> Unit = {},
    val onAccessoryKey: (AccessoryKey) -> Unit = {},
    val onQuickText: (String) -> Unit = {},
    val onSnippet: (text: String, sendEnter: Boolean) -> Unit = { _, _ -> },
    val onSubmitComposer: (String) -> Unit = {},
    val onRunHistoryCommand: (String) -> Unit = {},
    val onDeleteHistoryEntry: (String) -> Unit = {},
    val onClearHistory: () -> Unit = {},
    val onPinHistoryAsSnippet: (String) -> Unit = {},
    val onPasteClipboard: () -> Unit = {},
    val onCopySelection: (String) -> Unit = {},
    val onTakeControl: () -> Unit = {},
    val onZoomFactorChange: (Float) -> Unit = {},
    val onFontSizeDpChange: (Float) -> Unit = {},
    val onScrollDelta: (Int) -> Unit = {},
    val onSendMouseEvent: (action: Int, button: Int, col: Int, row: Int, mods: Int) -> Unit = { _, _, _, _, _ -> },
    val onSendRawInput: (ByteArray) -> Unit = {},
    val onScrollToBottom: () -> Unit = {},
    val onViewportDimensionsMeasured: (Int, Int) -> Unit = { _, _ -> },
    val onDebouncedResize: (Int, Int) -> Unit = { _, _ -> },
    val onReconnect: () -> Unit = {},
    val onOpenSettings: () -> Unit = {},
    val onOpenHostSwitcher: () -> Unit = {},
    val onBufferedPromptModeChange: (Boolean) -> Unit = {},
    val onRequestOpenFile: (String) -> Unit = {},
    val onDismissFileTransferStatus: () -> Unit = {},
    val onDisconnect: () -> Unit = {}
)
