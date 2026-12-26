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
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Base64

class PaneSwitchingAndLeaseTest {

    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "22222222-2222-4333-8444-555555555555"
    private val paneExited = "33333333-2222-4333-8444-555555555555"
    private val paneMobile = "44444444-2222-4333-8444-555555555555"
    private val roomSecretBytes = ByteArray(32) { (0x70 + it).toByte() }

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-switch",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com/v1/relay",
        admitHex64 = "c".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 7 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(roomSecretBytes),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 8 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 9 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeSocket(val listener: RelaySocketListener) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        override fun sendBinary(bytes: ByteArray): Boolean {
            sent.add(bytes)
            return true
        }
        override fun close(code: Int, reason: String) {}
        fun simulateOpen() = listener.onOpen(this)
        fun simulateInbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun sentRemoteFrames(): List<RemoteWireFrame> = sent
            .filter { it.isNotEmpty() && (it[0].toInt() and 0xFF) == 0x03 }
            .mapNotNull { WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() }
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

    private class RecordingSink : TerminalSessionSink {
        val formatterResets = ArrayList<Triple<Int, Int, Int>>() // (byteLen, cols, rows)
        val appliedDeltas = ArrayList<String>()
        var scrollToBottomCalls = 0
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long) = ByteArray(0)
        override fun applyDelta(plainVtBytes: ByteArray): Boolean {
            appliedDeltas.add(String(plainVtBytes))
            return true
        }
        override fun applyBinarySnapshot(snapshotBytes: ByteArray) = true
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean {
            formatterResets.add(Triple(vtBytes.size, cols, rows))
            return true
        }
        override fun resize(cols: Int, rows: Int) = true
        override fun scrollToBottom(): Boolean {
            scrollToBottomCalls++
            return true
        }
        override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
        override fun currentRenderFrame() = TerminalRenderFrame.EMPTY
    }

    private fun wrapTransport(inner: ByteArray): ByteArray = byteArrayOf(0x03) + inner

    private fun encodePaneDelta(paneId: String, seq: Long, text: String): ByteArray {
        val out = ByteArrayOutputStream()
        val pid = paneId.toByteArray()
        out.write((pid.size ushr 8) and 0xFF); out.write(pid.size and 0xFF); out.write(pid)
        for (sh in 56 downTo 0 step 8) out.write(((seq ushr sh) and 0xFFL).toInt())
        out.write(WireFrameCodec.CODEC_RAW)
        val payload = text.toByteArray()
        for (sh in 24 downTo 0 step 8) out.write((payload.size ushr sh) and 0xFF)
        out.write(payload)
        val body = out.toByteArray()
        val bb = ByteBuffer.allocate(5 + body.size).order(ByteOrder.BIG_ENDIAN)
        bb.put(WireFrameCodec.TYPE_PANE_DELTA.toByte()).putInt(body.size).put(body)
        return bb.array()
    }

    private fun setupConnected(panes: List<PaneSummary>): Triple<SessionStateMachine, FakeSocket, RecordingSink> {
        lateinit var sock: FakeSocket
        val sink = RecordingSink()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(listener).also { sock = it }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = sink,
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            },
            clockUtcSec = { 33000L }
        )
        sm.connect(testProfile())
        sock.simulateOpen()
        sock.simulateInbound(byteArrayOf(0x02))
        sock.simulateInbound(wrapTransport(WireFrameCodec.encodeWorkspaceState(panes).getOrThrow()))
        return Triple(sm, sock, sink)
    }

    @Test
    fun switchingPane1ToPane2ToPane1ClearsBufferResetsSeqAndAutoAcquiresLease() {
        val (sm, sock, sink) = setupConnected(
            listOf(
                PaneSummary(pane1, "zsh", "/a", 120, 40, PromptState.RUNNING, LeaseHolder.DESKTOP, 3L, true, "t1", "Alpha", 0u, "zsh"),
                PaneSummary(pane2, "nvim", "/b", 120, 40, PromptState.RUNNING, LeaseHolder.DESKTOP, 5L, true, "t2", "Beta", 1u, "nvim")
            )
        )
        assertEquals(pane1, sm.snapshot().activePaneId)

        // Deliver delta on pane1 so lastSeenSeqByPane[pane1] becomes 10.
        sock.simulateInbound(wrapTransport(encodePaneDelta(pane1, 10L, "pane1-screen")))
        assertEquals(listOf("pane1-screen"), sink.appliedDeltas)

        // Switch pane1 -> pane2: wipes shared buffer, attaches seq 0, auto-acquires mobile lease with force=true.
        val beforeSwitch1 = sock.sentRemoteFrames().size
        sm.selectPane(pane2)
        assertEquals(pane2, sm.snapshot().activePaneId)
        assertEquals(listOf(Triple(0, 80, 24)), sink.formatterResets)

        val switch1Frames = sock.sentRemoteFrames().drop(beforeSwitch1)
        val attach2 = switch1Frames.filterIsInstance<RemoteWireFrame.PaneAttach>().single()
        assertEquals(pane2, attach2.paneId)
        assertEquals(0L, attach2.lastSeenSeq)
        val lease2 = switch1Frames.filterIsInstance<RemoteWireFrame.LeaseAcquire>().single()
        assertEquals(pane2, lease2.paneId)
        assertEquals(5L, lease2.expectedEpoch)
        assertTrue(lease2.force)

        sock.simulateInbound(wrapTransport(encodePaneDelta(pane2, 22L, "pane2-screen")))

        // Switch pane2 -> pane1: MUST clear lastSeenSeqByPane[pane1] (send lastSeenSeq=0), wipe buffer, and auto-take lease!
        val beforeSwitch2 = sock.sentRemoteFrames().size
        sm.selectPane(pane1)
        assertEquals(pane1, sm.snapshot().activePaneId)
        assertEquals(2, sink.formatterResets.size)
        assertEquals(Triple(0, 80, 24), sink.formatterResets[1])

        val switch2Frames = sock.sentRemoteFrames().drop(beforeSwitch2)
        val attach1 = switch2Frames.filterIsInstance<RemoteWireFrame.PaneAttach>().single()
        assertEquals(pane1, attach1.paneId)
        assertEquals(0L, attach1.lastSeenSeq)
        val lease1 = switch2Frames.filterIsInstance<RemoteWireFrame.LeaseAcquire>().single()
        assertEquals(pane1, lease1.paneId)
        assertTrue(lease1.force)
    }

    @Test
    fun retappingActiveDesktopPaneTakesControlAndExitedOrMobilePanesDoNotSendLeaseAcquire() {
        val (sm, sock, sink) = setupConnected(
            listOf(
                PaneSummary(pane1, "zsh", "/a", 80, 24, PromptState.RUNNING, LeaseHolder.DESKTOP, 2L, true),
                PaneSummary(paneExited, "done", "/b", 80, 24, PromptState.UNKNOWN, LeaseHolder.DESKTOP, 4L, false),
                PaneSummary(paneMobile, "agy", "/c", 80, 24, PromptState.RUNNING, LeaseHolder.MOBILE, 6L, true)
            )
        )

        // Re-tap active Desktop-leased pane1 -> sends LeaseAcquire(force=true) without clearing buffer or re-attaching.
        val beforeRetap = sock.sentRemoteFrames().size
        sm.selectPane(pane1)
        assertTrue(sink.formatterResets.isEmpty())
        val retapFrames = sock.sentRemoteFrames().drop(beforeRetap)
        assertTrue(retapFrames.filterIsInstance<RemoteWireFrame.PaneAttach>().isEmpty())
        val lease1 = retapFrames.filterIsInstance<RemoteWireFrame.LeaseAcquire>().single()
        assertEquals(pane1, lease1.paneId)
        assertTrue(lease1.force)

        // Switching to exited pane clears buffer and attaches, but never acquires lease.
        val beforeExited = sock.sentRemoteFrames().size
        sm.selectPane(paneExited)
        val exitedFrames = sock.sentRemoteFrames().drop(beforeExited)
        assertEquals(1, exitedFrames.filterIsInstance<RemoteWireFrame.PaneAttach>().size)
        assertTrue(exitedFrames.filterIsInstance<RemoteWireFrame.LeaseAcquire>().isEmpty())

        // Switching to already Mobile-leased pane clears buffer and attaches, without duplicate LeaseAcquire.
        val beforeMobile = sock.sentRemoteFrames().size
        sm.selectPane(paneMobile)
        val mobileFrames = sock.sentRemoteFrames().drop(beforeMobile)
        assertEquals(1, mobileFrames.filterIsInstance<RemoteWireFrame.PaneAttach>().size)
        assertTrue(mobileFrames.filterIsInstance<RemoteWireFrame.LeaseAcquire>().isEmpty())
    }

    @Test
    fun sendUserInputAndExplicitScrollToBottomInvokeTerminalSinkScrollToBottom() {
        val (sm, _, sink) = setupConnected(
            listOf(
                PaneSummary(pane1, "zsh", "/a", 80, 24, PromptState.RUNNING, LeaseHolder.MOBILE, 1L, true)
            )
        )
        assertEquals(0, sink.scrollToBottomCalls)
        assertTrue(sm.sendUserInput("echo hi\r".toByteArray()))
        assertEquals(1, sink.scrollToBottomCalls)
        assertTrue(sm.scrollToBottom())
        assertEquals(2, sink.scrollToBottomCalls)
    }
}
