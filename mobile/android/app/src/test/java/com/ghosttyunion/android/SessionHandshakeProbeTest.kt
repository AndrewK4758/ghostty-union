package com.ghosttyunion.android

import com.ghosttyunion.android.crypto.ParsedPairingUri
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NoiseStepResult
import com.ghosttyunion.android.network.Cancellable
import com.ghosttyunion.android.network.ExecutorReconnectScheduler
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.ReconnectBackoff
import com.ghosttyunion.android.network.ReconnectScheduler
import com.ghosttyunion.android.network.RelayConnectParams
import com.ghosttyunion.android.network.RelaySocketHandle
import com.ghosttyunion.android.network.RelaySocketListener
import com.ghosttyunion.android.network.RelayTransportFactory
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.SessionCallbacks
import com.ghosttyunion.android.network.SessionReconnectController
import com.ghosttyunion.android.network.SessionStateMachine
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.network.TerminalSessionSink
import com.ghosttyunion.android.network.WireFrameCodec
import com.ghosttyunion.android.ui.shouldShowRetryAction
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Base64
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

class SessionHandshakeProbeTest {

    private val roomSecret = ByteArray(32) { (0x40 + it).toByte() }
    private val roomSecretB64 = b64(roomSecret)
    private val hostPubB64 = b64(ByteArray(32) { 21 })
    private val clientPrivB64 = b64(ByteArray(32) { 22 })
    private val clientPubB64 = b64(ByteArray(32) { 23 })

    private fun b64(raw: ByteArray) = Base64.getUrlEncoder().withoutPadding().encodeToString(raw)

    private fun profile() = PairedHostProfile(
        "host-probe", "archlaptop", "wss://relay.example.com/v1/relay", "e".repeat(64),
        hostPubB64, roomSecretB64, clientPrivB64, clientPubB64, 33000L
    )

    private fun pairingUri() = ParsedPairingUri(
        "wss://relay.example.com/v1/relay", ByteArray(32) { 0x0E }, "e".repeat(64),
        hostPubB64, roomSecretB64, roomSecret.copyOf(), "archlaptop"
    )

    private class FakeScheduler : ReconnectScheduler {
        data class Entry(val delayMs: Long, val task: () -> Unit, var cancelled: Boolean = false)
        val entries = ArrayList<Entry>()
        override fun schedule(delayMs: Long, task: () -> Unit): Cancellable {
            val e = Entry(delayMs, task)
            entries.add(e)
            return Cancellable { e.cancelled = true }
        }
        fun activeEntries() = entries.filter { !it.cancelled }
        fun activeCount() = entries.count { !it.cancelled }
        fun fireNext() {
            val e = entries.firstOrNull { !it.cancelled } ?: error("no active scheduled task")
            e.cancelled = true
            e.task()
        }
        fun fireAllStaleAndActive() = entries.toList().forEach { it.task() }
    }

    private class FakeSocket(val params: RelayConnectParams, val listener: RelaySocketListener) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        var closed = false
        override fun sendBinary(bytes: ByteArray): Boolean = if (closed) false else sent.add(bytes)
        override fun close(code: Int, reason: String) { closed = true }
        fun open() = listener.onOpen(this)
        fun inbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun fail(httpStatus: Int?, msg: String) = listener.onFailure(this, httpStatus, msg)
    }

    private class StrictFakeNoise : NativeNoiseBridge {
        var closed = false
        var active = false
        var ikCalls = 0
        var rejectNext = false
        override fun startXX(): ByteArray {
            check(!closed) { "startXX called after close" }
            return byteArrayOf(0x01)
        }
        override fun startIK(): ByteArray {
            check(!closed) { "startIK called after close" }
            ikCalls++
            return byteArrayOf(0x02, ikCalls.toByte())
        }
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult? {
            check(!closed) { "handleOuterMessage called after close" }
            if (rejectNext) { rejectNext = false; return null }
            return when (outerBytes[0].toInt() and 0xFF) {
                0x02 -> {
                    active = true
                    NoiseStepResult(null, null, handshakeCompleted = true, promotedPending = false, hasActiveTransport = true)
                }
                0x03 -> NoiseStepResult(null, outerBytes.copyOfRange(1, outerBytes.size), false, false, active)
                else -> null
            }
        }
        override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray? =
            if (!closed && active) byteArrayOf(0x03) + innerBytes else null
        override fun close() { closed = true; active = false }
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

    private data class Harness(
        val sm: SessionStateMachine,
        val sockets: ArrayList<FakeSocket>,
        val noises: ArrayList<StrictFakeNoise>,
        val scheduler: FakeScheduler,
        val clockRef: LongArray
    )

    private fun harness(startUtc: Long = 33000L): Harness {
        val sockets = ArrayList<FakeSocket>()
        val noises = ArrayList<StrictFakeNoise>()
        val scheduler = FakeScheduler()
        val clockRef = longArrayOf(startUtc)
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener) =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = StrictFakeNoise().also { noises.add(it) }
            },
            terminalSink = NoopSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            },
            clockUtcSec = { clockRef[0] },
            reconnectScheduler = scheduler
        )
        return Harness(sm, sockets, noises, scheduler, clockRef)
    }

    private fun encodeRotatePrepare(nextEpoch: Long, roomId: String, roomToken: String): ByteArray {
        val body = ByteArrayOutputStream()
        fun u16(v: Int) { body.write((v ushr 8) and 0xFF); body.write(v and 0xFF) }
        fun str(s: String) { val b = s.toByteArray(); u16(b.size); body.write(b) }
        for (sh in 56 downTo 0 step 8) body.write(((nextEpoch ushr sh) and 0xFFL).toInt())
        str(roomId); str(roomToken)
        val payload = body.toByteArray()
        return byteArrayOf(0x03) + ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
            .put(WireFrameCodec.TYPE_ROTATE_PREPARE.toByte()).putInt(payload.size).put(payload).array()
    }

    @Test
    fun clientArrivingBeforeHostRetransmitsNoiseIkUntilHostResponds() {
        val h = harness()
        h.sm.connect(profile())
        val sock = h.sockets[0]
        sock.open()
        assertEquals(1, h.noises[0].ikCalls)
        assertEquals(1, h.scheduler.activeCount())
        assertEquals(SessionReconnectController.HANDSHAKE_PROBE_INTERVAL_MS, h.scheduler.activeEntries()[0].delayMs)

        h.scheduler.fireNext()
        assertEquals(2, h.noises[0].ikCalls)
        assertEquals("Waiting for host...", h.sm.snapshot().statusDetail)
        h.scheduler.fireNext()
        assertEquals(3, h.noises[0].ikCalls)
        assertEquals(1, h.scheduler.activeCount())

        sock.inbound(byteArrayOf(0x02))
        assertEquals(ConnectionStatus.CONNECTED, h.sm.snapshot().status)
        assertEquals(0, h.scheduler.activeCount())
        h.scheduler.fireAllStaleAndActive()
        assertEquals(3, h.noises[0].ikCalls)
    }

    @Test
    fun rttCollisionNoiseVerifyFailureRecoversOnNextProbe() {
        val h = harness()
        h.sm.connect(profile())
        val sock = h.sockets[0]
        val noise = h.noises[0]
        sock.open()
        h.scheduler.fireNext()
        assertEquals(2, noise.ikCalls)

        noise.rejectNext = true
        sock.inbound(byteArrayOf(0x02))
        assertFalse(sock.closed)
        assertEquals(ConnectionStatus.CONNECTING, h.sm.snapshot().status)
        assertEquals(1, h.scheduler.activeCount())

        h.scheduler.fireNext()
        assertEquals(3, noise.ikCalls)
        sock.inbound(byteArrayOf(0x02))
        assertEquals(ConnectionStatus.CONNECTED, h.sm.snapshot().status)
        assertEquals(0, h.scheduler.activeCount())
    }

    @Test
    fun pairingSessionDoesNotScheduleHandshakeProbe() {
        val h = harness()
        assertTrue(h.sm.startPairing(pairingUri(), clientPrivB64, clientPubB64))
        h.sockets[0].open()
        assertEquals(0x01, h.sockets[0].sent[0][0].toInt() and 0xFF)
        assertEquals(0, h.scheduler.activeCount())
    }

    @Test
    fun handshakeProbeRollsOverWhenClockCrossesEpochBoundary() {
        val h = harness(startUtc = 33000L)
        h.sm.connect(profile())
        val s0 = h.sockets[0]
        s0.open()
        assertEquals(1, h.scheduler.activeCount())

        h.clockRef[0] = 33000L + 3300L
        h.scheduler.fireNext()
        assertEquals(2, h.sockets.size)
        assertTrue(s0.closed)
        assertEquals("Updating relay room...", h.sm.snapshot().statusDetail)
        assertEquals(RoomDerivation.deriveRoom(roomSecret, 11L).roomId, h.sockets[1].params.roomId)
    }

    @Test
    fun handshakeProbeCancelsCleanlyOnCloseOfflineScreenOffDisconnectAndOverlapPromotion() {
        for (action in listOf<(Harness) -> Unit>(
            { it.sm.disconnect() },
            { it.sm.onScreenOff() },
            { it.sm.onNetworkChanged(0L) },
            { it.sm.reconnect() },
            { it.sm.close() }
        )) {
            val h = harness()
            h.sm.connect(profile())
            h.sockets[0].open()
            action(h)
            assertEquals(0, h.scheduler.activeCount())
            h.scheduler.fireAllStaleAndActive()
        }

        val ov = harness()
        ov.sm.connect(profile())
        val s1 = ov.sockets[0]
        s1.open(); s1.inbound(byteArrayOf(0x02))
        val r11 = RoomDerivation.deriveRoom(roomSecret, 11L)
        s1.inbound(encodeRotatePrepare(11L, r11.roomId, r11.roomToken))
        val s2 = ov.sockets[1]
        s2.open()
        assertEquals(1, ov.scheduler.activeCount())
        ov.scheduler.fireNext()
        assertEquals(2, ov.noises[1].ikCalls)
        s2.inbound(byteArrayOf(0x02))
        assertEquals(0, ov.scheduler.activeCount())
        val ping = WireFrameCodec.decode(s2.sent.last().copyOfRange(1, s2.sent.last().size)).getOrThrow() as RemoteWireFrame.Ping
        s2.inbound(byteArrayOf(0x03) + WireFrameCodec.encode(RemoteWireFrame.Pong(ping.nonce)).getOrThrow())
        assertTrue(s1.closed)
        assertFalse(s2.closed)
    }

    @Test
    fun retryActionVisibilityAndManualReconnectCoverAllConnectionStates() {
        val visible = setOf(
            ConnectionStatus.CONNECTING, ConnectionStatus.RECONNECTING,
            ConnectionStatus.ROAMING, ConnectionStatus.ROLE_REPLACED
        )
        ConnectionStatus.entries.forEach { assertEquals("status=$it", it in visible, shouldShowRetryAction(it)) }

        val h = harness()
        h.sm.connect(profile())
        h.sockets[0].open()
        assertEquals(ConnectionStatus.CONNECTING, h.sm.snapshot().status)
        h.sm.reconnect()
        assertEquals(2, h.sockets.size)
        assertEquals(ConnectionStatus.RECONNECTING, h.sm.snapshot().status)
        assertEquals(0, h.scheduler.activeCount())

        h.sockets[1].fail(401, "unauthorized")
        assertEquals(ConnectionStatus.AUTH_ERROR, h.sm.snapshot().status)
        h.sm.reconnect()
        assertEquals(2, h.sockets.size)

        h.sm.disconnect()
        assertEquals(ConnectionStatus.DISCONNECTED, h.sm.snapshot().status)
        h.sm.reconnect()
        assertEquals(2, h.sockets.size)
    }

    @Test
    fun networkValidatedAbortsHungPreOpenSocketWithoutDisturbingConnectedSocket() {
        val h = harness()
        h.sm.connect(profile())
        h.sm.onNetworkValidated(42L)
        assertTrue(h.sockets[0].closed)
        assertEquals(2, h.sockets.size)

        h.sockets[1].open()
        h.sockets[1].inbound(byteArrayOf(0x02))
        assertEquals(ConnectionStatus.CONNECTED, h.sm.snapshot().status)
        h.sm.onNetworkValidated(42L)
        assertEquals(2, h.sockets.size)
        assertFalse(h.sockets[1].closed)
    }

    @Test
    fun onAppResumedRecoversUnhandshakedOpenSocket() {
        val h = harness()
        h.sm.connect(profile())
        h.sockets[0].open()
        h.sm.onAppResumed(isScreenInteractive = true)
        assertEquals(2, h.sockets.size)
        assertTrue(h.sockets[0].closed)

        h.sockets[1].open()
        h.sockets[1].inbound(byteArrayOf(0x02))
        h.sm.onAppResumed(isScreenInteractive = true)
        assertEquals(2, h.sockets.size)
        assertFalse(h.sockets[1].closed)
    }

    @Test
    fun reconnectBackoffHandlesSynchronousSchedulerAndCancelRace() {
        val ran = AtomicInteger(0)
        val sync = ReconnectBackoff(ReconnectScheduler { _, t -> t(); Cancellable {} }, 100L, 400L)
        assertEquals(100L, sync.scheduleNext { ran.incrementAndGet() })
        assertEquals(1, ran.get())
        assertFalse(sync.hasPendingRetry())

        val queued = ArrayList<() -> Unit>()
        val manual = ReconnectBackoff(ReconnectScheduler { _, t -> queued.add(t); Cancellable {} }, 100L, 400L)
        manual.scheduleNext { ran.incrementAndGet() }
        manual.cancel()
        manual.scheduleNext { ran.addAndGet(10) }
        queued[0]()
        assertEquals(1, ran.get())
        queued[1]()
        assertEquals(11, ran.get())
        assertFalse(manual.hasPendingRetry())
    }

    @Test
    fun executorReconnectSchedulerSchedulesCancelsAndShutsDown() {
        val sched = ExecutorReconnectScheduler()
        val latch = CountDownLatch(1)
        val cancelledRan = AtomicInteger(0)
        val c = sched.schedule(50L) { cancelledRan.incrementAndGet() }
        c.cancel()
        sched.schedule(5L) { latch.countDown() }
        assertTrue(latch.await(2, TimeUnit.SECONDS))
        Thread.sleep(70L)
        assertEquals(0, cancelledRan.get())
        sched.shutdown()
    }
}
