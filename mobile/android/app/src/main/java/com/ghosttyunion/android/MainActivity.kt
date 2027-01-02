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
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.StickyAltState
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.input.TerminalKeyEncoder
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeBridge
import com.ghosttyunion.android.nativebridge.NativeFileReceiverBridge
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NativeSnapshotAssemblerBridge
import com.ghosttyunion.android.nativebridge.NativeTerminalBridge
import com.ghosttyunion.android.network.AndroidNetworkAndScreenMonitor
import com.ghosttyunion.android.network.DirectNoiseTcpTransport
import com.ghosttyunion.android.network.FallbackRelayTransport
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.OkHttpRelayTransport
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.SessionCallbacks
import com.ghosttyunion.android.network.SessionStateMachine
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.network.TerminalSessionSink
import com.ghosttyunion.android.notifications.AndroidPaneNotifier
import com.ghosttyunion.android.notifications.PaneNotificationPolicy
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.AndroidKeystoreCryptoEngine
import com.ghosttyunion.android.storage.DeviceKeystoreStore
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.SharedFileCache
import com.ghosttyunion.android.storage.TerminalDisplaySettings
import com.ghosttyunion.android.ui.HostSwitcherSheet
import com.ghosttyunion.android.ui.MobileSettingsSheet
import com.ghosttyunion.android.ui.PairingScreen
import com.ghosttyunion.android.ui.SessionScreen
import com.ghosttyunion.android.ui.TerminalLayoutPolicy
import kotlinx.coroutines.flow.MutableStateFlow
import java.io.File

class MainActivity : ComponentActivity() {
    private lateinit var store: DeviceKeystoreStore
    private lateinit var uiPrefs: MobileUiPreferences
    private lateinit var terminalBridge: NativeTerminalBridge
    private lateinit var snapshotAssembler: NativeSnapshotAssemblerBridge
    private lateinit var fileReceiver: NativeFileReceiverBridge
    private lateinit var sessionMachine: SessionStateMachine
    private lateinit var monitor: AndroidNetworkAndScreenMonitor
    private lateinit var paneNotifier: AndroidPaneNotifier
    private val notificationPolicy = PaneNotificationPolicy()
    private val keyEncoder = TerminalKeyEncoder()
    private val notificationPermLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { /* Permission result handled dynamically in AndroidPaneNotifier.hasPermission(). */ }
    @Volatile private var isAppInForeground = false
    @Volatile private var notificationPermPrompted = false
    @Volatile private var pendingFocusPaneId: String? = null
    private val notifyStateLock = Any()
    private var lastObservedPanes: List<PaneSummary> = emptyList()
    private var lastObservedHostId: String? = null

    private val uiState = MutableStateFlow(SessionUiSnapshot())
    private val savedHosts = MutableStateFlow<List<PairedHostProfile>>(emptyList())
    private val ctrlState = MutableStateFlow(StickyCtrlState.OFF)
    private val altState = MutableStateFlow(StickyAltState.OFF)
    private val quickKeyStripConfig = MutableStateFlow(QuickKeyStripConfig.defaultConfig())
    private val commandHistory = MutableStateFlow(CommandHistoryState())
    private val recordCommandHistory = MutableStateFlow(MobileUiPreferences.DEFAULT_RECORD_COMMAND_HISTORY)
    private val accessoryBarMode = MutableStateFlow(AccessoryBarMode.KEYS)
    private val pairingError = MutableStateFlow<String?>(null)
    private val composerDraft = MutableStateFlow<String?>(null)
    private val allowScreenshots = MutableStateFlow(MobileUiPreferences.DEFAULT_ALLOW_SCREENSHOTS)
    private val displaySettings = MutableStateFlow(TerminalDisplaySettings())
    private val notificationSettings = MutableStateFlow(NotificationSettings())
    private val bufferedPromptMode = MutableStateFlow(MobileUiPreferences.DEFAULT_BUFFERED_PROMPT_MODE)
    private val zoomFactor = MutableStateFlow(1f)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
        )
        // Default fail-closed FLAG_SECURE protects live terminal output and pairing URIs
        // unless the operator explicitly enables "Allow screenshots" in Settings.
        uiPrefs = MobileUiPreferences(applicationContext)
        val initialAllowScreenshots = uiPrefs.allowScreenshots()
        allowScreenshots.value = initialAllowScreenshots
        displaySettings.value = uiPrefs.displaySettings()
        notificationSettings.value = uiPrefs.notificationSettings()
        bufferedPromptMode.value = uiPrefs.bufferedPromptMode()
        quickKeyStripConfig.value = QuickKeyStripConfig.decode(uiPrefs.quickKeyStripRaw())
        commandHistory.value = CommandHistoryState.decode(uiPrefs.commandHistoryRaw())
        recordCommandHistory.value = uiPrefs.recordCommandHistory()
        accessoryBarMode.value = uiPrefs.accessoryBarMode()
        MobileUiPreferences.applyScreenshotPolicy(window, initialAllowScreenshots)
        paneNotifier = AndroidPaneNotifier(applicationContext)
        captureFocusPaneIntent(intent)

        NativeBridge.ensureLoaded()
        terminalBridge = requireNotNull(NativeBridge.openTerminal(80, 24)) {
            "Failed to initialize native terminal bridge"
        }
        snapshotAssembler = NativeBridge.openSnapshotAssembler()
        fileReceiver = NativeBridge.openFileReceiver()

        store = DeviceKeystoreStore(
            storeFile = File(filesDir, "paired_hosts.enc"),
            crypto = AndroidKeystoreCryptoEngine(),
            onEvent = ::recordObservabilityEvent
        )
        savedHosts.value = store.loadProfiles().getOrElse { emptyList() }

        val sink = object : TerminalSessionSink {
            override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? =
                NativeBridge.nativeDecompressDelta(payload, codec)

            override fun beginSnapshot(
                paneId: String,
                seq: Long,
                format: Int,
                codec: Int,
                vtVersion: String
            ): Boolean = snapshotAssembler.begin(paneId, seq, format, codec, vtVersion)

            override fun feedSnapshotChunk(
                paneId: String,
                seq: Long,
                chunkIndex: Int,
                data: ByteArray
            ): Boolean = snapshotAssembler.feed(paneId, seq, chunkIndex, data)

            override fun finishSnapshot(
                paneId: String,
                seq: Long,
                sha256: ByteArray,
                uncompressedSize: Long
            ): ByteArray? = snapshotAssembler.finish(paneId, seq, sha256, uncompressedSize)

            override fun applyDelta(plainVtBytes: ByteArray): Boolean =
                terminalBridge.feedVt(plainVtBytes)

            override fun applyBinarySnapshot(snapshotBytes: ByteArray): Boolean =
                terminalBridge.applyBinarySnapshot(snapshotBytes)

            override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean =
                terminalBridge.applyFormatterSnapshot(vtBytes, cols, rows)

            override fun resize(cols: Int, rows: Int): Boolean = terminalBridge.resize(cols, rows)

            override fun scrollToBottom(): Boolean = terminalBridge.scrollToBottom()

            override fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray? =
                terminalBridge.encodePaste(text, allowUnsafe)

            override fun encodeMouseEvent(
                action: Int,
                button: Int,
                col: Int,
                row: Int,
                mods: Int
            ): ByteArray? = terminalBridge.encodeMouseEvent(action, button, col, row, mods)

            override fun currentRenderFrame(): TerminalRenderFrame =
                terminalBridge.packRenderFrame()?.let { TerminalRenderFrame.decode(it) }
                    ?: TerminalRenderFrame.EMPTY
        }

        val noiseFactory = object : NoiseBridgeFactory {
            override fun create(
                clientPrivateKeyB64: String,
                expectedHostPubB64: String
            ): NativeNoiseBridge? =
                NativeBridge.openNoiseSession(clientPrivateKeyB64, expectedHostPubB64)
        }

        val fallbackTransport = FallbackRelayTransport(
            directTransport = DirectNoiseTcpTransport(),
            relayTransport = OkHttpRelayTransport(allowLoopbackWs = false),
            onTransportSelected = { mode ->
                if (::sessionMachine.isInitialized) {
                    sessionMachine.onTransportModeSelected(mode)
                }
            }
        )

        sessionMachine = SessionStateMachine(
            transportFactory = fallbackTransport,
            noiseFactory = noiseFactory,
            terminalSink = sink,
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {
                    val alerts = synchronized(notifyStateLock) {
                        if (snapshot.activeHostId != lastObservedHostId) {
                            lastObservedHostId = snapshot.activeHostId
                            lastObservedPanes = emptyList()
                            notificationPolicy.reset()
                        }
                        val nextAlerts = notificationPolicy.evaluateWorkspaceTransitions(
                            prevPanes = lastObservedPanes,
                            nextPanes = snapshot.panes,
                            hostName = snapshot.hostName,
                            activePaneId = snapshot.activePaneId,
                            isAppInForeground = isAppInForeground,
                            settings = notificationSettings.value,
                            nowMs = System.currentTimeMillis()
                        )
                        lastObservedPanes = snapshot.panes
                        nextAlerts
                    }
                    uiState.value = snapshot
                    if (snapshot.status == ConnectionStatus.CONNECTED) {
                        maybeRequestNotificationPermission()
                        applyPendingFocusPaneIfAvailable(snapshot)
                    }
                    if (isAppInForeground) {
                        snapshot.activePaneId?.let { paneNotifier.cancelForPane(it) }
                    }
                    for (alert in alerts) {
                        paneNotifier.post(alert)
                    }
                }

                override fun onPaired(profile: PairedHostProfile) {
                    store.saveProfile(profile)
                    savedHosts.value = store.loadProfiles().getOrElse { emptyList() }
                }

                override fun onObservabilityEvent(event: ObservabilityEvent) {
                    recordObservabilityEvent(event)
                }

                override fun onPaneNotification(notification: RemoteWireFrame.PaneNotification) {
                    val snap = uiState.value
                    val alert = notificationPolicy.evaluateDaemonNotification(
                        frame = notification,
                        hostName = snap.hostName,
                        panes = snap.panes,
                        activePaneId = snap.activePaneId,
                        isAppInForeground = isAppInForeground,
                        settings = notificationSettings.value,
                        nowMs = System.currentTimeMillis()
                    )
                    if (alert != null) {
                        paneNotifier.post(alert)
                    }
                }

                override fun onFileReceived(filename: String, mimeType: String, bytes: ByteArray) {
                    val saved = try {
                        SharedFileCache.writeFile(applicationContext, filename, bytes)
                    } catch (e: Exception) {
                        recordObservabilityEvent(
                            ObservabilityEvent(
                                com.ghosttyunion.android.model.ObservabilitySeamType.BOUNDARY_FAULT,
                                "handoff.file.write_failed",
                                e.javaClass.simpleName
                            )
                        )
                        return
                    }
                    runOnUiThread {
                        if (!SharedFileCache.openInExternalApp(applicationContext, saved, mimeType)) {
                            recordObservabilityEvent(
                                ObservabilityEvent(
                                    com.ghosttyunion.android.model.ObservabilitySeamType.BOUNDARY_FAULT,
                                    "handoff.file.open_failed",
                                    "no_viewer"
                                )
                            )
                        }
                    }
                }

                override fun onClearSharedFiles() {
                    SharedFileCache.wipeAll(applicationContext)
                }
            },
            pauseOnScreenOff = {
                val ns = notificationSettings.value
                !(ns.notificationsEnabled && ns.keepAlertsOnScreenOff)
            },
            fileReceiver = fileReceiver
        )

        monitor = AndroidNetworkAndScreenMonitor(
            context = applicationContext,
            onNetworkChanged = { handle -> sessionMachine.onNetworkChanged(handle) },
            onScreenOff = { sessionMachine.onScreenOff() },
            onScreenOn = { sessionMachine.onScreenOn() },
            onNetworkValidated = { handle -> sessionMachine.onNetworkValidated(handle) }
        )
        monitor.start()

        setContent {
            MaterialTheme(colorScheme = darkColorScheme()) {
                val snap by uiState.collectAsState()
                val hosts by savedHosts.collectAsState()
                val ctrl by ctrlState.collectAsState()
                val alt by altState.collectAsState()
                val stripCfg by quickKeyStripConfig.collectAsState()
                val history by commandHistory.collectAsState()
                val saveHistory by recordCommandHistory.collectAsState()
                val barMode by accessoryBarMode.collectAsState()
                val err by pairingError.collectAsState()
                val draft by composerDraft.collectAsState()
                val allowShots by allowScreenshots.collectAsState()
                val dispSettings by displaySettings.collectAsState()
                val notifySettings by notificationSettings.collectAsState()
                val promptMode by bufferedPromptMode.collectAsState()
                val zoom by zoomFactor.collectAsState()
                var showSettings by remember { mutableStateOf(false) }
                var showHostSwitcher by remember { mutableStateOf(false) }

                if (snap.status == ConnectionStatus.DISCONNECTED || snap.status == ConnectionStatus.AUTH_ERROR) {
                    PairingScreen(
                        savedHosts = hosts,
                        errorMessage = err ?: snap.lastErrorReason,
                        onPairUri = ::handlePairUri,
                        onConnectHost = { host ->
                            pairingError.value = null
                            sessionMachine.connect(host)
                        },
                        onForgetHost = { hostId ->
                            store.removeProfile(hostId)
                            savedHosts.value = store.loadProfiles().getOrElse { emptyList() }
                        },
                        onOpenSettings = { showSettings = true }
                    )
                } else {
                    SessionScreen(
                        snapshot = snap,
                        ctrlState = ctrl,
                        altState = alt,
                        quickKeyStripConfig = stripCfg,
                        commandHistory = history,
                        recordCommandHistory = saveHistory,
                        accessoryBarMode = barMode,
                        onAccessoryBarModeChange = ::handleAccessoryBarModeChanged,
                        composerDraft = draft,
                        displaySettings = dispSettings,
                        zoomFactor = zoom,
                        onComposerDraftConsumed = { composerDraft.value = null },
                        onSelectPane = {
                            paneNotifier.cancelForPane(it)
                            sessionMachine.selectPane(it)
                        },
                        onCreateTab = { sessionMachine.requestCreateTab() },
                        onSplitPane = { sessionMachine.requestSplitPane(it) },
                        onCloseExitedPane = { sessionMachine.requestCloseExitedPane(it) },
                        onTapCtrl = { ctrlState.value = keyEncoder.tapCtrl() },
                        onTapAlt = { altState.value = keyEncoder.tapAlt() },
                        onAccessoryKey = ::handleAccessoryKey,
                        onQuickText = ::handleQuickText,
                        onSnippet = ::handleSnippet,
                        onSubmitComposer = { text ->
                            sessionMachine.sendUserInput(keyEncoder.encodePromptComposerSubmit(text))
                            if (recordCommandHistory.value) {
                                handleRecordCommandHistory(text)
                            }
                        },
                        onRunHistoryCommand = ::handleRunHistoryCommand,
                        onDeleteHistoryEntry = ::handleDeleteHistoryEntry,
                        onClearHistory = ::handleClearCommandHistory,
                        onPinHistoryAsSnippet = ::handlePinHistoryAsSnippet,
                        onPasteClipboard = ::handlePasteClipboard,
                        onCopySelection = ::handleCopySelection,
                        onTakeControl = { sessionMachine.takeControl() },
                        onZoomFactorChange = { next ->
                            zoomFactor.value = TerminalLayoutPolicy.clampZoomFactor(next)
                        },
                        onFontSizeDpChange = ::handleFontSizeDpChanged,
                        onScrollDelta = { delta ->
                            if (terminalBridge.scrollDelta(delta)) {
                                uiState.value = sessionMachine.snapshot()
                            }
                        },
                        onSendMouseEvent = { action, button, col, row, mods ->
                            sessionMachine.sendMouseEvent(action, button, col, row, mods)
                        },
                        onSendRawInput = { bytes -> sessionMachine.sendUserInput(bytes) },
                        onScrollToBottom = { sessionMachine.scrollToBottom() },
                        onViewportDimensionsMeasured = { c, r ->
                            sessionMachine.updateViewportDimensions(c, r)
                        },
                        onDebouncedResize = { c, r -> sessionMachine.onDebouncedResize(c, r) },
                        onReconnect = { sessionMachine.reconnect() },
                        onOpenSettings = { showSettings = true },
                        onOpenHostSwitcher = { showHostSwitcher = true },
                        bufferedPromptMode = promptMode,
                        onBufferedPromptModeChange = ::handleBufferedPromptModeChanged,
                        onRequestOpenFile = { sessionMachine.requestOpenFile(it) },
                        onDismissFileTransferStatus = { sessionMachine.dismissFileTransferStatus() },
                        onDisconnect = { sessionMachine.disconnect() }
                    )
                }

                if (showHostSwitcher) {
                    HostSwitcherSheet(
                        savedHosts = hosts,
                        activeHostId = snap.activeHostId,
                        activeTransportMode = snap.activeTransportMode,
                        onSwitchHost = { host ->
                            pairingError.value = null
                            sessionMachine.connect(host)
                        },
                        onUpdateDirectEndpoint = { hostId, endpoint ->
                            store.updateDirectEndpoint(hostId, endpoint)
                            savedHosts.value = store.loadProfiles().getOrElse { emptyList() }
                        },
                        onForgetHost = { hostId ->
                            store.removeProfile(hostId)
                            savedHosts.value = store.loadProfiles().getOrElse { emptyList() }
                        },
                        onDisconnectAndPair = { sessionMachine.disconnect() },
                        onDismiss = { showHostSwitcher = false }
                    )
                }

                if (showSettings) {
                    MobileSettingsSheet(
                        allowScreenshots = allowShots,
                        onAllowScreenshotsChange = ::handleAllowScreenshotsChanged,
                        notificationSettings = notifySettings,
                        onNotificationSettingsChange = ::handleNotificationSettingsChanged,
                        displaySettings = dispSettings,
                        zoomFactor = zoom,
                        quickKeyStripConfig = stripCfg,
                        accessoryBarMode = barMode,
                        recordCommandHistory = saveHistory,
                        commandHistoryCount = history.entries.size,
                        onQuickKeyStripConfigChange = ::handleQuickKeyStripConfigChanged,
                        onAccessoryBarModeChange = ::handleAccessoryBarModeChanged,
                        onRecordCommandHistoryChange = ::handleRecordCommandHistoryChanged,
                        onClearCommandHistory = ::handleClearCommandHistory,
                        onFitWidthChange = ::handleFitWidthChanged,
                        onMinColumnsChange = ::handleMinColumnsChanged,
                        onFontSizeDpChange = ::handleFontSizeDpChanged,
                        onResetZoom = { zoomFactor.value = 1f },
                        onDismiss = { showSettings = false }
                    )
                }
            }
        }
    }

    private fun handleAllowScreenshotsChanged(allow: Boolean) {
        uiPrefs.setAllowScreenshots(allow)
        allowScreenshots.value = allow
        MobileUiPreferences.applyScreenshotPolicy(window, allow)
    }

    private fun handleNotificationSettingsChanged(next: NotificationSettings) {
        val turningOn = !notificationSettings.value.notificationsEnabled && next.notificationsEnabled
        uiPrefs.setNotificationsEnabled(next.notificationsEnabled)
        uiPrefs.setNotifyActionFinished(next.notifyActionFinished)
        uiPrefs.setNotifyNeedsAttention(next.notifyNeedsAttention)
        uiPrefs.setKeepAlertsOnScreenOff(next.keepAlertsOnScreenOff)
        notificationSettings.value = next
        if (turningOn) {
            notificationPermPrompted = false
            maybeRequestNotificationPermission()
        }
    }

    private fun maybeRequestNotificationPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
        if (!notificationSettings.value.notificationsEnabled || paneNotifier.hasPermission()) return
        if (notificationPermPrompted) return
        notificationPermPrompted = true
        runOnUiThread {
            if (!paneNotifier.hasPermission()) {
                notificationPermLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }
    }

    private fun captureFocusPaneIntent(intent: Intent?) {
        val target = intent?.getStringExtra(AndroidPaneNotifier.EXTRA_FOCUS_PANE_ID)
        if (!target.isNullOrBlank()) {
            pendingFocusPaneId = target
            if (::sessionMachine.isInitialized) {
                applyPendingFocusPaneIfAvailable(sessionMachine.snapshot())
            }
        }
    }

    private fun applyPendingFocusPaneIfAvailable(snapshot: SessionUiSnapshot) {
        val target = pendingFocusPaneId ?: return
        if (snapshot.panes.any { it.paneId == target }) {
            pendingFocusPaneId = null
            paneNotifier.cancelForPane(target)
            sessionMachine.selectPane(target)
        }
    }

    private fun handleFitWidthChanged(fitWidth: Boolean) {
        uiPrefs.setFitWidth(fitWidth)
        displaySettings.value = uiPrefs.displaySettings()
    }

    private fun handleMinColumnsChanged(minColumns: Int) {
        uiPrefs.setMinColumns(minColumns)
        displaySettings.value = uiPrefs.displaySettings()
    }

    private fun handleFontSizeDpChanged(sizeDp: Float) {
        uiPrefs.setFontSizeDp(sizeDp)
        displaySettings.value = uiPrefs.displaySettings()
    }

    private fun handleBufferedPromptModeChanged(enabled: Boolean) {
        uiPrefs.setBufferedPromptMode(enabled)
        bufferedPromptMode.value = enabled
    }

    private fun handleQuickKeyStripConfigChanged(cfg: QuickKeyStripConfig) {
        uiPrefs.setQuickKeyStripRaw(cfg.encode())
        quickKeyStripConfig.value = cfg
    }

    private fun handleAccessoryBarModeChanged(mode: AccessoryBarMode) {
        uiPrefs.setAccessoryBarMode(mode)
        accessoryBarMode.value = mode
    }

    private fun handleRecordCommandHistoryChanged(enabled: Boolean) {
        uiPrefs.setRecordCommandHistory(enabled)
        recordCommandHistory.value = enabled
    }

    private fun handleRecordCommandHistory(command: String) {
        val next = commandHistory.value.record(command)
        if (next != commandHistory.value) {
            commandHistory.value = next
            uiPrefs.setCommandHistoryRaw(next.encode())
        }
    }

    private fun handleRunHistoryCommand(command: String) {
        sessionMachine.sendUserInput(keyEncoder.encodePromptComposerSubmit(command))
        if (recordCommandHistory.value) {
            handleRecordCommandHistory(command)
        }
    }

    private fun handleDeleteHistoryEntry(command: String) {
        val next = commandHistory.value.remove(command)
        commandHistory.value = next
        uiPrefs.setCommandHistoryRaw(next.encode())
    }

    private fun handleClearCommandHistory() {
        val next = commandHistory.value.clear()
        commandHistory.value = next
        uiPrefs.setCommandHistoryRaw(next.encode())
    }

    private fun handlePinHistoryAsSnippet(command: String) {
        val label = CommandHistoryState.deriveSnippetLabel(command)
        val next = quickKeyStripConfig.value.withSnippetAdded(label, command, sendEnter = false)
        if (next != quickKeyStripConfig.value) {
            handleQuickKeyStripConfigChanged(next)
        }
    }

    private fun handleCopySelection(text: String) {
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        cm.setPrimaryClip(ClipData.newPlainText("Ghostty Union", text))
    }

    private fun handleSnippet(text: String, sendEnter: Boolean) {
        val bytes = keyEncoder.encodePromptComposerSubmit(text, submitEnter = sendEnter)
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    private fun handlePairUri(rawUri: String) {
        val parsed = PairingUriValidator.parsePairingUri(rawUri).getOrElse {
            pairingError.value = it.message ?: "Invalid pairing URI"
            return
        }
        val kp = NativeBridge.nativeGenerateKeypair()
        if (kp == null || kp.size != 2) {
            parsed.wipeSecrets()
            pairingError.value = "Failed to generate device keypair"
            return
        }
        pairingError.value = null
        sessionMachine.startPairing(parsed, kp[0], kp[1])
        parsed.wipeSecrets()
    }

    private fun handleAccessoryKey(key: AccessoryKey) {
        val bytes = keyEncoder.encodeAccessory(
            key = key,
            appCursorKeys = uiState.value.renderFrame.isAppCursorKeys
        )
        ctrlState.value = keyEncoder.ctrlState
        altState.value = keyEncoder.altState
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    private fun handleQuickText(text: String) {
        val bytes = keyEncoder.encodeTextInput(text)
        ctrlState.value = keyEncoder.ctrlState
        altState.value = keyEncoder.altState
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    private fun handlePasteClipboard() {
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        val clip = cm.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString().orEmpty()
        if (clip.isEmpty()) return
        // Fail-safe against paste injection: try safe paste first; route rejected multi-line
        // clipboard content into the multiline composer for explicit operator review.
        if (!sessionMachine.sendClipboardPaste(clip, allowUnsafe = false)) {
            composerDraft.value = clip
        }
    }

    private fun recordObservabilityEvent(event: ObservabilityEvent) {
        // Structured zero-secret event hook; intentionally omits any key or token material.
        android.util.Log.i("GhosttyUnion", "${event.seamType}:${event.eventName}:${event.detail}")
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        captureFocusPaneIntent(intent)
    }

    override fun onStart() {
        super.onStart()
        isAppInForeground = true
    }

    override fun onStop() {
        isAppInForeground = false
        super.onStop()
    }

    override fun onResume() {
        super.onResume()
        isAppInForeground = true
        if (::sessionMachine.isInitialized) {
            val pm = getSystemService(Context.POWER_SERVICE) as? PowerManager
            sessionMachine.onAppResumed(pm?.isInteractive ?: true)
            sessionMachine.snapshot().activePaneId?.let { paneNotifier.cancelForPane(it) }
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        if (::monitor.isInitialized) monitor.stop()
        if (::sessionMachine.isInitialized) sessionMachine.close()
        if (::snapshotAssembler.isInitialized) snapshotAssembler.close()
        if (::terminalBridge.isInitialized) terminalBridge.close()
        SharedFileCache.wipeAll(applicationContext)
    }
}
