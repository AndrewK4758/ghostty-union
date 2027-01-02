package com.ghosttyunion.android

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.lifecycle.ViewModelProvider
import com.ghosttyunion.android.di.AppContainer
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.notifications.AndroidPaneNotifier
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.ui.HostSwitcherSheet
import com.ghosttyunion.android.ui.MobileSettingsSheet
import com.ghosttyunion.android.ui.PairingScreen
import com.ghosttyunion.android.ui.SessionActions
import com.ghosttyunion.android.ui.SessionScreen
import com.ghosttyunion.android.viewmodel.SessionViewModel

class MainActivity : ComponentActivity() {
    private lateinit var viewModel: SessionViewModel
    private val notificationPermLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* Permission result handled dynamically in AndroidPaneNotifier.hasPermission(). */ }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
        )
        // Default fail-closed FLAG_SECURE protects live terminal output and pairing URIs
        // unless the operator explicitly enables "Allow screenshots" in Settings.
        val initialAllowScreenshots = MobileUiPreferences(applicationContext).allowScreenshots()
        MobileUiPreferences.applyScreenshotPolicy(window, initialAllowScreenshots)

        val container = AppContainer(applicationContext)
        viewModel = ViewModelProvider(this, container.sessionViewModelFactory())[SessionViewModel::class.java]
        viewModel.onFocusPaneIntent(intent?.getStringExtra(AndroidPaneNotifier.EXTRA_FOCUS_PANE_ID))

        setContent {
            MaterialTheme(colorScheme = darkColorScheme()) {
                val state by viewModel.uiState.collectAsState()
                var showSettings by remember { mutableStateOf(false) }
                var showHostSwitcher by remember { mutableStateOf(false) }

                LaunchedEffect(state.allowScreenshots) {
                    MobileUiPreferences.applyScreenshotPolicy(window, state.allowScreenshots)
                }

                LaunchedEffect(viewModel) {
                    viewModel.notificationPermissionRequests.collect {
                        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                            notificationPermLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
                        }
                    }
                }

                val sessionActions = remember(viewModel) {
                    SessionActions(
                        onAccessoryBarModeChange = viewModel::setAccessoryBarMode,
                        onComposerDraftConsumed = viewModel::consumeComposerDraft,
                        onSelectPane = viewModel::selectPane,
                        onCreateTab = viewModel::createTab,
                        onSplitPane = viewModel::splitPane,
                        onCloseExitedPane = viewModel::closeExitedPane,
                        onTapCtrl = viewModel::tapCtrl,
                        onTapAlt = viewModel::tapAlt,
                        onAccessoryKey = viewModel::sendAccessoryKey,
                        onQuickText = viewModel::sendQuickText,
                        onSnippet = viewModel::sendSnippet,
                        onSubmitComposer = viewModel::submitComposer,
                        onRunHistoryCommand = viewModel::runHistoryCommand,
                        onDeleteHistoryEntry = viewModel::deleteHistoryEntry,
                        onClearHistory = viewModel::clearCommandHistory,
                        onPinHistoryAsSnippet = viewModel::pinHistoryAsSnippet,
                        onPasteClipboard = ::pasteFromSystemClipboard,
                        onCopySelection = ::copyToSystemClipboard,
                        onTakeControl = viewModel::takeControl,
                        onZoomFactorChange = viewModel::setZoomFactor,
                        onFontSizeDpChange = viewModel::setFontSizeDp,
                        onScrollDelta = viewModel::scrollDelta,
                        onSendMouseEvent = viewModel::sendMouseEvent,
                        onSendRawInput = viewModel::sendRawInput,
                        onScrollToBottom = viewModel::scrollToBottom,
                        onViewportDimensionsMeasured = viewModel::updateViewportDimensions,
                        onDebouncedResize = viewModel::onDebouncedResize,
                        onReconnect = viewModel::reconnect,
                        onOpenSettings = { showSettings = true },
                        onOpenHostSwitcher = { showHostSwitcher = true },
                        onBufferedPromptModeChange = viewModel::setBufferedPromptMode,
                        onRequestOpenFile = viewModel::requestOpenFile,
                        onDismissFileTransferStatus = viewModel::dismissFileTransferStatus,
                        onDisconnect = viewModel::disconnect
                    )
                }

                val snap = state.snapshot
                if (snap.status == ConnectionStatus.DISCONNECTED || snap.status == ConnectionStatus.AUTH_ERROR) {
                    PairingScreen(
                        savedHosts = state.savedHosts,
                        errorMessage = state.pairingError ?: snap.lastErrorReason,
                        onPairUri = viewModel::pairUri,
                        onConnectHost = viewModel::connectHost,
                        onForgetHost = viewModel::forgetHost,
                        onOpenSettings = { showSettings = true }
                    )
                } else {
                    SessionScreen(state = state, actions = sessionActions)
                }

                if (showHostSwitcher) {
                    HostSwitcherSheet(
                        savedHosts = state.savedHosts,
                        activeHostId = snap.activeHostId,
                        activeTransportMode = snap.activeTransportMode,
                        onSwitchHost = viewModel::connectHost,
                        onUpdateDirectEndpoint = viewModel::updateDirectEndpoint,
                        onForgetHost = viewModel::forgetHost,
                        onDisconnectAndPair = viewModel::disconnect,
                        onDismiss = { showHostSwitcher = false }
                    )
                }

                if (showSettings) {
                    MobileSettingsSheet(
                        allowScreenshots = state.allowScreenshots,
                        onAllowScreenshotsChange = viewModel::setAllowScreenshots,
                        notificationSettings = state.notificationSettings,
                        onNotificationSettingsChange = viewModel::setNotificationSettings,
                        displaySettings = state.displaySettings,
                        zoomFactor = state.zoomFactor,
                        quickKeyStripConfig = state.quickKeyStripConfig,
                        accessoryBarMode = state.accessoryBarMode,
                        recordCommandHistory = state.recordCommandHistory,
                        commandHistoryCount = state.commandHistory.entries.size,
                        onQuickKeyStripConfigChange = viewModel::setQuickKeyStripConfig,
                        onAccessoryBarModeChange = viewModel::setAccessoryBarMode,
                        onRecordCommandHistoryChange = viewModel::setRecordCommandHistory,
                        onClearCommandHistory = viewModel::clearCommandHistory,
                        onFitWidthChange = viewModel::setFitWidth,
                        onMinColumnsChange = viewModel::setMinColumns,
                        onFontSizeDpChange = viewModel::setFontSizeDp,
                        onResetZoom = { viewModel.setZoomFactor(1f) },
                        onDismiss = { showSettings = false }
                    )
                }
            }
        }
    }

    private fun copyToSystemClipboard(text: String) {
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        cm.setPrimaryClip(ClipData.newPlainText("Ghostty Union", text))
    }

    private fun pasteFromSystemClipboard() {
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        val clip = cm.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString().orEmpty()
        viewModel.pasteClipboardText(clip)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        viewModel.onFocusPaneIntent(intent.getStringExtra(AndroidPaneNotifier.EXTRA_FOCUS_PANE_ID))
    }

    override fun onStart() {
        super.onStart()
        viewModel.onForegroundChanged(true)
    }

    override fun onStop() {
        viewModel.onForegroundChanged(false)
        super.onStop()
    }

    override fun onResume() {
        super.onResume()
        val pm = getSystemService(Context.POWER_SERVICE) as? PowerManager
        viewModel.onAppResumed(pm?.isInteractive ?: true)
    }
}
