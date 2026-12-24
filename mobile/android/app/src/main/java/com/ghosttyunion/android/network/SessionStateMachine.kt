package com.ghosttyunion.android.network

import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.crypto.ParsedPairingUri
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import java.util.UUID

class SessionStateMachine(
    private val transportFactory: RelayTransportFactory,
    private val noiseFactory: NoiseBridgeFactory,
    internal val terminalSink: TerminalSessionSink,
    private val callbacks: SessionCallbacks,
    private val clockUtcSec: () -> Long = { System.currentTimeMillis() / 1000L },
    val inputQueue: InputDedupQueue = InputDedupQueue()
) {
    internal var activeProfile: PairedHostProfile? = null
    internal var primary: SessionSlot? = null
    internal var overlap: SessionSlot? = null
    internal var status: ConnectionStatus = ConnectionStatus.DISCONNECTED
    internal var statusDetail: String = ""
    internal var lastErrorReason: String? = null
    internal var panes: List<PaneSummary> = emptyList()
    internal var activePaneId: String? = null
    internal val lastSeenSeqByPane = HashMap<String, Long>()
    internal val formatterRetriedPanes = HashSet<String>()
    internal var snapshotInFlightFormat: Int = WireFrameCodec.SNAPSHOT_FORMAT_BINARY
    internal var desiredCols: Int = 80
    internal var desiredRows: Int = 24
    internal var leaseAcquireInFlightPane: String? = null
    internal var pausedForScreenOff: Boolean = false
    internal var skewEpochsRemaining: ArrayDeque<Long> = ArrayDeque()
    internal var pendingReconnectFlushPane: String? = null
    internal var awaitingResyncTelemetryPane: String? = null

    private var lastNetworkHandle: Long = -1L
    private var nextPingNonce: Long = 1L
    private val handler = SessionFrameHandler(this)

    @Synchronized
    fun startPairing(
        parsed: ParsedPairingUri,
        clientPrivateKeyB64: String,
        clientPublicKeyB64: String
    ): Boolean {
        val now = clockUtcSec()
        val profile = PairedHostProfile(
            hostId = UUID.randomUUID().toString().lowercase(),
            hostName = parsed.hostName,
            relayUrl = parsed.relayUrl,
            admitHex64 = parsed.admitHex64,
            hostStaticPubB64Url = parsed.hostStaticPubB64Url,
            roomSecretB64Url = parsed.roomSecretB64Url,
            clientPrivateKeyB64Url = clientPrivateKeyB64,
            clientPublicKeyB64Url = clientPublicKeyB64,
            pairedAtUtcSec = now
        )
        closeAllSockets()
        activeProfile = profile
        pausedForScreenOff = false
        lastErrorReason = null
        status = ConnectionStatus.PAIRING
        statusDetail = "Pairing with ${profile.hostName}"
        openSlot(profile, RoomDerivation.roomEpochForUtc(now), isPairing = true, isOverlap = false)
        publishUi()
        return primary != null
    }

    @Synchronized
    fun connect(profile: PairedHostProfile) {
        closeAllSockets()
        activeProfile = profile
        pausedForScreenOff = false
        lastErrorReason = null
        val center = RoomDerivation.roomEpochForUtc(clockUtcSec())
        skewEpochsRemaining = ArrayDeque(RoomDerivation.roomSkewEpochs(center))
        status = ConnectionStatus.CONNECTING
        statusDetail = "Connecting to ${profile.hostName}"
        openSlot(profile, skewEpochsRemaining.removeFirst(), isPairing = false, isOverlap = false)
        publishUi()
    }

    @Synchronized
    fun onNetworkChanged(networkHandle: Long) {
        val prev = lastNetworkHandle
        lastNetworkHandle = networkHandle
        if (prev == -1L || prev == networkHandle) return
        val profile = activeProfile ?: return
        if (pausedForScreenOff || status == ConnectionStatus.AUTH_ERROR ||
            status == ConnectionStatus.DISCONNECTED
        ) return
        status = ConnectionStatus.ROAMING
        statusDetail = "Switching network..."
        reconnectNow(profile)
    }

    @Synchronized
    fun onScreenOff() {
        if (pausedForScreenOff) return
        pausedForScreenOff = true
        closeAllSockets()
        if (activeProfile != null && status != ConnectionStatus.AUTH_ERROR) {
            status = ConnectionStatus.PAUSED_SCREEN_OFF
            statusDetail = "Paused (screen off)"
            publishUi()
        }
    }

    @Synchronized
    fun onScreenOn() {
        if (!pausedForScreenOff) return
        pausedForScreenOff = false
        val profile = activeProfile ?: return
        if (status == ConnectionStatus.AUTH_ERROR) return
        status = ConnectionStatus.RECONNECTING
        statusDetail = "Resuming session..."
        reconnectNow(profile)
    }

    @Synchronized
    fun selectPane(paneId: String) {
        if (activePaneId == paneId) return
        activePaneId = paneId
        formatterRetriedPanes.remove(paneId)
        val slot = primary
        if (slot != null && status == ConnectionStatus.CONNECTED) {
            sendPaneAttach(slot, paneId, forceFormatter = false)
        }
        publishUi()
    }

    @Synchronized
    fun sendUserInput(bytes: ByteArray): Boolean {
        val paneId = activePaneId ?: return false
        if (bytes.isEmpty()) return false
        val item = inputQueue.enqueue(paneId, bytes) ?: return false
        val slot = primary ?: return true
        if (status != ConnectionStatus.CONNECTED) return true

        val pane = panes.find { it.paneId == paneId }
        if (pane != null && pane.leaseHolder != LeaseHolder.MOBILE) {
            requestLease(slot, pane, desiredCols, desiredRows, force = true)
            return true
        }
        sendEncrypted(
            slot,
            RemoteWireFrame.PaneInput(item.paneId, item.clientInstanceId, item.clientInputSeq, item.data)
        )
        return true
    }

    @Synchronized
    fun sendClipboardPaste(text: String, allowUnsafe: Boolean): Boolean {
        val encoded = terminalSink.encodePaste(text, allowUnsafe) ?: return false
        return sendUserInput(encoded)
    }

    @Synchronized
    fun takeControl() {
        val paneId = activePaneId ?: return
        val slot = primary ?: return
        val pane = panes.find { it.paneId == paneId } ?: return
        requestLease(slot, pane, desiredCols, desiredRows, force = true)
    }

    @Synchronized
    fun onDebouncedResize(cols: Int, rows: Int) {
        if (cols <= 0 || rows <= 0) return
        desiredCols = cols
        desiredRows = rows
        terminalSink.resize(cols, rows)
        val slot = primary ?: return
        val paneId = activePaneId ?: return
        val pane = panes.find { it.paneId == paneId } ?: return
        if (status == ConnectionStatus.CONNECTED) {
            requestLease(slot, pane, cols, rows, force = false)
        }
    }

    @Synchronized
    fun disconnect() {
        closeAllSockets()
        activeProfile = null
        pausedForScreenOff = false
        pendingReconnectFlushPane = null
        awaitingResyncTelemetryPane = null
        status = ConnectionStatus.DISCONNECTED
        statusDetail = ""
        publishUi()
    }

    @Synchronized
    fun snapshot(): SessionUiSnapshot = SessionUiSnapshot(
        status = status,
        statusDetail = statusDetail,
        hostName = activeProfile?.hostName.orEmpty(),
        panes = panes,
        activePaneId = activePaneId,
        renderFrame = terminalSink.currentRenderFrame(),
        currentEpoch = primary?.epoch ?: 0L,
        lastErrorReason = lastErrorReason
    )

    internal fun openSlot(
        profile: PairedHostProfile,
        epoch: Long,
        isPairing: Boolean,
        isOverlap: Boolean
    ) {
        val secret = PairingUriValidator.decodeBase64UrlNoPad32(profile.roomSecretB64Url).getOrElse {
            emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "bad_room_secret")
            return
        }
        val derived = try {
            RoomDerivation.deriveRoom(secret, epoch)
        } finally {
            secret.fill(0)
        }
        val noise = noiseFactory.create(profile.clientPrivateKeyB64Url, profile.hostStaticPubB64Url)
        if (noise == null) {
            emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "noise_init_failed")
            return
        }
        // Pre-bind slot and deferred socket handle BEFORE connect() so fast/synchronous callbacks never race.
        val deferredSocket = DeferredRelaySocketHandle()
        val slot = SessionSlot(deferredSocket, noise, epoch, isPairing, isOverlap)
        if (isOverlap) {
            overlap?.let { closeSlot(it) }
            overlap = slot
        } else {
            primary?.let { closeSlot(it) }
            primary = slot
        }
        val listener = object : RelaySocketListener {
            override fun onOpen(socket: RelaySocketHandle) {
                deferredSocket.attach(socket)
                handleOpen(slot)
            }
            override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {
                deferredSocket.attach(socket)
                handleBinary(slot, bytes)
            }
            override fun onClosed(socket: RelaySocketHandle, code: Int, reason: String) {
                deferredSocket.attach(socket)
                synchronized(this@SessionStateMachine) { handler.handleClosed(slot, code, reason) }
            }
            override fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String) {
                deferredSocket.attach(socket)
                synchronized(this@SessionStateMachine) { handler.handleFailure(slot, httpStatus, message) }
            }
        }
        val realSock = transportFactory.connect(
            RelayConnectParams(profile.relayUrl, derived.roomId, derived.roomToken, profile.admitHex64),
            listener
        )
        deferredSocket.attach(realSock)
    }

    internal fun reconnectNow(profile: PairedHostProfile) {
        closeAllSockets()
        val epoch = RoomDerivation.roomEpochForUtc(clockUtcSec())
        skewEpochsRemaining = ArrayDeque(RoomDerivation.roomSkewEpochs(epoch))
        openSlot(profile, skewEpochsRemaining.removeFirst(), isPairing = false, isOverlap = false)
        publishUi()
    }

    @Synchronized
    private fun handleOpen(slot: SessionSlot) {
        if (slot !== primary && slot !== overlap) return
        val msg1 = if (slot.isPairing) slot.noise.startXX() else slot.noise.startIK()
        if (msg1 == null) {
            emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "handshake_start_failed")
            closeSlot(slot)
            return
        }
        slot.socket.sendBinary(msg1)
    }

    @Synchronized
    private fun handleBinary(slot: SessionSlot, outerBytes: ByteArray) {
        if (slot !== primary && slot !== overlap) return
        if (outerBytes.isNotEmpty() && (outerBytes[0].toInt() and 0xFF) == 0x03 &&
            outerBytes.size > MAX_VALID_TRANSPORT_OUTER_BYTES
        ) {
            emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "outer_transport_frame_too_large")
            lastErrorReason = "Oversized transport frame rejected"
            publishUi()
            return
        }
        val step = slot.noise.handleOuterMessage(outerBytes)
        if (step == null) {
            emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "noise_verify_failed")
            if (slot.isPairing) {
                status = ConnectionStatus.AUTH_ERROR
                lastErrorReason = "Host key verification failed"
                closeAllSockets()
                publishUi()
            } else if (slot === overlap) {
                closeSlot(slot)
                overlap = null
            }
            return
        }
        step.outboundOuter?.let { slot.socket.sendBinary(it) }

        if (step.handshakeCompleted) {
            if (slot.isPairing) {
                activeProfile?.let { callbacks.onPaired(it) }
                status = ConnectionStatus.CONNECTED
                statusDetail = "Connected"
                sendConfirmingPing(slot)
                publishUi()
            } else if (slot.isOverlap) {
                sendConfirmingPing(slot)
            } else {
                status = ConnectionStatus.CONNECTED
                statusDetail = "Connected"
                skewEpochsRemaining.clear()
                val active = activePaneId
                if (active != null) {
                    pendingReconnectFlushPane = active
                    sendPaneAttach(slot, active, forceFormatter = false)
                } else {
                    sendConfirmingPing(slot)
                }
                publishUi()
            }
        }
        step.innerFrame?.let { handler.dispatchInnerFrame(slot, it) }
    }

    private fun sendConfirmingPing(slot: SessionSlot) {
        val nonce = nextPingNonce++
        slot.pingNonce = nonce
        sendEncrypted(slot, RemoteWireFrame.Ping(nonce))
    }

    internal fun sendPaneAttach(slot: SessionSlot, paneId: String, forceFormatter: Boolean) {
        awaitingResyncTelemetryPane = paneId
        sendEncrypted(
            slot,
            RemoteWireFrame.PaneAttach(
                paneId = paneId,
                lastSeenSeq = lastSeenSeqByPane[paneId] ?: 0L,
                clientInstanceId = inputQueue.clientInstanceId,
                forceFormatter = forceFormatter,
                lastAppliedInputSeq = inputQueue.lastAckedSeq(paneId)
            )
        )
    }

    internal fun requestLease(slot: SessionSlot, pane: PaneSummary, cols: Int, rows: Int, force: Boolean) {
        if (!force && leaseAcquireInFlightPane == pane.paneId) return
        leaseAcquireInFlightPane = pane.paneId
        sendEncrypted(slot, RemoteWireFrame.LeaseAcquire(pane.paneId, pane.leaseEpoch, cols, rows, force))
    }

    internal fun sendEncrypted(slot: SessionSlot, frame: RemoteWireFrame) {
        val encoded = WireFrameCodec.encode(frame).getOrNull() ?: return
        val outer = slot.noise.encryptInnerFrame(encoded) ?: return
        slot.socket.sendBinary(outer)
    }

    internal fun closeSlot(slot: SessionSlot) {
        try { slot.socket.close() } catch (_: Exception) {}
        try { slot.noise.close() } catch (_: Exception) {}
    }

    private fun closeAllSockets() {
        overlap?.let { closeSlot(it) }
        overlap = null
        primary?.let { closeSlot(it) }
        primary = null
    }

    internal fun emitEvent(seam: ObservabilitySeamType, name: String, detail: String) {
        callbacks.onObservabilityEvent(ObservabilityEvent(seam, name, detail))
    }

    internal fun publishUi() {
        callbacks.onUiChanged(snapshot())
    }

    companion object {
        const val MAX_VALID_TRANSPORT_OUTER_BYTES = 1_048_598
    }
}
