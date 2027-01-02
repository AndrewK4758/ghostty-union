package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import java.util.concurrent.atomic.AtomicReference

interface RelaySocketHandle {
    fun sendBinary(bytes: ByteArray): Boolean
    fun close(code: Int = 1000, reason: String = "normal")
}

internal class DeferredRelaySocketHandle : RelaySocketHandle {
    private val ref = AtomicReference<RelaySocketHandle?>(null)
    @Volatile private var closedBeforeAttach = false

    fun attach(real: RelaySocketHandle) {
        if (ref.compareAndSet(null, real) && closedBeforeAttach) {
            try { real.close() } catch (_: Exception) {}
        }
    }

    override fun sendBinary(bytes: ByteArray): Boolean = ref.get()?.sendBinary(bytes) ?: false

    override fun close(code: Int, reason: String) {
        closedBeforeAttach = true
        ref.get()?.close(code, reason)
    }
}

internal class SessionSlot(
    val socket: DeferredRelaySocketHandle,
    val noise: NativeNoiseBridge,
    val epoch: Long,
    val isPairing: Boolean,
    var isOverlap: Boolean,
    val openedAtEpoch: Long = epoch,
    val openedAtUtcSec: Long = 0L,
    var pingNonce: Long = 0L,
    var didOpen: Boolean = false,
    var handshakeDone: Boolean = false,
    var handshakeRetry: Cancellable? = null,
    var handshakeProbeGen: Long = 0L
) {
    fun cancelHandshakeRetry() {
        handshakeProbeGen++
        handshakeRetry?.cancel()
        handshakeRetry = null
    }
}

interface RelaySocketListener {
    fun onOpen(socket: RelaySocketHandle)
    fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray)
    fun onClosed(socket: RelaySocketHandle, code: Int, reason: String)
    fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String)
}

data class RelayConnectParams(
    val relayUrl: String,
    val roomId: String,
    val roomToken: String,
    val admitHex64: String,
    val role: String = "client",
    val directEndpoint: String = "",
    val isPairing: Boolean = false
) {
    override fun toString(): String =
        "RelayConnectParams(relayUrl=$relayUrl, roomId=$roomId, role=$role, directEndpoint=$directEndpoint, secrets=<redacted>)"
}

interface RelayTransportFactory {
    fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle
}

interface NoiseBridgeFactory {
    fun create(clientPrivateKeyB64: String, expectedHostPubB64: String): NativeNoiseBridge?
}

interface TerminalSessionSink {
    fun decompressDelta(payload: ByteArray, codec: Int): ByteArray?
    fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String): Boolean
    fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray): Boolean
    fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long): ByteArray?
    fun applyDelta(plainVtBytes: ByteArray): Boolean
    fun applyBinarySnapshot(snapshotBytes: ByteArray): Boolean
    fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean
    fun resize(cols: Int, rows: Int): Boolean
    fun scrollToBottom(): Boolean = true
    fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray?
    fun encodeMouseEvent(
        action: Int,
        button: Int,
        col: Int,
        row: Int,
        mods: Int = 0
    ): ByteArray? = null
    fun currentRenderFrame(): TerminalRenderFrame
}

data class FileTransferUiState(
    val filename: String,
    val receivedBytes: Long,
    val totalBytes: Long,
    val error: String? = null
)

data class SessionUiSnapshot(
    val status: ConnectionStatus = ConnectionStatus.DISCONNECTED,
    val statusDetail: String = "",
    val hostName: String = "",
    val panes: List<PaneSummary> = emptyList(),
    val activePaneId: String? = null,
    val renderFrame: TerminalRenderFrame = TerminalRenderFrame.EMPTY,
    val currentEpoch: Long = 0L,
    val lastErrorReason: String? = null,
    val activeHostId: String? = null,
    val activeTransportMode: ActiveTransportMode = ActiveTransportMode.NONE,
    val fileTransferStatus: FileTransferUiState? = null
)

interface SessionCallbacks {
    fun onUiChanged(snapshot: SessionUiSnapshot)
    fun onPaired(profile: PairedHostProfile)
    fun onObservabilityEvent(event: ObservabilityEvent)
    fun onPaneNotification(notification: RemoteWireFrame.PaneNotification) {}
    fun onFileReceived(filename: String, mimeType: String, bytes: ByteArray) {}
    fun onClearSharedFiles() {}
}
