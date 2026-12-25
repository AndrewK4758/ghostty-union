package com.ghosttyunion.android

import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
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

class SessionRolloverAndSafetyTest {

    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "22222222-2222-4333-8444-555555555555"
    private val roomSecretBytes = ByteArray(32) { (0x60 + it).toByte() }

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-rollover",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com/v1/relay",
        admitHex64 = "b".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 4 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(roomSecretBytes),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 5 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 6 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeSocket(
        val params: RelayConnectParams,
        val listener: RelaySocketListener
    ) : RelaySocketHandle {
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
    }

    private class FakeNoise : NativeNoiseBridge {
        private var active = false
        override fun startXX(): ByteArray = byteArrayOf(0x01, 0xAA.toByte())
        override fun startIK(): ByteArray = byteArrayOf(0x02, 0xBB.toByte())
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

    private class RecordingTerminalSink : TerminalSessionSink {
        val appliedDeltas = ArrayList<String>()
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long) = ByteArray(0)
        override fun applyDelta(plainVtBytes: ByteArray): Boolean {
            appliedDeltas.add(String(plainVtBytes))
            return true
        }
        override fun applyBinarySnapshot(snapshotBytes: ByteArray) = true
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int) = true
        override fun resize(cols: Int, rows: Int) = true
        override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
        override fun currentRenderFrame() = TerminalRenderFrame.EMPTY
    }

    private fun wrapTransport(inner: ByteArray): ByteArray = byteArrayOf(0x03) + inner

    private fun buildInboundFrame(type: Int, payload: ByteArray): ByteArray {
        val bb = ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
        bb.put(type.toByte()).putInt(payload.size).put(payload)
        return bb.array()
    }

    private fun encodeWorkspaceState(panes: List<PaneSummary>): ByteArray =
        WireFrameCodec.encodeWorkspaceState(panes).getOrThrow()

    private fun encodeRotatePrepare(nextEpoch: Long, roomId: String, roomToken: String): ByteArray {
        val out = ByteArrayOutputStream()
        fun u16(v: Int) { out.write((v ushr 8) and 0xFF); out.write(v and 0xFF) }
        fun str(s: String) { val b = s.toByteArray(); u16(b.size); out.write(b) }
        for (sh in 56 downTo 0 step 8) out.write(((nextEpoch ushr sh) and 0xFFL).toInt())
        str(roomId); str(roomToken)
        return buildInboundFrame(WireFrameCodec.TYPE_ROTATE_PREPARE, out.toByteArray())
    }

    private fun encodePaneDelta(paneId: String, seq: Long, text: String): ByteArray {
        val out = ByteArrayOutputStream()
        val pid = paneId.toByteArray()
        out.write((pid.size ushr 8) and 0xFF); out.write(pid.size and 0xFF); out.write(pid)
        for (sh in 56 downTo 0 step 8) out.write(((seq ushr sh) and 0xFFL).toInt())
        out.write(WireFrameCodec.CODEC_RAW)
        val payload = text.toByteArray()
        for (sh in 24 downTo 0 step 8) out.write((payload.size ushr sh) and 0xFF)
        out.write(payload)
        return buildInboundFrame(WireFrameCodec.TYPE_PANE_DELTA, out.toByteArray())
    }

    @Test
    fun promotedOverlapSocketContinuesReceivingDeltasSecondRolloverAndCloseEvents() {
        val sockets = ArrayList<FakeSocket>()
        val sink = RecordingTerminalSink()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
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
            clockUtcSec = { 3300L * 10L + 3250L }
        )

        sm.connect(testProfile())
        val s1 = sockets[0]
        s1.simulateOpen()
        s1.simulateInbound(byteArrayOf(0x02))
        s1.simulateInbound(
            wrapTransport(
                encodeWorkspaceState(
                    listOf(PaneSummary(pane1, "zsh", "/home", 80, 24, PromptState.RUNNING, LeaseHolder.MOBILE, 1L, true))
                )
            )
        )

        // Rollover 10 -> 11
        val r11 = RoomDerivation.deriveRoom(roomSecretBytes, 11L)
        s1.simulateInbound(wrapTransport(encodeRotatePrepare(11L, r11.roomId, r11.roomToken)))
        val s2 = sockets[1]
        s2.simulateOpen()
        s2.simulateInbound(byteArrayOf(0x02))
        val ovPing11 = WireFrameCodec.decode(s2.sent[1].copyOfRange(1, s2.sent[1].size)).getOrThrow() as RemoteWireFrame.Ping
        s2.simulateInbound(wrapTransport(WireFrameCodec.encode(RemoteWireFrame.Pong(ovPing11.nonce)).getOrThrow()))
        assertTrue(s1.closed)
        assertEquals(11L, sm.snapshot().currentEpoch)

        // Promoted s2 MUST keep processing PANE_DELTA, a SECOND ROTATE_PREPARE (11 -> 12), and WS 4001!
        s2.simulateInbound(wrapTransport(encodePaneDelta(pane1, 10L, "AFTER_ROTATE_11")))
        assertEquals(listOf("AFTER_ROTATE_11"), sink.appliedDeltas)

        val r12 = RoomDerivation.deriveRoom(roomSecretBytes, 12L)
        s2.simulateInbound(wrapTransport(encodeRotatePrepare(12L, r12.roomId, r12.roomToken)))
        assertEquals(3, sockets.size)
        val s3 = sockets[2]
        assertEquals(r12.roomId, s3.params.roomId)
        s3.simulateOpen()
        s3.simulateInbound(byteArrayOf(0x02))
        val ovPing12 = WireFrameCodec.decode(s3.sent[1].copyOfRange(1, s3.sent[1].size)).getOrThrow() as RemoteWireFrame.Ping
        s3.simulateInbound(wrapTransport(WireFrameCodec.encode(RemoteWireFrame.Pong(ovPing12.nonce)).getOrThrow()))
        assertTrue(s2.closed)
        assertFalse(s3.closed)
        assertEquals(12L, sm.snapshot().currentEpoch)

        // Verify promoted s3 still receives deltas and handles close(4001) cleanly.
        s3.simulateInbound(wrapTransport(encodePaneDelta(pane1, 11L, "AFTER_ROTATE_12")))
        assertEquals(listOf("AFTER_ROTATE_11", "AFTER_ROTATE_12"), sink.appliedDeltas)
        s3.simulateClose(4001, "role_replaced")
        assertEquals(ConnectionStatus.ROLE_REPLACED, sm.snapshot().status)
    }

    @Test
    fun synchronousTransportCallbacksInsideConnectDoNotRaceOrThrow() {
        val events = ArrayList<ObservabilityEvent>()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
                    val sock = FakeSocket(params, listener)
                    // Fire callbacks synchronously BEFORE connect() even returns!
                    listener.onOpen(sock)
                    listener.onFailure(sock, 401, "sync_401")
                    return sock
                }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = RecordingTerminalSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) { events.add(event) }
            },
            clockUtcSec = { 33000L }
        )

        sm.connect(testProfile())
        assertEquals(ConnectionStatus.AUTH_ERROR, sm.snapshot().status)
        assertTrue(events.any { it.seamType == ObservabilitySeamType.UNSOUND_CONDITION && it.detail == "relay_http_401" })
    }

    @Test
    fun oversizedTransportFrameEmitsBoundaryFaultAndResyncTelemetryEmitsOncePerAttach() {
        val sockets = ArrayList<FakeSocket>()
        val events = ArrayList<ObservabilityEvent>()
        val sink = RecordingTerminalSink()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = sink,
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) { events.add(event) }
            },
            clockUtcSec = { 33000L }
        )

        sm.connect(testProfile())
        val s1 = sockets[0]
        s1.simulateOpen()
        s1.simulateInbound(byteArrayOf(0x02))
        s1.simulateInbound(
            wrapTransport(
                encodeWorkspaceState(
                    listOf(
                        PaneSummary(pane1, "zsh", "/home", 80, 24, PromptState.RUNNING, LeaseHolder.MOBILE, 1L, true),
                        PaneSummary(pane2, "agy", "/proj", 80, 24, PromptState.WAITING_FOR_INPUT, LeaseHolder.MOBILE, 1L, true)
                    )
                )
            )
        )

        // 3 consecutive deltas on pane1 -> handoff.resync.path (delta_replay) must emit exactly ONCE!
        s1.simulateInbound(wrapTransport(encodePaneDelta(pane1, 1L, "one")))
        s1.simulateInbound(wrapTransport(encodePaneDelta(pane1, 2L, "two")))
        s1.simulateInbound(wrapTransport(encodePaneDelta(pane1, 3L, "three")))
        assertEquals(
            1,
            events.count { it.seamType == ObservabilitySeamType.RULE_DIVERGENCE && it.eventName == "handoff.resync.path" }
        )

        // Switch to pane2 -> next delta emits once for pane2 attach.
        sm.selectPane(pane2)
        s1.simulateInbound(wrapTransport(encodePaneDelta(pane2, 1L, "p2-a")))
        s1.simulateInbound(wrapTransport(encodePaneDelta(pane2, 2L, "p2-b")))
        assertEquals(
            2,
            events.count { it.seamType == ObservabilitySeamType.RULE_DIVERGENCE && it.eventName == "handoff.resync.path" }
        )

        // Oversized 0x03 outer transport frame (> 1,048,598 bytes) emits BOUNDARY_FAULT, NOT UNSOUND_CONDITION.
        val oversized = ByteArray(SessionStateMachine.MAX_VALID_TRANSPORT_OUTER_BYTES + 1)
        oversized[0] = 0x03
        s1.simulateInbound(oversized)
        assertTrue(
            events.any {
                it.seamType == ObservabilitySeamType.BOUNDARY_FAULT &&
                    it.eventName == "handoff.codec.limit_exceeded" &&
                    it.detail == "outer_transport_frame_too_large"
            }
        )
        assertFalse(events.any { it.seamType == ObservabilitySeamType.UNSOUND_CONDITION })
    }

    @Test
    fun malformedWorkspaceStateAndWan0x86EmitObservabilitySeamsWithoutMutatingPanes() {
        val sockets = ArrayList<FakeSocket>()
        val events = ArrayList<ObservabilityEvent>()
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = RecordingTerminalSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) { events.add(event) }
            },
            clockUtcSec = { 33000L }
        )

        sm.connect(testProfile())
        val s1 = sockets[0]
        s1.simulateOpen()
        s1.simulateInbound(byteArrayOf(0x02))
        val goodPanes = listOf(
            PaneSummary(pane1, "zsh", "/home", 80, 24, PromptState.RUNNING, LeaseHolder.MOBILE, 1L, true, "t1", "Work", 0u, "agy")
        )
        s1.simulateInbound(wrapTransport(encodeWorkspaceState(goodPanes)))
        assertEquals(goodPanes, sm.snapshot().panes)

        // Corrupt last byte of foreground_process to invalid UTF-8 (0xFF) -> BOUNDARY_FAULT, panes unchanged.
        val badWs = encodeWorkspaceState(goodPanes).copyOf()
        badWs[badWs.lastIndex] = 0xFF.toByte()
        s1.simulateInbound(wrapTransport(badWs))
        assertEquals(goodPanes, sm.snapshot().panes)
        assertTrue(
            events.any {
                it.seamType == ObservabilitySeamType.BOUNDARY_FAULT &&
                    it.eventName == "handoff.codec.limit_exceeded" &&
                    it.detail == "inner_decode_failed"
            }
        )

        // Deliver local-only 0x86 frame on WAN -> UNSOUND_CONDITION, panes unchanged.
        val local0x86 = byteArrayOf(0x86.toByte(), 0, 0, 0, 2, 0, 0)
        s1.simulateInbound(wrapTransport(local0x86))
        assertEquals(goodPanes, sm.snapshot().panes)
        assertTrue(
            events.any {
                it.seamType == ObservabilitySeamType.UNSOUND_CONDITION &&
                    it.eventName == "handoff.auth.rejected" &&
                    it.detail == "wan_local_ipc_rejected"
            }
        )
    }
}
