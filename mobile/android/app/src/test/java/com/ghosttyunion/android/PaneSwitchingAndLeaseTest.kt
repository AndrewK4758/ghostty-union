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
import org.junit.Assert.assertFalse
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
        val resizes = ArrayList<Pair<Int, Int>>()
        var mouseResponse: ByteArray? = null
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
        override fun resize(cols: Int, rows: Int): Boolean {
            resizes.add(cols to rows)
            return true
        }
        override fun scrollToBottom(): Boolean {
            scrollToBottomCalls++
            return true
        }
        override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
        override fun encodeMouseEvent(action: Int, button: Int, col: Int, row: Int, mods: Int): ByteArray? =
            mouseResponse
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

        // Switch pane1 -> pane2: wipes shared buffer, acquires lease FIRST, then attaches seq 0.
        val beforeSwitch1 = sock.sentRemoteFrames().size
        sm.selectPane(pane2)
        assertEquals(pane2, sm.snapshot().activePaneId)
        assertEquals(listOf(Triple(0, 120, 40), Triple(0, 80, 24)), sink.formatterResets)

        val switch1Frames = sock.sentRemoteFrames().drop(beforeSwitch1)
        assertEquals(2, switch1Frames.size)
        val lease2 = switch1Frames[0] as RemoteWireFrame.LeaseAcquire
        val attach2 = switch1Frames[1] as RemoteWireFrame.PaneAttach
        assertEquals(pane2, lease2.paneId)
        assertEquals(5L, lease2.expectedEpoch)
        assertTrue(lease2.force)
        assertEquals(pane2, attach2.paneId)
        assertEquals(0L, attach2.lastSeenSeq)
        assertFalse(attach2.forceFormatter)

        sock.simulateInbound(wrapTransport(encodePaneDelta(pane2, 22L, "pane2-screen")))

        // Switch pane2 -> pane1: MUST clear lastSeenSeqByPane[pane1] (send lastSeenSeq=0), wipe buffer, and acquire lease before attach!
        val beforeSwitch2 = sock.sentRemoteFrames().size
        sm.selectPane(pane1)
        assertEquals(pane1, sm.snapshot().activePaneId)
        assertEquals(3, sink.formatterResets.size)
        assertEquals(Triple(0, 80, 24), sink.formatterResets[2])

        val switch2Frames = sock.sentRemoteFrames().drop(beforeSwitch2)
        assertEquals(2, switch2Frames.size)
        val lease1 = switch2Frames[0] as RemoteWireFrame.LeaseAcquire
        val attach1 = switch2Frames[1] as RemoteWireFrame.PaneAttach
        assertEquals(pane1, lease1.paneId)
        assertTrue(lease1.force)
        assertEquals(pane1, attach1.paneId)
        assertEquals(0L, attach1.lastSeenSeq)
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
        val resetsBeforeRetap = sink.formatterResets.size
        val beforeRetap = sock.sentRemoteFrames().size
        sm.selectPane(pane1)
        assertEquals(resetsBeforeRetap, sink.formatterResets.size)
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

    @Test
    fun updateViewportDimensionsFeedsMeasuredSizeToSelectPaneAndSkipsRedundantResizeLease() {
        val (sm, sock, sink) = setupConnected(
            listOf(
                PaneSummary(pane1, "zsh", "/a", 80, 52, PromptState.RUNNING, LeaseHolder.MOBILE, 4L, true),
                PaneSummary(pane2, "agy", "/b", 120, 40, PromptState.RUNNING, LeaseHolder.DESKTOP, 5L, true)
            )
        )

        // Synchronously update viewport dims before any resize or switch -> emits ZERO frames.
        val beforeUpdate = sock.sentRemoteFrames().size
        sm.updateViewportDimensions(80, 52)
        assertEquals(beforeUpdate, sock.sentRemoteFrames().size)

        // Already Mobile-leased at 80x52 -> onDebouncedResize syncs local sink, skips redundant LeaseAcquire!
        sm.onDebouncedResize(80, 52)
        assertEquals(listOf(80 to 52), sink.resizes)
        assertEquals(beforeUpdate, sock.sentRemoteFrames().size)

        // Real dimension change (80x30 for IME) DOES emit LeaseAcquire.
        sm.onDebouncedResize(80, 30)
        val resizeLease = sock.sentRemoteFrames().drop(beforeUpdate).filterIsInstance<RemoteWireFrame.LeaseAcquire>().single()
        assertEquals(80, resizeLease.cols)
        assertEquals(30, resizeLease.rows)

        // Switching to pane2 uses measured 80x30 on its very first LeaseAcquire!
        val beforeSwitch = sock.sentRemoteFrames().size
        sm.selectPane(pane2)
        val switchLease = sock.sentRemoteFrames().drop(beforeSwitch).filterIsInstance<RemoteWireFrame.LeaseAcquire>().single()
        assertEquals(pane2, switchLease.paneId)
        assertEquals(80, switchLease.cols)
        assertEquals(30, switchLease.rows)
    }

    @Test
    fun remoteActivePaneDisappearanceResetsTerminalAndSeqAndSendMouseRoutesThroughSink() {
        val (sm, sock, sink) = setupConnected(
            listOf(
                PaneSummary(pane1, "zsh", "/a", 80, 40, PromptState.RUNNING, LeaseHolder.MOBILE, 1L, true),
                PaneSummary(pane2, "vim", "/b", 80, 40, PromptState.RUNNING, LeaseHolder.MOBILE, 2L, true)
            )
        )
        // Visit pane2 so lastSeenSeqByPane[pane2] becomes non-zero, then return to pane1.
        sm.selectPane(pane2)
        sock.simulateInbound(wrapTransport(encodePaneDelta(pane2, 15L, "pane2-old")))
        sm.selectPane(pane1)
        val resetsBeforeVanish = sink.formatterResets.size
        val framesBeforeVanish = sock.sentRemoteFrames().size

        // Remote desktop closes pane1 -> WORKSPACE_STATE omits pane1.
        sock.simulateInbound(
            wrapTransport(
                WireFrameCodec.encodeWorkspaceState(
                    listOf(PaneSummary(pane2, "vim", "/b", 80, 40, PromptState.RUNNING, LeaseHolder.MOBILE, 2L, true))
                ).getOrThrow()
            )
        )
        assertEquals(pane2, sm.snapshot().activePaneId)
        assertEquals(resetsBeforeVanish + 1, sink.formatterResets.size)
        val attach = sock.sentRemoteFrames().drop(framesBeforeVanish).filterIsInstance<RemoteWireFrame.PaneAttach>().single()
        assertEquals(pane2, attach.paneId)
        assertEquals(0L, attach.lastSeenSeq)

        // sendMouseEvent returns false when tracking is off (empty/null) and sends PaneInput when encoded.
        sink.mouseResponse = ByteArray(0)
        assertFalse(sm.sendMouseEvent(0, 4, 5, 3, 0))
        sink.mouseResponse = "\u001B[<64;6;4M".toByteArray()
        val beforeMouse = sock.sentRemoteFrames().size
        assertTrue(sm.sendMouseEvent(0, 4, 5, 3, 0))
        val mouseInput = sock.sentRemoteFrames().drop(beforeMouse).filterIsInstance<RemoteWireFrame.PaneInput>().single()
        assertEquals("\u001B[<64;6;4M", String(mouseInput.data))
    }
}
