package com.ghosttyunion.android

import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NoiseStepResult
import com.ghosttyunion.android.network.Cancellable
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.ReconnectScheduler
import com.ghosttyunion.android.network.RelayConnectParams
import com.ghosttyunion.android.network.RelaySocketHandle
import com.ghosttyunion.android.network.RelaySocketListener
import com.ghosttyunion.android.network.RelayTransportFactory
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.SessionCallbacks
import com.ghosttyunion.android.network.SessionStateMachine
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.network.TerminalSessionSink
import com.ghosttyunion.android.network.WireFrameCodec
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64

class SessionReconnectTest {

    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "22222222-2222-4333-8444-555555555555"

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-reconnect",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com/v1/relay",
        admitHex64 = "d".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 10 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 11 }),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 12 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 13 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeScheduler : ReconnectScheduler {
        data class Entry(val delayMs: Long, val task: () -> Unit, var cancelled: Boolean = false)
        val entries = ArrayList<Entry>()
        var shutdownCalled = false
        override fun schedule(delayMs: Long, task: () -> Unit): Cancellable {
            val e = Entry(delayMs, task)
            entries.add(e)
            return Cancellable { e.cancelled = true }
        }
        override fun shutdown() { shutdownCalled = true }
        fun activeCount(): Int = entries.count { !it.cancelled }
        fun runLastScheduled() {
            val e = entries.lastOrNull { !it.cancelled } ?: error("no active scheduled task")
            e.cancelled = true
            e.task()
        }
    }

    private class FakeSocket(val listener: RelaySocketListener) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        var closed = false
        override fun sendBinary(bytes: ByteArray): Boolean {
            if (closed) return false
            sent.add(bytes)
            return true
        }
        override fun close(code: Int, reason: String) { closed = true }
        fun simulateOpen() = listener.onOpen(this)
        fun simulateInbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun simulateClose(code: Int, reason: String = "") = listener.onClosed(this, code, reason)
        fun simulateFailure(httpStatus: Int?, msg: String = "io_err") = listener.onFailure(this, httpStatus, msg)
    }

    private class FakeNoise : NativeNoiseBridge {
        private var active = false
        override fun startXX(): ByteArray = byteArrayOf(0x01)
        override fun startIK(): ByteArray = byteArrayOf(0x02)
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult? =
            when (outerBytes[0].toInt() and 0xFF) {
                0x02 -> {
                    active = true
                    NoiseStepResult(null, null, handshakeCompleted = true, promotedPending = false, hasActiveTransport = true)
                }
                0x03 -> NoiseStepResult(null, outerBytes.copyOfRange(1, outerBytes.size), false, false, active)
                else -> null
            }
        override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray? =
            if (active) byteArrayOf(0x03) + innerBytes else null
        override fun close() { active = false }
    }

    private class NoopSink : TerminalSessionSink {
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long) = ByteArray(0)
        override fun applyDelta(plainVtBytes: ByteArray) = true
        override fun applyBinarySnapshot(snapshotBytes: ByteArray) = true
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int) = true
        override fun resize(cols: Int, rows: Int) = true
        override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
        override fun currentRenderFrame() = TerminalRenderFrame.EMPTY
    }

    private fun createHarness(): Triple<SessionStateMachine, ArrayList<FakeSocket>, FakeScheduler> {
        val sockets = ArrayList<FakeSocket>()
        val scheduler = FakeScheduler()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = NoopSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            },
            clockUtcSec = { 33000L },
            reconnectScheduler = scheduler
        )
        return Triple(sm, sockets, scheduler)
    }

    @Test
    fun preOpenFailureSchedulesExponentialBackoffWithoutBurningSkewEpochs() {
        val (sm, sockets, scheduler) = createHarness()
        sm.connect(testProfile())
        assertEquals(1, sockets.size)

        // Pre-open failure must NOT immediately open skew epoch sockets; it schedules 1s retry.
        sockets[0].simulateFailure(null, "UnknownHostException")
        assertEquals(1, sockets.size)
        assertEquals(ConnectionStatus.RECONNECTING, sm.snapshot().status)
        assertEquals(listOf(1_000L), scheduler.entries.map { it.delayMs })

        scheduler.runLastScheduled()
        assertEquals(2, sockets.size)
        sockets[1].simulateFailure(null, "ConnectException")
        assertEquals(2_000L, scheduler.entries.last().delayMs)

        scheduler.runLastScheduled()
        sockets[2].simulateFailure(null, "ConnectException")
        assertEquals(4_000L, scheduler.entries.last().delayMs)

        scheduler.runLastScheduled()
        sockets[3].simulateFailure(null, "ConnectException")
        assertEquals(8_000L, scheduler.entries.last().delayMs)

        scheduler.runLastScheduled()
        sockets[4].simulateFailure(null, "ConnectException")
        assertEquals(15_000L, scheduler.entries.last().delayMs)

        scheduler.runLastScheduled()
        sockets[5].simulateFailure(null, "ConnectException")
        assertEquals(15_000L, scheduler.entries.last().delayMs)

        // Successful handshake resets backoff to 1s.
        scheduler.runLastScheduled()
        sockets[6].simulateOpen()
        sockets[6].simulateInbound(byteArrayOf(0x02))
        assertEquals(ConnectionStatus.CONNECTED, sm.snapshot().status)
        assertEquals(0, scheduler.activeCount())

        sockets[6].simulateFailure(null, "SocketException")
        // Post-open failure may try remaining skew epochs first; exhaust them and verify reset backoff is 1s.
        while (scheduler.activeCount() == 0) {
            sockets.last().simulateFailure(null, "SocketException")
        }
        assertEquals(1_000L, scheduler.entries.last().delayMs)
    }

    @Test
    fun offlineTransitionPausesRetriesUntilNetworkReturnsOrValidates() {
        val (sm, sockets, scheduler) = createHarness()
        sm.connect(testProfile())
        sm.onNetworkChanged(1001L)
        sockets[0].simulateOpen()
        sockets[0].simulateInbound(byteArrayOf(0x02))

        // Losing active network closes socket without spinning dials while offline.
        sm.onNetworkChanged(0L)
        assertTrue(sockets[0].closed)
        assertEquals(1, sockets.size)
        assertEquals(ConnectionStatus.ROAMING, sm.snapshot().status)
        assertEquals(0, scheduler.activeCount())

        // Coming back on cellular reconnects immediately.
        sm.onNetworkChanged(2002L)
        assertEquals(2, sockets.size)
        assertEquals(ConnectionStatus.ROAMING, sm.snapshot().status)

        // If cellular DNS wasn't ready yet, validation event short-circuits the backoff timer.
        sockets[1].simulateFailure(null, "UnknownHostException")
        assertEquals(1, scheduler.activeCount())
        assertEquals(ConnectionStatus.RECONNECTING, sm.snapshot().status)

        sm.onNetworkValidated(2002L)
        assertEquals(0, scheduler.activeCount())
        assertEquals(3, sockets.size)
        sockets[2].simulateOpen()
        sockets[2].simulateInbound(byteArrayOf(0x02))
        assertEquals(ConnectionStatus.CONNECTED, sm.snapshot().status)
    }

    @Test
    fun manualReconnectResumeAndTerminalStatesManageRetryTimer() {
        val (sm, sockets, scheduler) = createHarness()
        sm.connect(testProfile())
        sockets[0].simulateOpen()
        sockets[0].simulateInbound(byteArrayOf(0x02))

        // WS 4001 stops automatic retries but manual reconnect() recovers in-session.
        sockets[0].simulateClose(4001, "role_replaced")
        assertEquals(ConnectionStatus.ROLE_REPLACED, sm.snapshot().status)
        assertEquals(0, scheduler.activeCount())

        sm.reconnect()
        assertEquals(2, sockets.size)
        sockets[1].simulateClose(1009, "too_big")
        assertEquals(ConnectionStatus.RECONNECTING, sm.snapshot().status)
        assertEquals(1, scheduler.activeCount())

        // onAppResumed() triggers immediate retry when stuck waiting on backoff.
        sm.onAppResumed(isScreenInteractive = true)
        assertEquals(3, sockets.size)
        assertEquals(0, scheduler.activeCount())

        // disconnect() cancels any pending retry cleanly.
        sockets[2].simulateFailure(null, "reset")
        assertEquals(1, scheduler.activeCount())
        sm.disconnect()
        assertEquals(0, scheduler.activeCount())
        assertEquals(ConnectionStatus.DISCONNECTED, sm.snapshot().status)

        // Screen-off pauses; onAppResumed while screen is interactive wakes session.
        sm.connect(testProfile())
        sm.onScreenOff()
        assertEquals(ConnectionStatus.PAUSED_SCREEN_OFF, sm.snapshot().status)
        sm.onAppResumed(isScreenInteractive = true)
        assertEquals(ConnectionStatus.RECONNECTING, sm.snapshot().status)
        assertEquals(5, sockets.size)
    }

    @Test
    fun leaseAcquireInFlightClearsOnDisconnectAndPaneSwitchSoResizeIsNotBlocked() {
        val (sm, sockets, _) = createHarness()
        sm.connect(testProfile())
        val s1 = sockets[0]
        s1.simulateOpen()
        s1.simulateInbound(byteArrayOf(0x02))
        val ws = WireFrameCodec.encodeWorkspaceState(
            listOf(
                PaneSummary(pane1, "agy", "/proj", 80, 40, PromptState.RUNNING, LeaseHolder.MOBILE, 2L, true),
                PaneSummary(pane2, "zsh", "/home", 80, 40, PromptState.WAITING_FOR_INPUT, LeaseHolder.MOBILE, 2L, true)
            )
        ).getOrThrow()
        s1.simulateInbound(byteArrayOf(0x03) + ws)

        // Start a non-force resize (sets leaseAcquireInFlightPane = pane1) and simulate network drop before reply.
        sm.onDebouncedResize(80, 20)
        assertEquals(pane1, sm.leaseAcquireInFlightPane)
        s1.simulateFailure(null, "dropped")
        assertEquals(null, sm.leaseAcquireInFlightPane)

        // After reconnect, a new non-force resize must NOT be dropped.
        sm.reconnect()
        val s2 = sockets[1]
        s2.simulateOpen()
        s2.simulateInbound(byteArrayOf(0x02))
        val beforeCount = s2.sent.count {
            it[0] == 0x03.toByte() &&
                WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() is RemoteWireFrame.LeaseAcquire
        }
        sm.onDebouncedResize(80, 18)
        assertEquals(pane1, sm.leaseAcquireInFlightPane)
        val afterCount = s2.sent.count {
            it[0] == 0x03.toByte() &&
                WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() is RemoteWireFrame.LeaseAcquire
        }
        assertEquals(beforeCount + 1, afterCount)

        // Clean WebSocket close (1006) must also clear leaseAcquireInFlightPane.
        s2.simulateClose(1006, "abnormal")
        assertEquals(null, sm.leaseAcquireInFlightPane)

        // Reconnect, start another in-flight resize, then switch panes -> must clear in-flight pane.
        sm.reconnect()
        val s3 = sockets[2]
        s3.simulateOpen()
        s3.simulateInbound(byteArrayOf(0x02))
        s3.simulateInbound(byteArrayOf(0x03) + ws)
        sm.onDebouncedResize(80, 16)
        assertEquals(pane1, sm.leaseAcquireInFlightPane)
        sm.selectPane(pane2)
        assertEquals(null, sm.leaseAcquireInFlightPane)
        assertFalse(sm.snapshot().status == ConnectionStatus.DISCONNECTED)
    }

    @Test
    fun sameNetworkHandleRecoveryAndCloseShutdownWork() {
        val (sm, sockets, scheduler) = createHarness()
        sm.connect(testProfile())
        sm.onNetworkChanged(1001L)
        sockets[0].simulateFailure(null, "SocketTimeoutException")
        assertEquals(ConnectionStatus.RECONNECTING, sm.snapshot().status)
        assertEquals(1, scheduler.activeCount())

        // Same network handle reported available while RECONNECTING with no live socket retries immediately.
        sm.onNetworkChanged(1001L)
        assertEquals(2, sockets.size)
        assertEquals(0, scheduler.activeCount())

        sm.close()
        assertTrue(scheduler.shutdownCalled)
        assertEquals(ConnectionStatus.DISCONNECTED, sm.snapshot().status)
    }
}
