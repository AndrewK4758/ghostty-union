package com.ghosttyunion.android

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NoiseStepResult
import com.ghosttyunion.android.network.NoiseBridgeFactory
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
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Base64

class HandoffOrientationRedrawTest {

    private val p1 = "11111111-2222-4333-8444-555555555555"
    private val p2 = "22222222-2222-4333-8444-555555555555"
    private val p3 = "33333333-2222-4333-8444-555555555555"

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-orient",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com/v1/relay",
        admitHex64 = "d".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 1 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { (0x40 + it).toByte() }),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 2 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 3 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeSocket(val listener: RelaySocketListener, val trace: MutableList<String>) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        override fun sendBinary(bytes: ByteArray): Boolean {
            sent.add(bytes)
            if (bytes.isNotEmpty() && (bytes[0].toInt() and 0xFF) == 0x03) {
                WireFrameCodec.decode(bytes.copyOfRange(1, bytes.size)).getOrNull()
                    ?.let { trace.add("send:${it::class.simpleName}") }
            }
            return true
        }
        override fun close(code: Int, reason: String) {}
        fun simulateOpen() = listener.onOpen(this)
        fun simulateInbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun sentRemoteFrames(): List<RemoteWireFrame> = sent
            .filter { it.isNotEmpty() && (it[0].toInt() and 0xFF) == 0x03 }
            .mapNotNull { WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() }
        fun sentCtrlLCount(): Int = sentRemoteFrames()
            .filterIsInstance<RemoteWireFrame.PaneInput>()
            .count { it.data.size == 1 && it.data[0] == 0x0C.toByte() }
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

    private class OrientSink(val trace: MutableList<String>) : TerminalSessionSink {
        val formatterResets = ArrayList<Triple<Int, Int, Int>>()
        var renderFrame: TerminalRenderFrame = TerminalRenderFrame.EMPTY
        var failBinaryOnce: Boolean = false
        var nextSnapshotFrame: TerminalRenderFrame? = null
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long) = "OK".toByteArray()
        override fun applyDelta(plainVtBytes: ByteArray): Boolean {
            nextSnapshotFrame?.let { renderFrame = it }
            return true
        }
        override fun applyBinarySnapshot(snapshotBytes: ByteArray): Boolean {
            if (failBinaryOnce) { failBinaryOnce = false; return false }
            nextSnapshotFrame?.let { renderFrame = it }
            return true
        }
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean {
            formatterResets.add(Triple(vtBytes.size, cols, rows))
            trace.add("reset:${vtBytes.size}:${cols}x$rows")
            if (vtBytes.isNotEmpty()) nextSnapshotFrame?.let { renderFrame = it }
            return true
        }
        override fun resize(cols: Int, rows: Int) = true
        override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
        override fun currentRenderFrame() = renderFrame
    }

    private class Harness(
        val sm: SessionStateMachine,
        val sockets: MutableList<FakeSocket>,
        val sink: OrientSink,
        val trace: MutableList<String>
    ) {
        val sock: FakeSocket get() = sockets.last()
    }

    private fun wrap(inner: ByteArray): ByteArray = byteArrayOf(0x03) + inner
    private fun frame(type: Int, payload: ByteArray): ByteArray =
        ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
            .put(type.toByte()).putInt(payload.size).put(payload).array()
    private fun u16(out: ByteArrayOutputStream, v: Int) { out.write((v ushr 8) and 0xFF); out.write(v and 0xFF) }
    private fun u64(out: ByteArrayOutputStream, v: Long) { for (sh in 56 downTo 0 step 8) out.write(((v ushr sh) and 0xFFL).toInt()) }
    private fun str(out: ByteArrayOutputStream, s: String) { val b = s.toByteArray(); u16(out, b.size); out.write(b) }

    private fun encodeLeaseState(paneId: String, epoch: Long, holder: LeaseHolder, cols: Int, rows: Int): ByteArray {
        val out = ByteArrayOutputStream()
        str(out, paneId); u64(out, epoch); out.write(holder.wireCode); str(out, "phone"); u16(out, cols); u16(out, rows)
        return frame(WireFrameCodec.TYPE_LEASE_STATE, out.toByteArray())
    }

    private fun encodeInputAck(paneId: String, instanceId: String, lastAppliedSeq: Long): ByteArray {
        val out = ByteArrayOutputStream()
        str(out, paneId); str(out, instanceId); u64(out, lastAppliedSeq)
        return frame(WireFrameCodec.TYPE_INPUT_ACK, out.toByteArray())
    }

    private fun encodeDelta(paneId: String, seq: Long, text: String): ByteArray {
        val out = ByteArrayOutputStream()
        str(out, paneId); u64(out, seq); out.write(WireFrameCodec.CODEC_RAW)
        val b = text.toByteArray()
        for (sh in 24 downTo 0 step 8) out.write((b.size ushr sh) and 0xFF)
        out.write(b)
        return frame(WireFrameCodec.TYPE_PANE_DELTA, out.toByteArray())
    }

    private fun deliverSnapshot(sock: FakeSocket, paneId: String, seq: Long, format: Int = WireFrameCodec.SNAPSHOT_FORMAT_BINARY) {
        val begin = ByteArrayOutputStream().apply {
            str(this, paneId); u64(this, seq); write(format); write(WireFrameCodec.CODEC_RAW); str(this, "1.1.0")
        }
        val end = ByteArrayOutputStream().apply {
            str(this, paneId); u64(this, seq); write(ByteArray(32)); u64(this, 2L)
        }
        sock.simulateInbound(wrap(frame(WireFrameCodec.TYPE_PANE_SNAPSHOT_BEGIN, begin.toByteArray())))
        sock.simulateInbound(wrap(frame(WireFrameCodec.TYPE_PANE_SNAPSHOT_END, end.toByteArray())))
    }

    private fun pane(
        id: String,
        cols: Int = 140,
        rows: Int = 40,
        prompt: PromptState = PromptState.WAITING_FOR_INPUT,
        holder: LeaseHolder = LeaseHolder.DESKTOP,
        epoch: Long = 1L,
        alive: Boolean = true
    ) = PaneSummary(id, "zsh", "/", cols, rows, prompt, holder, epoch, alive)

    private fun setup(panes: List<PaneSummary>, desiredCols: Int = 80, desiredRows: Int = 52): Harness {
        val trace = ArrayList<String>()
        val sockets = ArrayList<FakeSocket>()
        val sink = OrientSink(trace)
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(listener, trace).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory { override fun create(c: String, h: String) = FakeNoise() },
            terminalSink = sink,
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            },
            clockUtcSec = { 33000L }
        )
        sm.updateViewportDimensions(desiredCols, desiredRows)
        sm.connect(testProfile())
        sockets.last().simulateOpen()
        sockets.last().simulateInbound(byteArrayOf(0x02))
        sockets.last().simulateInbound(wrap(WireFrameCodec.encodeWorkspaceState(panes).getOrThrow()))
        return Harness(sm, sockets, sink, trace)
    }

    @Test
    fun workspaceStateResetsSinkToFirstPaneDimsClampedAndClearsSeqBeforeAttach() {
        val h = setup(listOf(pane(p1, cols = 140, rows = 40)))
        assertEquals(listOf(Triple(0, 140, 40)), h.sink.formatterResets)
        val resetIdx = h.trace.indexOf("reset:0:140x40")
        val attachIdx = h.trace.indexOf("send:PaneAttach")
        assertTrue(resetIdx >= 0 && attachIdx > resetIdx)
        val attach = h.sock.sentRemoteFrames().filterIsInstance<RemoteWireFrame.PaneAttach>().single()
        assertEquals(p1, attach.paneId); assertEquals(0L, attach.lastSeenSeq); assertFalse(attach.forceFormatter)

        val tiny = setup(listOf(pane(p1, cols = 4, rows = 1, prompt = PromptState.UNKNOWN)))
        assertEquals(listOf(Triple(0, 8, 3)), tiny.sink.formatterResets)
    }

    @Test
    fun selectPaneSendsLeaseAcquireBeforePaneAttachAndResetsDimsByLeaseIntent() {
        val h = setup(
            listOf(
                pane(p1, 140, 40, PromptState.RUNNING, LeaseHolder.DESKTOP, 1L, true),
                pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT, LeaseHolder.DESKTOP, 2L, true),
                pane(p3, 120, 35, PromptState.UNKNOWN, LeaseHolder.DESKTOP, 3L, false)
            )
        )
        val beforeSwitch = h.sock.sentRemoteFrames().size
        h.sm.selectPane(p2)
        val sent = h.sock.sentRemoteFrames().drop(beforeSwitch)
        assertEquals(2, sent.size)
        val lease = sent[0] as RemoteWireFrame.LeaseAcquire
        val attach = sent[1] as RemoteWireFrame.PaneAttach
        assertEquals(p2, lease.paneId); assertTrue(lease.force); assertEquals(80, lease.cols); assertEquals(52, lease.rows)
        assertEquals(p2, attach.paneId); assertEquals(0L, attach.lastSeenSeq); assertFalse(attach.forceFormatter)
        assertEquals(Triple(0, 80, 52), h.sink.formatterResets.last())

        val beforeExited = h.sock.sentRemoteFrames().size
        h.sm.selectPane(p3)
        val exitedSent = h.sock.sentRemoteFrames().drop(beforeExited)
        assertEquals(1, exitedSent.size)
        assertTrue(exitedSent[0] is RemoteWireFrame.PaneAttach)
        assertEquals(Triple(0, 120, 35), h.sink.formatterResets.last())
    }

    @Test
    fun emitsExactSingleCtrlLAfterLeaseStateAndPostAttachResyncAndNeverDoubles() {
        val h = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT, epoch = 2L)))
        h.sm.selectPane(p2)

        // LeaseState arrives BEFORE SnapshotEnd: updates pane.cols=80, must NOT prematurely emit or drop armed redraw.
        h.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(0, h.sock.sentCtrlLCount())
        assertEquals(80, h.sm.snapshot().panes.find { it.paneId == p2 }!!.cols)

        // Binary snapshot fails once -> formatter fallback retry keeps armed redraw until fallback completes.
        h.sink.failBinaryOnce = true
        deliverSnapshot(h.sock, p2, 10L, WireFrameCodec.SNAPSHOT_FORMAT_BINARY)
        assertEquals(0, h.sock.sentCtrlLCount())
        deliverSnapshot(h.sock, p2, 10L, WireFrameCodec.SNAPSHOT_FORMAT_FORMATTER_VT)
        assertEquals(1, h.sock.sentCtrlLCount())
        val firstInput = h.sock.sentRemoteFrames().filterIsInstance<RemoteWireFrame.PaneInput>().single()
        assertArrayEquals(byteArrayOf(0x0C), firstInput.data)

        // Daemon acknowledges 0x0C; repeat LeaseState and SnapshotEnd never double-emit 0x0C.
        h.sock.simulateInbound(wrap(encodeInputAck(p2, firstInput.clientInstanceId, firstInput.clientInputSeq)))
        h.sock.simulateInbound(wrap(encodeLeaseState(p2, 4L, LeaseHolder.MOBILE, 80, 52)))
        deliverSnapshot(h.sock, p2, 11L, WireFrameCodec.SNAPSHOT_FORMAT_BINARY)
        assertEquals(1, h.sock.sentCtrlLCount())

        // Delta-replay resync completion also emits exact single 0x0C.
        val d = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT, epoch = 2L)))
        d.sm.selectPane(p2)
        d.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(0, d.sock.sentCtrlLCount())
        d.sock.simulateInbound(wrap(encodeDelta(p2, 5L, "prompt$ ")))
        assertEquals(1, d.sock.sentCtrlLCount())

        // Out-of-order SnapshotEnd before LeaseState(MOBILE) still emits once when LeaseState arrives.
        val ooo = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT, epoch = 2L)))
        ooo.sm.selectPane(p2)
        deliverSnapshot(ooo.sock, p2, 10L)
        assertEquals(0, ooo.sock.sentCtrlLCount())
        ooo.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(1, ooo.sock.sentCtrlLCount())
    }

    @Test
    fun takeControlAndActiveDesktopRetapEmitSingleCtrlLWhileRepeatMobileTakeControlDoesNot() {
        val h1 = setup(listOf(pane(p1, 140, 40, PromptState.WAITING_FOR_INPUT)))
        deliverSnapshot(h1.sock, p1, 1L)
        h1.sm.takeControl()
        h1.sock.simulateInbound(wrap(encodeLeaseState(p1, 2L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(1, h1.sock.sentCtrlLCount())
        val firstInput = h1.sock.sentRemoteFrames().filterIsInstance<RemoteWireFrame.PaneInput>().single()
        h1.sock.simulateInbound(wrap(encodeInputAck(p1, firstInput.clientInstanceId, firstInput.clientInputSeq)))
        h1.sm.takeControl()
        h1.sock.simulateInbound(wrap(encodeLeaseState(p1, 3L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(1, h1.sock.sentCtrlLCount())

        val h2 = setup(listOf(pane(p1, 140, 40, PromptState.WAITING_FOR_INPUT)))
        deliverSnapshot(h2.sock, p1, 1L)
        h2.sm.selectPane(p1)
        h2.sock.simulateInbound(wrap(encodeLeaseState(p1, 2L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(1, h2.sock.sentCtrlLCount())
    }

    @Test
    fun failClosedZeroCtrlLOnAltScreenMouseTrackingNonIdleAndNonShrink() {
        fun switchAndResync(p2Spec: PaneSummary, leaseCols: Int = 80, modeFlags: Int = 0): Int {
            val h = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), p2Spec))
            h.sink.nextSnapshotFrame = TerminalRenderFrame.EMPTY.copy(modeFlags = modeFlags)
            h.sm.selectPane(p2)
            h.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, leaseCols, 52)))
            deliverSnapshot(h.sock, p2, 10L)
            return h.sock.sentCtrlLCount()
        }
        assertEquals(0, switchAndResync(pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT), modeFlags = TerminalRenderFrame.FLAG_ALT_SCREEN))
        assertEquals(0, switchAndResync(pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT), modeFlags = TerminalRenderFrame.FLAG_MOUSE_TRACKING))
        assertEquals(0, switchAndResync(pane(p2, 140, 40, PromptState.RUNNING)))
        assertEquals(0, switchAndResync(pane(p2, 140, 40, PromptState.UNKNOWN)))
        assertEquals(0, switchAndResync(pane(p2, 80, 40, PromptState.WAITING_FOR_INPUT), leaseCols = 80))
        assertEquals(0, switchAndResync(pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT), leaseCols = 140))
    }

    @Test
    fun failClosedZeroCtrlLOnQueuedInputDirectSendUserInputPaneSwitchAndDisconnect() {
        // Pre-queued input blocks arming.
        val q = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT)))
        q.sm.inputQueue.enqueue(p2, "ls\r".toByteArray())
        q.sm.selectPane(p2)
        q.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        deliverSnapshot(q.sock, p2, 10L)
        assertEquals(0, q.sock.sentCtrlLCount())

        // Direct sendUserInput on Desktop-leased wide idle pane NEVER arms 0x0C.
        val direct = setup(listOf(pane(p1, 140, 40, PromptState.WAITING_FOR_INPUT)))
        deliverSnapshot(direct.sock, p1, 1L)
        assertTrue(direct.sm.sendUserInput("pwd\r".toByteArray()))
        direct.sock.simulateInbound(wrap(encodeLeaseState(p1, 2L, LeaseHolder.MOBILE, 80, 52)))
        assertEquals(0, direct.sock.sentCtrlLCount())

        // User typing after arming before resync completes cancels pending 0x0C.
        val typed = setup(listOf(pane(p1, 140, 40, PromptState.RUNNING), pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT)))
        typed.sm.selectPane(p2)
        assertTrue(typed.sm.sendUserInput("x".toByteArray()))
        typed.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        deliverSnapshot(typed.sock, p2, 10L)
        assertEquals(0, typed.sock.sentCtrlLCount())

        // Pane switch before resync clears armed state.
        val sw = setup(listOf(
            pane(p1, 140, 40, PromptState.RUNNING),
            pane(p2, 140, 40, PromptState.WAITING_FOR_INPUT),
            pane(p3, 80, 40, PromptState.RUNNING, LeaseHolder.MOBILE)
        ))
        sw.sm.selectPane(p2)
        sw.sm.selectPane(p3)
        sw.sock.simulateInbound(wrap(encodeLeaseState(p2, 3L, LeaseHolder.MOBILE, 80, 52)))
        deliverSnapshot(sw.sock, p2, 10L)
        assertEquals(0, sw.sock.sentCtrlLCount())

        // Disconnect before resync clears armed state even after reconnect + LeaseState + SnapshotEnd.
        sw.sm.selectPane(p2)
        sw.sm.disconnect()
        sw.sm.connect(testProfile())
        sw.sock.simulateOpen()
        sw.sock.simulateInbound(byteArrayOf(0x02))
        sw.sock.simulateInbound(wrap(encodeLeaseState(p2, 4L, LeaseHolder.MOBILE, 80, 52)))
        deliverSnapshot(sw.sock, p2, 11L)
        assertEquals(0, sw.sock.sentCtrlLCount())
    }
}
