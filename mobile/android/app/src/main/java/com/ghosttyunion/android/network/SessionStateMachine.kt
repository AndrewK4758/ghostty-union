package com.ghosttyunion.android.network

import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.crypto.ParsedPairingUri
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.nativebridge.CompletedRemoteFile
import com.ghosttyunion.android.nativebridge.FileReceiverStepResult
import com.ghosttyunion.android.nativebridge.NativeFileReceiverBridge
import java.io.ByteArrayOutputStream
import java.security.MessageDigest
import java.util.UUID
import java.util.zip.Inflater

internal class JvmFileReceiverBridge : NativeFileReceiverBridge {
    private class Active(
        val transferId: String,
        val requestId: Long,
        val filename: String,
        val mimeType: String,
        val uncompressedSize: Long,
        val codec: Int,
        val expectedSha256: ByteArray
    ) {
        var expectedIndex = 0
        val out = ByteArrayOutputStream()
        val digest = MessageDigest.getInstance("SHA-256")
        val inflater = if (codec == WireFrameCodec.CODEC_ZLIB) Inflater() else null
    }

    private var active: Active? = null

    override fun onOffer(
        transferId: String,
        requestId: Long,
        filename: String,
        mimeType: String,
        uncompressedSize: Long,
        codec: Int,
        sha256: ByteArray
    ): ByteArray? {
        if (!WireFrameCodec.isSafeRemoteFilename(filename) ||
            uncompressedSize < 0L || uncompressedSize > WireFrameCodec.MAX_REMOTE_FILE_BYTES ||
            (codec != WireFrameCodec.CODEC_RAW && codec != WireFrameCodec.CODEC_ZLIB)
        ) {
            return WireFrameCodec.encode(
                RemoteWireFrame.FileAck(transferId, RemoteWireFrame.FileAckStatus.REJECTED, 0, "rejected_offer")
            ).getOrNull()
        }
        reset()
        active = Active(transferId, requestId, filename, mimeType, uncompressedSize, codec, sha256.copyOf())
        return WireFrameCodec.encode(
            RemoteWireFrame.FileAck(transferId, RemoteWireFrame.FileAckStatus.ACCEPT, 0, "")
        ).getOrNull()
    }

    override fun onChunk(
        transferId: String,
        chunkIndex: Int,
        isLast: Boolean,
        data: ByteArray
    ): FileReceiverStepResult? {
        val tx = active ?: return reject(transferId, "unknown_transfer_id")
        if (tx.transferId != transferId || chunkIndex != tx.expectedIndex) {
            reset()
            return reject(transferId, "chunk_index_mismatch")
        }
        try {
            if (tx.codec == WireFrameCodec.CODEC_RAW) {
                if (tx.out.size().toLong() + data.size > WireFrameCodec.MAX_REMOTE_FILE_BYTES) {
                    reset()
                    return reject(transferId, "file_exceeds_16mib_limit")
                }
                tx.out.write(data)
                tx.digest.update(data)
            } else {
                val inf = tx.inflater ?: return reject(transferId, "inflater_missing")
                inf.setInput(data)
                val scratch = ByteArray(16384)
                while (!inf.needsInput() && !inf.finished()) {
                    val n = inf.inflate(scratch)
                    if (n == 0) break
                    if (tx.out.size().toLong() + n > WireFrameCodec.MAX_REMOTE_FILE_BYTES) {
                        reset()
                        return reject(transferId, "file_exceeds_16mib_limit")
                    }
                    tx.out.write(scratch, 0, n)
                    tx.digest.update(scratch, 0, n)
                }
            }
            tx.expectedIndex++
            if (!isLast) {
                val ack = WireFrameCodec.encode(
                    RemoteWireFrame.FileAck(transferId, RemoteWireFrame.FileAckStatus.CHUNK_ACK, tx.expectedIndex, "")
                ).getOrNull() ?: return null
                return FileReceiverStepResult(ack, null)
            }
            val actualSha = tx.digest.digest()
            val bytes = tx.out.toByteArray()
            val ok = bytes.size.toLong() == tx.uncompressedSize &&
                MessageDigest.isEqual(actualSha, tx.expectedSha256)
            if (!ok) {
                reset()
                return reject(transferId, "checksum_mismatch")
            }
            val completed = CompletedRemoteFile(tx.transferId, tx.requestId, tx.filename, tx.mimeType, bytes)
            val nextIdx = tx.expectedIndex
            reset()
            val ack = WireFrameCodec.encode(
                RemoteWireFrame.FileAck(transferId, RemoteWireFrame.FileAckStatus.COMPLETED, nextIdx, "")
            ).getOrNull() ?: return null
            return FileReceiverStepResult(ack, completed)
        } catch (_: Exception) {
            reset()
            return reject(transferId, "inflate_failed")
        }
    }

    private fun reject(transferId: String, reason: String): FileReceiverStepResult? {
        val ack = WireFrameCodec.encode(
            RemoteWireFrame.FileAck(transferId, RemoteWireFrame.FileAckStatus.REJECTED, 0, reason)
        ).getOrNull() ?: return null
        return FileReceiverStepResult(ack, null)
    }

    override fun reset() {
        try { active?.inflater?.end() } catch (_: Exception) {}
        active = null
    }

    override fun close() = reset()
}

class SessionStateMachine(
    private val transportFactory: RelayTransportFactory,
    private val noiseFactory: NoiseBridgeFactory,
    internal val terminalSink: TerminalSessionSink,
    internal val callbacks: SessionCallbacks,
    private val clockUtcSec: () -> Long = { System.currentTimeMillis() / 1000L },
    val inputQueue: InputDedupQueue = InputDedupQueue(),
    reconnectScheduler: ReconnectScheduler = ExecutorReconnectScheduler(),
    private val pauseOnScreenOff: () -> Boolean = { true },
    internal val fileReceiver: NativeFileReceiverBridge = JvmFileReceiverBridge()
) {
    internal var activeProfile: PairedHostProfile? = null
    internal var primary: SessionSlot? = null
    internal var overlap: SessionSlot? = null
    internal var status: ConnectionStatus = ConnectionStatus.DISCONNECTED
    internal var statusDetail: String = ""
    internal var activeTransportMode: ActiveTransportMode = ActiveTransportMode.NONE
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
    internal val idleRedraw = IdlePromptRedrawTracker()
    internal var fileTransferStatus: FileTransferUiState? = null
    internal var activeFileName: String? = null
    internal var activeFileTotalBytes: Long = 0L

    private var nextPingNonce: Long = 1L
    private var nextFileRequestId: Long = 1L
    private val handler = SessionFrameHandler(this)
    internal val reconnect = SessionReconnectController(this, reconnectScheduler)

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
            pairedAtUtcSec = now,
            directEndpoint = parsed.directEndpoint
        )
        reconnect.resetForNewSession()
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
        reconnect.resetForNewSession()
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
    fun onNetworkChanged(networkHandle: Long) = reconnect.onNetworkChanged(networkHandle)

    @Synchronized
    fun onNetworkValidated(networkHandle: Long) = reconnect.onNetworkValidated(networkHandle)

    @Synchronized
    fun reconnect() = reconnect.reconnect()

    @Synchronized
    fun onAppResumed(isScreenInteractive: Boolean = true) =
        reconnect.onAppResumed(isScreenInteractive)

    @Synchronized
    fun onScreenOff() {
        if (!pauseOnScreenOff()) return
        if (pausedForScreenOff) return
        pausedForScreenOff = true
        reconnect.cancel()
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
        if (status == ConnectionStatus.AUTH_ERROR || reconnect.isOffline) return
        reconnect.cancelAndReset()
        status = ConnectionStatus.RECONNECTING
        statusDetail = "Resuming session..."
        reconnectNow(profile)
    }

    @Synchronized
    fun selectPane(paneId: String) {
        val pane = panes.find { it.paneId == paneId }
        val slot = primary
        val connected = slot != null && status == ConnectionStatus.CONNECTED
        if (activePaneId != paneId) {
            idleRedraw.clear()
            leaseAcquireInFlightPane = null
            activePaneId = paneId
            formatterRetriedPanes.remove(paneId)
            lastSeenSeqByPane.remove(paneId)
            val willAcquireLease = pane != null && pane.alive && pane.leaseHolder != LeaseHolder.MOBILE
            val resetCols = (if (willAcquireLease) desiredCols else pane?.cols ?: desiredCols).coerceAtLeast(8)
            val resetRows = (if (willAcquireLease) desiredRows else pane?.rows ?: desiredRows).coerceAtLeast(3)
            terminalSink.applyFormatterSnapshot(ByteArray(0), resetCols, resetRows)
            if (connected) {
                if (willAcquireLease) {
                    idleRedraw.armIfEligible(pane, desiredCols, inputQueue.pendingCount(paneId))
                    requestLease(slot, pane, desiredCols, desiredRows, force = true)
                }
                sendPaneAttach(slot, paneId, forceFormatter = false)
            }
            publishUi()
        } else if (connected && pane != null && pane.alive && pane.leaseHolder != LeaseHolder.MOBILE) {
            idleRedraw.armIfEligible(pane, desiredCols, inputQueue.pendingCount(paneId))
            requestLease(slot, pane, desiredCols, desiredRows, force = true)
        }
    }

    @Synchronized
    fun scrollToBottom(): Boolean {
        val changed = terminalSink.scrollToBottom()
        if (changed) publishUi()
        return changed
    }

    @Synchronized
    fun sendUserInput(bytes: ByteArray): Boolean {
        val paneId = activePaneId ?: return false
        if (bytes.isEmpty()) return false
        idleRedraw.clearIfPane(paneId)
        val item = inputQueue.enqueue(paneId, bytes) ?: return false
        if (terminalSink.scrollToBottom()) {
            publishUi()
        }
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
    fun sendMouseEvent(action: Int, button: Int, col: Int, row: Int, mods: Int = 0): Boolean {
        val encoded = terminalSink.encodeMouseEvent(action, button, col, row, mods)
        if (encoded == null || encoded.isEmpty()) return false
        return sendUserInput(encoded)
    }

    @Synchronized
    fun updateViewportDimensions(cols: Int, rows: Int) {
        if (cols <= 0 || rows <= 0) return
        desiredCols = cols
        desiredRows = rows
    }

    @Synchronized
    fun takeControl() {
        val paneId = activePaneId ?: return
        val slot = primary ?: return
        val pane = panes.find { it.paneId == paneId } ?: return
        if (status != ConnectionStatus.CONNECTED || !pane.alive) return
        if (pane.leaseHolder != LeaseHolder.MOBILE) {
            idleRedraw.armIfEligible(pane, desiredCols, inputQueue.pendingCount(paneId))
        }
        requestLease(slot, pane, desiredCols, desiredRows, force = true)
    }

    @Synchronized
    fun onDebouncedResize(cols: Int, rows: Int) {
        if (cols <= 0 || rows <= 0) return
        desiredCols = cols
        desiredRows = rows
        terminalSink.resize(cols, rows)
        terminalSink.scrollToBottom()
        publishUi()
        val slot = primary ?: return
        val paneId = activePaneId ?: return
        val pane = panes.find { it.paneId == paneId } ?: return
        if (pane.leaseHolder == LeaseHolder.MOBILE && pane.cols == cols && pane.rows == rows) return
        if (status == ConnectionStatus.CONNECTED && pane.alive) requestLease(slot, pane, cols, rows, force = false)
    }

    @Synchronized
    fun onTransportModeSelected(mode: ActiveTransportMode) {
        if (activeTransportMode != mode) {
            activeTransportMode = mode
            publishUi()
        }
    }

    @Synchronized
    fun requestCreateTab(): Boolean {
        val slot = primary ?: return false
        if (status != ConnectionStatus.CONNECTED) return false
        sendEncrypted(
            slot,
            RemoteWireFrame.PaneManage(
                op = WireFrameCodec.PANE_MANAGE_OP_CREATE_TAB,
                targetPaneId = "",
                cols = desiredCols.coerceAtLeast(8),
                rows = desiredRows.coerceAtLeast(3),
                splitVertical = false
            )
        )
        return true
    }

    @Synchronized
    fun requestSplitPane(targetPaneId: String, splitVertical: Boolean = false): Boolean {
        val slot = primary ?: return false
        if (status != ConnectionStatus.CONNECTED) return false
        if (panes.none { it.paneId == targetPaneId }) return false
        sendEncrypted(
            slot,
            RemoteWireFrame.PaneManage(
                op = WireFrameCodec.PANE_MANAGE_OP_SPLIT_PANE,
                targetPaneId = targetPaneId,
                cols = desiredCols.coerceAtLeast(8),
                rows = desiredRows.coerceAtLeast(3),
                splitVertical = splitVertical
            )
        )
        return true
    }

    @Synchronized
    fun requestCloseExitedPane(targetPaneId: String): Boolean {
        val slot = primary ?: return false
        if (status != ConnectionStatus.CONNECTED) return false
        val target = panes.find { it.paneId == targetPaneId } ?: return false
        if (target.alive) return false
        sendEncrypted(
            slot,
            RemoteWireFrame.PaneManage(
                op = WireFrameCodec.PANE_MANAGE_OP_CLOSE_EXITED,
                targetPaneId = targetPaneId,
                cols = target.cols.coerceAtLeast(8),
                rows = target.rows.coerceAtLeast(3),
                splitVertical = false
            )
        )
        return true
    }

    @Synchronized
    fun requestOpenFile(path: String): Boolean {
        val slot = primary ?: return false
        if (status != ConnectionStatus.CONNECTED || path.isBlank()) return false
        val reqId = nextFileRequestId++
        sendEncrypted(
            slot,
            RemoteWireFrame.FileOpenRequest(
                paneId = activePaneId.orEmpty(),
                path = path,
                requestId = reqId
            )
        )
        fileTransferStatus = FileTransferUiState(
            filename = path.substringAfterLast('/'),
            receivedBytes = 0L,
            totalBytes = 0L,
            error = null
        )
        publishUi()
        return true
    }

    @Synchronized
    fun dismissFileTransferStatus() {
        fileTransferStatus = null
        publishUi()
    }

    @Synchronized
    fun disconnect() {
        reconnect.resetForNewSession()
        closeAllSockets()
        fileReceiver.reset()
        fileTransferStatus = null
        activeFileName = null
        activeFileTotalBytes = 0L
        activeProfile = null
        activeTransportMode = ActiveTransportMode.NONE
        pausedForScreenOff = false
        pendingReconnectFlushPane = null
        awaitingResyncTelemetryPane = null
        idleRedraw.clear()
        status = ConnectionStatus.DISCONNECTED
        statusDetail = ""
        callbacks.onClearSharedFiles()
        publishUi()
    }

    @Synchronized
    fun close() {
        disconnect()
        fileReceiver.close()
        reconnect.shutdown()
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
        lastErrorReason = lastErrorReason,
        activeHostId = activeProfile?.hostId,
        activeTransportMode = activeTransportMode,
        fileTransferStatus = fileTransferStatus
    )

    internal fun currentUtcSec(): Long = clockUtcSec()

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
        val nowUtc = clockUtcSec()
        val slot = SessionSlot(deferredSocket, noise, epoch, isPairing, isOverlap, RoomDerivation.roomEpochForUtc(nowUtc), nowUtc)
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
                synchronized(this@SessionStateMachine) { handler.handleOpen(slot) }
            }
            override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {
                deferredSocket.attach(socket)
                synchronized(this@SessionStateMachine) { handler.handleBinary(slot, bytes) }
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
            RelayConnectParams(
                relayUrl = profile.relayUrl,
                roomId = derived.roomId,
                roomToken = derived.roomToken,
                admitHex64 = profile.admitHex64,
                directEndpoint = profile.directEndpoint,
                isPairing = isPairing
            ),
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

    internal fun sendConfirmingPing(slot: SessionSlot) {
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
        slot.cancelHandshakeRetry()
        try { slot.socket.close() } catch (_: Exception) {}
        try { slot.noise.close() } catch (_: Exception) {}
    }

    internal fun closeAllSockets() {
        overlap?.let { closeSlot(it) }
        overlap = null
        primary?.let { closeSlot(it) }
        primary = null
        leaseAcquireInFlightPane = null
        idleRedraw.clear()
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
