package com.ghosttyunion.android.viewmodel

import androidx.lifecycle.ViewModel
import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.input.QuickKeyStripConfig
import com.ghosttyunion.android.input.TerminalKeyEncoder
import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.nativebridge.NativeFileReceiverBridge
import com.ghosttyunion.android.network.JvmFileReceiverBridge
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.RelayTransportFactory
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.SessionCallbacks
import com.ghosttyunion.android.network.SessionStateMachine
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.network.TerminalSessionSink
import com.ghosttyunion.android.notifications.PaneNotificationPolicy
import com.ghosttyunion.android.notifications.PaneNotifier
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.HostProfileStore
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.SharedFileStore
import com.ghosttyunion.android.ui.TerminalLayoutPolicy
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import java.util.concurrent.atomic.AtomicBoolean

class SessionViewModel(
    private val hostStore: HostProfileStore,
    private val uiPrefs: MobileUiPreferences,
    private val terminalSink: TerminalSessionSink,
    private val scrollDeltaFn: (Int) -> Boolean,
    noiseFactory: NoiseBridgeFactory,
    transportFactoryBuilder: (onTransportSelected: (ActiveTransportMode) -> Unit) -> RelayTransportFactory,
    private val paneNotifier: PaneNotifier,
    private val sharedFileStore: SharedFileStore,
    private val generateKeypair: () -> Array<String>?,
    fileReceiver: NativeFileReceiverBridge? = null,
    private val notificationPolicy: PaneNotificationPolicy = PaneNotificationPolicy(),
    private val keyEncoder: TerminalKeyEncoder = TerminalKeyEncoder(),
    private val nowMs: () -> Long = System::currentTimeMillis,
    private val requiresNotificationPermissionPrompt: () -> Boolean = { true },
    private val onObservabilityEvent: (ObservabilityEvent) -> Unit = {},
    attachNetworkMonitor: ((SessionStateMachine) -> AutoCloseable)? = null,
    private val onCloseNativeResources: () -> Unit = {}
) : ViewModel() {
    @Volatile private var isAppInForeground = false
    @Volatile private var notificationPermPrompted = false
    @Volatile private var pendingFocusPaneId: String? = null
    private val notifyStateLock = Any()
    private var lastObservedPanes: List<PaneSummary> = emptyList()
    private var lastObservedHostId: String? = null
    private val cleanedUp = AtomicBoolean(false)

    private val _uiState = MutableStateFlow(
        SessionUiState(
            savedHosts = hostStore.loadProfiles().getOrElse { emptyList() },
            quickKeyStripConfig = QuickKeyStripConfig.decode(uiPrefs.quickKeyStripRaw()),
            commandHistory = CommandHistoryState.decode(uiPrefs.commandHistoryRaw()),
            recordCommandHistory = uiPrefs.recordCommandHistory(),
            accessoryBarMode = uiPrefs.accessoryBarMode(),
            allowScreenshots = uiPrefs.allowScreenshots(),
            displaySettings = uiPrefs.displaySettings(),
            notificationSettings = uiPrefs.notificationSettings(),
            bufferedPromptMode = uiPrefs.bufferedPromptMode()
        )
    )
    val uiState: StateFlow<SessionUiState> = _uiState.asStateFlow()

    private val _notificationPermissionRequests = MutableSharedFlow<Unit>(extraBufferCapacity = 1)
    val notificationPermissionRequests: SharedFlow<Unit> = _notificationPermissionRequests.asSharedFlow()

    @Volatile private var machineRef: SessionStateMachine? = null
    internal val sessionMachine: SessionStateMachine
    private val networkMonitorHandle: AutoCloseable?

    init {
        val transportFactory = transportFactoryBuilder { mode ->
            machineRef?.onTransportModeSelected(mode)
        }
        val callbacks = object : SessionCallbacks {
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
                        settings = _uiState.value.notificationSettings,
                        nowMs = nowMs()
                    )
                    lastObservedPanes = snapshot.panes
                    nextAlerts
                }
                _uiState.update { it.copy(snapshot = snapshot) }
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
                hostStore.saveProfile(profile)
                val updated = hostStore.loadProfiles().getOrElse { emptyList() }
                _uiState.update { it.copy(savedHosts = updated) }
            }

            override fun onObservabilityEvent(event: ObservabilityEvent) {
                this@SessionViewModel.onObservabilityEvent(event)
            }

            override fun onPaneNotification(notification: RemoteWireFrame.PaneNotification) {
                val state = _uiState.value
                val snap = state.snapshot
                val alert = notificationPolicy.evaluateDaemonNotification(
                    frame = notification,
                    hostName = snap.hostName,
                    panes = snap.panes,
                    activePaneId = snap.activePaneId,
                    isAppInForeground = isAppInForeground,
                    settings = state.notificationSettings,
                    nowMs = nowMs()
                )
                if (alert != null) {
                    paneNotifier.post(alert)
                }
            }

            override fun onFileReceived(filename: String, mimeType: String, bytes: ByteArray) {
                sharedFileStore.saveAndOpen(filename, mimeType, bytes).onFailure { err ->
                    this@SessionViewModel.onObservabilityEvent(
                        ObservabilityEvent(
                            ObservabilitySeamType.BOUNDARY_FAULT,
                            "handoff.file.write_failed",
                            err.javaClass.simpleName
                        )
                    )
                }
            }

            override fun onClearSharedFiles() {
                sharedFileStore.wipeAll()
            }
        }
        sessionMachine = SessionStateMachine(
            transportFactory = transportFactory,
            noiseFactory = noiseFactory,
            terminalSink = terminalSink,
            callbacks = callbacks,
            pauseOnScreenOff = {
                val ns = _uiState.value.notificationSettings
                !(ns.notificationsEnabled && ns.keepAlertsOnScreenOff)
            },
            fileReceiver = fileReceiver ?: JvmFileReceiverBridge()
        )
        machineRef = sessionMachine
        networkMonitorHandle = attachNetworkMonitor?.invoke(sessionMachine)
    }

    fun pairUri(rawUri: String) {
        val parsed = PairingUriValidator.parsePairingUri(rawUri).getOrElse {
            _uiState.update { s -> s.copy(pairingError = it.message ?: "Invalid pairing URI") }
            return
        }
        val kp = generateKeypair()
        if (kp == null || kp.size != 2) {
            parsed.wipeSecrets()
            _uiState.update { it.copy(pairingError = "Failed to generate device keypair") }
            return
        }
        _uiState.update { it.copy(pairingError = null) }
        sessionMachine.startPairing(parsed, kp[0], kp[1])
        parsed.wipeSecrets()
    }

    fun connectHost(host: PairedHostProfile) {
        _uiState.update { it.copy(pairingError = null) }
        sessionMachine.connect(host)
    }

    fun updateDirectEndpoint(hostId: String, endpoint: String) {
        hostStore.updateDirectEndpoint(hostId, endpoint)
        val updated = hostStore.loadProfiles().getOrElse { emptyList() }
        _uiState.update { it.copy(savedHosts = updated) }
    }

    fun forgetHost(hostId: String) {
        hostStore.removeProfile(hostId)
        val updated = hostStore.loadProfiles().getOrElse { emptyList() }
        _uiState.update { it.copy(savedHosts = updated) }
    }

    fun disconnect() = sessionMachine.disconnect()
    fun reconnect() = sessionMachine.reconnect()

    fun selectPane(paneId: String) {
        paneNotifier.cancelForPane(paneId)
        sessionMachine.selectPane(paneId)
    }

    fun createTab() = sessionMachine.requestCreateTab()
    fun splitPane(paneId: String) = sessionMachine.requestSplitPane(paneId)
    fun closeExitedPane(paneId: String) = sessionMachine.requestCloseExitedPane(paneId)
    fun takeControl() = sessionMachine.takeControl()

    fun tapCtrl() {
        val next = keyEncoder.tapCtrl()
        _uiState.update { it.copy(ctrlState = next) }
    }

    fun tapAlt() {
        val next = keyEncoder.tapAlt()
        _uiState.update { it.copy(altState = next) }
    }

    fun sendAccessoryKey(key: AccessoryKey) {
        val bytes = keyEncoder.encodeAccessory(
            key = key,
            appCursorKeys = _uiState.value.snapshot.renderFrame.isAppCursorKeys
        )
        _uiState.update { it.copy(ctrlState = keyEncoder.ctrlState, altState = keyEncoder.altState) }
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    fun sendQuickText(text: String) {
        val bytes = keyEncoder.encodeTextInput(text)
        _uiState.update { it.copy(ctrlState = keyEncoder.ctrlState, altState = keyEncoder.altState) }
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    fun sendSnippet(text: String, sendEnter: Boolean) {
        val bytes = keyEncoder.encodePromptComposerSubmit(text, submitEnter = sendEnter)
        if (bytes.isNotEmpty()) sessionMachine.sendUserInput(bytes)
    }

    fun submitComposer(text: String) {
        sessionMachine.sendUserInput(keyEncoder.encodePromptComposerSubmit(text))
        if (_uiState.value.recordCommandHistory) {
            recordCommandHistory(text)
        }
    }

    fun runHistoryCommand(command: String) {
        sessionMachine.sendUserInput(keyEncoder.encodePromptComposerSubmit(command))
        if (_uiState.value.recordCommandHistory) {
            recordCommandHistory(command)
        }
    }

    fun deleteHistoryEntry(command: String) {
        val next = _uiState.value.commandHistory.remove(command)
        uiPrefs.setCommandHistoryRaw(next.encode())
        _uiState.update { it.copy(commandHistory = next) }
    }

    fun clearCommandHistory() {
        val next = _uiState.value.commandHistory.clear()
        uiPrefs.setCommandHistoryRaw(next.encode())
        _uiState.update { it.copy(commandHistory = next) }
    }

    fun pinHistoryAsSnippet(command: String) {
        val label = CommandHistoryState.deriveSnippetLabel(command)
        val current = _uiState.value.quickKeyStripConfig
        val next = current.withSnippetAdded(label, command, sendEnter = false)
        if (next != current) {
            setQuickKeyStripConfig(next)
        }
    }

    fun pasteClipboardText(clip: String) {
        if (clip.isEmpty()) return
        // Fail-safe against paste injection: try safe paste first; route rejected multi-line
        // clipboard content into the multiline composer for explicit operator review.
        if (!sessionMachine.sendClipboardPaste(clip, allowUnsafe = false)) {
            _uiState.update { it.copy(composerDraft = clip) }
        }
    }

    fun consumeComposerDraft() {
        _uiState.update { it.copy(composerDraft = null) }
    }

    fun setZoomFactor(next: Float) {
        _uiState.update { it.copy(zoomFactor = TerminalLayoutPolicy.clampZoomFactor(next)) }
    }

    fun scrollDelta(delta: Int) {
        if (scrollDeltaFn(delta)) {
            val snap = sessionMachine.snapshot()
            _uiState.update { it.copy(snapshot = snap) }
        }
    }

    fun sendMouseEvent(action: Int, button: Int, col: Int, row: Int, mods: Int) {
        sessionMachine.sendMouseEvent(action, button, col, row, mods)
    }

    fun sendRawInput(bytes: ByteArray) = sessionMachine.sendUserInput(bytes)
    fun scrollToBottom() = sessionMachine.scrollToBottom()
    fun updateViewportDimensions(cols: Int, rows: Int) = sessionMachine.updateViewportDimensions(cols, rows)
    fun onDebouncedResize(cols: Int, rows: Int) = sessionMachine.onDebouncedResize(cols, rows)
    fun requestOpenFile(path: String) = sessionMachine.requestOpenFile(path)
    fun dismissFileTransferStatus() = sessionMachine.dismissFileTransferStatus()

    fun setAllowScreenshots(allow: Boolean) {
        uiPrefs.setAllowScreenshots(allow)
        _uiState.update { it.copy(allowScreenshots = allow) }
    }

    fun setNotificationSettings(next: NotificationSettings) {
        val turningOn = !_uiState.value.notificationSettings.notificationsEnabled && next.notificationsEnabled
        uiPrefs.setNotificationsEnabled(next.notificationsEnabled)
        uiPrefs.setNotifyActionFinished(next.notifyActionFinished)
        uiPrefs.setNotifyNeedsAttention(next.notifyNeedsAttention)
        uiPrefs.setKeepAlertsOnScreenOff(next.keepAlertsOnScreenOff)
        _uiState.update { it.copy(notificationSettings = next) }
        if (turningOn) {
            notificationPermPrompted = false
            maybeRequestNotificationPermission()
        }
    }

    fun setFitWidth(fitWidth: Boolean) {
        uiPrefs.setFitWidth(fitWidth)
        _uiState.update { it.copy(displaySettings = uiPrefs.displaySettings()) }
    }

    fun setMinColumns(minColumns: Int) {
        uiPrefs.setMinColumns(minColumns)
        _uiState.update { it.copy(displaySettings = uiPrefs.displaySettings()) }
    }

    fun setFontSizeDp(sizeDp: Float) {
        uiPrefs.setFontSizeDp(sizeDp)
        _uiState.update { it.copy(displaySettings = uiPrefs.displaySettings()) }
    }

    fun setBufferedPromptMode(enabled: Boolean) {
        uiPrefs.setBufferedPromptMode(enabled)
        _uiState.update { it.copy(bufferedPromptMode = enabled) }
    }

    fun setQuickKeyStripConfig(cfg: QuickKeyStripConfig) {
        uiPrefs.setQuickKeyStripRaw(cfg.encode())
        _uiState.update { it.copy(quickKeyStripConfig = cfg) }
    }

    fun setAccessoryBarMode(mode: AccessoryBarMode) {
        uiPrefs.setAccessoryBarMode(mode)
        _uiState.update { it.copy(accessoryBarMode = mode) }
    }

    fun setRecordCommandHistory(enabled: Boolean) {
        uiPrefs.setRecordCommandHistory(enabled)
        _uiState.update { it.copy(recordCommandHistory = enabled) }
    }

    fun onFocusPaneIntent(targetPaneId: String?) {
        if (!targetPaneId.isNullOrBlank()) {
            pendingFocusPaneId = targetPaneId
            applyPendingFocusPaneIfAvailable(sessionMachine.snapshot())
        }
    }

    fun onForegroundChanged(inForeground: Boolean) {
        isAppInForeground = inForeground
    }

    fun onAppResumed(isInteractive: Boolean) {
        isAppInForeground = true
        sessionMachine.onAppResumed(isInteractive)
        sessionMachine.snapshot().activePaneId?.let { paneNotifier.cancelForPane(it) }
    }

    private fun recordCommandHistory(command: String) {
        val current = _uiState.value.commandHistory
        val next = current.record(command)
        if (next != current) {
            uiPrefs.setCommandHistoryRaw(next.encode())
            _uiState.update { it.copy(commandHistory = next) }
        }
    }

    private fun maybeRequestNotificationPermission() {
        if (!requiresNotificationPermissionPrompt()) return
        if (!_uiState.value.notificationSettings.notificationsEnabled || paneNotifier.hasPermission()) return
        if (notificationPermPrompted) return
        notificationPermPrompted = true
        _notificationPermissionRequests.tryEmit(Unit)
    }

    private fun applyPendingFocusPaneIfAvailable(snapshot: SessionUiSnapshot) {
        val target = pendingFocusPaneId ?: return
        if (snapshot.panes.any { it.paneId == target }) {
            pendingFocusPaneId = null
            paneNotifier.cancelForPane(target)
            sessionMachine.selectPane(target)
        }
    }

    internal fun closeForTesting() = cleanup()

    override fun onCleared() {
        cleanup()
        super.onCleared()
    }

    private fun cleanup() {
        if (!cleanedUp.compareAndSet(false, true)) return
        networkMonitorHandle?.close()
        sessionMachine.close()
        onCloseNativeResources()
        sharedFileStore.wipeAll()
    }
}
