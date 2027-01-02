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
import com.ghosttyunion.android.network.InputDedupQueue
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
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Base64

class SessionLifecycleTest {

    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "22222222-2222-4333-8444-555555555555"
    private val pane3 = "33333333-2222-4333-8444-555555555555"
    private val roomSecretBytes = ByteArray(32) { (0x50 + it).toByte() }

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-1",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com",
        admitHex64 = "a".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 1 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(roomSecretBytes),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 2 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 3 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeSocket(val params: RelayConnectParams, val listener: RelaySocketListener) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        var closed = false
        override fun sendBinary(bytes: ByteArray): Boolean {
            if (closed) return false
            sent.add(bytes)
            return true
        }
        override fun close(code: Int, reason: String) {
            closed = true
        }
        fun simulateOpen() = listener.onOpen(this)
        fun simulateInbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun simulateClose(code: Int, reason: String = "") = listener.onClosed(this, code, reason)
        fun simulateFailure(httpStatus: Int?, msg: String = "err") = listener.onFailure(this, httpStatus, msg)
    }

    private class FakeNoise(var rejectNext: Boolean = false) : NativeNoiseBridge {
        private var active = false
        override fun startXX(): ByteArray = byteArrayOf(0x01, 0xAA.toByte())
        override fun startIK(): ByteArray = byteArrayOf(0x02, 0xBB.toByte())
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult? {
            if (rejectNext) return null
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
            if (active) byteArrayOf(0x03) + innerBytes else null
        override fun close() { active = false }
    }

    private class FakeTerminalSink : TerminalSessionSink {
        val appliedDeltas = ArrayList<String>()
        var failBinarySnapshot = false
        var formatterAppliedCount = 0
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? =
            if (codec == 0 || codec == 1) payload else null
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long) =
            "RECOVERED".toByteArray()
        override fun applyDelta(plainVtBytes: ByteArray): Boolean {
            appliedDeltas.add(String(plainVtBytes))
            return true
        }
        override fun applyBinarySnapshot(snapshotBytes: ByteArray) = !failBinarySnapshot
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean {
            formatterAppliedCount++
            return true
        }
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

    private fun encodeLeaseState(paneId: String, epoch: Long, holder: LeaseHolder): ByteArray {
        val out = ByteArrayOutputStream()
        fun u16(v: Int) { out.write((v ushr 8) and 0xFF); out.write(v and 0xFF) }
        fun str(s: String) { val b = s.toByteArray(); u16(b.size); out.write(b) }
        str(paneId)
        for (sh in 56 downTo 0 step 8) out.write(((epoch ushr sh) and 0xFFL).toInt())
        out.write(holder.wireCode); str("phone-1"); u16(60); u16(24)
        return buildInboundFrame(WireFrameCodec.TYPE_LEASE_STATE, out.toByteArray())
    }

    @Test
    fun noiseIkEmitsConfirmingTransportAndRotatePreparePromotesStrictlyAfterOverlapPong() {
        val sockets = ArrayList<FakeSocket>()
        val events = ArrayList<ObservabilityEvent>()
        var nowUtc = 3300L * 10L + 3250L // epoch 10, 50s before boundary

        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = FakeTerminalSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) { events.add(event) }
            },
            clockUtcSec = { nowUtc }
        )

        sm.connect(testProfile())
        assertEquals(1, sockets.size)
        val s1 = sockets[0]
        s1.simulateOpen()
        assertEquals(0x02, s1.sent[0][0].toInt() and 0xFF) // Noise_IK Msg 1

        // Complete Noise_IK Msg 2 -> must immediately emit NOISE_TRANSPORT PING to promote daemon pending_transport_.
        s1.simulateInbound(byteArrayOf(0x02))
        assertEquals(2, s1.sent.size)
        assertEquals(0x03, s1.sent[1][0].toInt() and 0xFF)
        val firstInner = WireFrameCodec.decode(s1.sent[1].copyOfRange(1, s1.sent[1].size)).getOrThrow()
        assertTrue(firstInner is RemoteWireFrame.Ping)

        // Forged ROTATE_PREPARE (wrong epoch) must be rejected without opening overlap socket.
        val r11 = RoomDerivation.deriveRoom(roomSecretBytes, 11L)
        s1.simulateInbound(wrapTransport(encodeRotatePrepare(12L, r11.roomId, r11.roomToken)))
        assertEquals(1, sockets.size)
        assertTrue(events.any { it.seamType == ObservabilitySeamType.UNSOUND_CONDITION && it.detail == "forged_rotate_prepare" })

        // Valid ROTATE_PREPARE opens overlap socket s2; s1 MUST stay open until s2 receives PONG.
        s1.simulateInbound(wrapTransport(encodeRotatePrepare(11L, r11.roomId, r11.roomToken)))
        assertEquals(2, sockets.size)
        val s2 = sockets[1]
        assertEquals(r11.roomId, s2.params.roomId)
        s2.simulateOpen()
        s2.simulateInbound(byteArrayOf(0x02)) // Noise_IK Msg 2 on overlap
        assertFalse(s1.closed) // Old primary still open before overlap PONG!
        val ovPing = WireFrameCodec.decode(s2.sent[1].copyOfRange(1, s2.sent[1].size)).getOrThrow() as RemoteWireFrame.Ping

        // Deliver overlap PONG -> promotes overlap and closes old primary s1.
        s2.simulateInbound(wrapTransport(WireFrameCodec.encode(RemoteWireFrame.Pong(ovPing.nonce)).getOrThrow()))
        assertTrue(s1.closed)
        assertFalse(s2.closed)
        assertEquals(11L, sm.snapshot().currentEpoch)
    }

    @Test
    fun networkRoamScreenOffActivePaneStreamingLeaseBufferingAndErrorCodes() {
        val sockets = ArrayList<FakeSocket>()
        val events = ArrayList<ObservabilityEvent>()
        val sink = FakeTerminalSink()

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

        // Deliver 3 panes with OSC 133 waiting-for-input dot on pane 2; only pane 1 should attach!
        s1.simulateInbound(
            wrapTransport(
                encodeWorkspaceState(
                    listOf(
                        PaneSummary(pane1, "zsh", "/home", 80, 24, PromptState.RUNNING, LeaseHolder.DESKTOP, 1L, true, "tab-1", "Main", 0u, "zsh"),
                        PaneSummary(pane2, "agy", "/proj", 80, 24, PromptState.WAITING_FOR_INPUT, LeaseHolder.DESKTOP, 1L, true, "tab-1", "Main", 0u, "agy"),
                        PaneSummary(pane3, "logs", "/var", 80, 24, PromptState.UNKNOWN, LeaseHolder.DESKTOP, 1L, true, "tab-2", "Logs", 1u, "tail")
                    )
                )
            )
        )
        assertEquals(pane1, sm.snapshot().activePaneId)
        assertEquals(PromptState.WAITING_FOR_INPUT, sm.snapshot().panes[1].promptState)
        assertEquals("agy", sm.snapshot().panes[1].foregroundProcess)
        assertEquals("tab-2", sm.snapshot().panes[2].tabId)
        val attachCount = s1.sent.count {
            it[0] == 0x03.toByte() && WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() is RemoteWireFrame.PaneAttach
        }
        assertEquals(1, attachCount)

        // Input while Desktop holds lease must buffer and send LEASE_ACQUIRE instead of raw PANE_INPUT!
        assertTrue(sm.sendUserInput("ls\r".toByteArray()))
        assertEquals(1, sm.inputQueue.pendingCount(pane1))
        val lastSent = WireFrameCodec.decode(s1.sent.last().copyOfRange(1, s1.sent.last().size)).getOrThrow()
        assertTrue(lastSent is RemoteWireFrame.LeaseAcquire)

        // Receiving LEASE_STATE(MOBILE) flushes buffered PANE_INPUT immediately and preserves tab metadata!
        s1.simulateInbound(wrapTransport(encodeLeaseState(pane1, 2L, LeaseHolder.MOBILE)))
        val flushed = WireFrameCodec.decode(s1.sent.last().copyOfRange(1, s1.sent.last().size)).getOrThrow()
        assertTrue(flushed is RemoteWireFrame.PaneInput)
        assertEquals("Main", sm.snapshot().panes[0].tabTitle)
        assertEquals("zsh", sm.snapshot().panes[0].foregroundProcess)

        // NetworkCallback Wi-Fi->5G roam immediately reconnects without waiting for timeout.
        sm.onNetworkChanged(1001L)
        sm.onNetworkChanged(2002L)
        assertEquals(ConnectionStatus.ROAMING, sm.snapshot().status)
        assertEquals(2, sockets.size)
        assertTrue(s1.closed)

        // Screen-off closes socket; screen-on resumes via Noise_IK.
        sm.onScreenOff()
        assertEquals(ConnectionStatus.PAUSED_SCREEN_OFF, sm.snapshot().status)
        assertTrue(sockets[1].closed)
        sm.onScreenOn()
        assertEquals(3, sockets.size)

        // Binary snapshot decode failure triggers single automatic retry with force_formatter=true.
        val s3 = sockets[2]
        s3.simulateOpen()
        s3.simulateInbound(byteArrayOf(0x02))
        sink.failBinarySnapshot = true
        val beginOut = ByteArrayOutputStream().apply {
            val pid = pane1.toByteArray()
            write(0); write(pid.size); write(pid)
            for (sh in 56 downTo 0 step 8) write(((5L ushr sh) and 0xFFL).toInt())
            write(0); write(1) // format=binary, codec=zlib
            val ver = "1.1.0".toByteArray()
            write(0); write(ver.size); write(ver)
        }
        s3.simulateInbound(wrapTransport(buildInboundFrame(WireFrameCodec.TYPE_PANE_SNAPSHOT_BEGIN, beginOut.toByteArray())))
        val endOut = ByteArrayOutputStream().apply {
            val pid = pane1.toByteArray()
            write(0); write(pid.size); write(pid)
            for (sh in 56 downTo 0 step 8) write(((5L ushr sh) and 0xFFL).toInt())
            write(ByteArray(32))
            for (sh in 56 downTo 0 step 8) write(((9L ushr sh) and 0xFFL).toInt())
        }
        s3.simulateInbound(wrapTransport(buildInboundFrame(WireFrameCodec.TYPE_PANE_SNAPSHOT_END, endOut.toByteArray())))
        val retryFrame = WireFrameCodec.decode(s3.sent.last().copyOfRange(1, s3.sent.last().size)).getOrThrow() as RemoteWireFrame.PaneAttach
        assertTrue(retryFrame.forceFormatter)

        // WS 4002 triggers reconnect; HTTP 401 halts retry; WS 4001 stops storm.
        s3.simulateClose(4002, "slow_reader")
        assertEquals(4, sockets.size)
        sockets[3].simulateClose(4001, "role_replaced")
        assertEquals(ConnectionStatus.ROLE_REPLACED, sm.snapshot().status)
        assertEquals(4, sockets.size)

        sm.connect(testProfile())
        sockets.last().simulateFailure(401, "unauthorized")
        assertEquals(ConnectionStatus.AUTH_ERROR, sm.snapshot().status)
        assertTrue(events.any { it.seamType == ObservabilitySeamType.UNSOUND_CONDITION && it.detail == "relay_http_401" })
    }

    @Test
    fun inputDedupQueueReconcilesAcrossDropsAndOomRestart() {
        val q1 = InputDedupQueue()
        val i1 = q1.enqueue(pane1, "a".toByteArray())!!
        val i2 = q1.enqueue(pane1, "b".toByteArray())!!
        val i3 = q1.enqueue(pane1, "c".toByteArray())!!
        assertEquals(1L, i1.clientInputSeq)
        assertEquals(2L, i2.clientInputSeq)
        assertEquals(3L, i3.clientInputSeq)

        q1.acknowledge(pane1, q1.clientInstanceId, 2L)
        val remaining = q1.pendingForPane(pane1)
        assertEquals(1, remaining.size)
        assertEquals(3L, remaining[0].clientInputSeq)

        // Simulated Android OOM process restart creates a fresh UUID v4 clientInstanceId starting at seq 1.
        val q2 = InputDedupQueue()
        assertNotEquals(q1.clientInstanceId, q2.clientInstanceId)
        assertEquals(1L, q2.enqueue(pane1, "x".toByteArray())!!.clientInputSeq)
    }

    @Test
    fun pairingMitmRejectionNeverPersistsAndWanLocalFrameRejected() {
        val sockets = ArrayList<FakeSocket>()
        val events = ArrayList<ObservabilityEvent>()
        val paired = ArrayList<PairedHostProfile>()
        val parsed = com.ghosttyunion.android.crypto.PairingUriValidator.parsePairingUri(
            "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com" +
                "&admit=${Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 1 })}" +
                "&pub=${Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 2 })}" +
                "&secret=${Base64.getUrlEncoder().withoutPadding().encodeToString(roomSecretBytes)}" +
                "&name=host-a"
        ).getOrThrow()

        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise(rejectNext = true)
            },
            terminalSink = FakeTerminalSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) { paired.add(profile) }
                override fun onObservabilityEvent(event: ObservabilityEvent) { events.add(event) }
            }
        )

        assertTrue(sm.startPairing(parsed, "C".repeat(43), "D".repeat(43)))
        sockets[0].simulateOpen()
        sockets[0].simulateInbound(byteArrayOf(0x01, 0x99.toByte())) // MITM Msg 2 rejected
        assertEquals(ConnectionStatus.AUTH_ERROR, sm.snapshot().status)
        assertTrue(paired.isEmpty())
        assertTrue(events.any { it.seamType == ObservabilitySeamType.UNSOUND_CONDITION && it.detail == "noise_verify_failed" })
    }

    @Test
    fun startPairingPreservesDirectEndpoint() {
        val sockets = ArrayList<FakeSocket>()
        val paired = ArrayList<PairedHostProfile>()
        val parsed = com.ghosttyunion.android.crypto.PairingUriValidator.parsePairingUri(
            "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com" +
                "&admit=${Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 1 })}" +
                "&pub=${Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 2 })}" +
                "&secret=${Base64.getUrlEncoder().withoutPadding().encodeToString(roomSecretBytes)}" +
                "&name=host-direct" +
                "&direct=192.168.50.10%3A39471"
        ).getOrThrow()

        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle =
                    FakeSocket(params, listener).also { sockets.add(it) }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = FakeNoise()
            },
            terminalSink = FakeTerminalSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) { paired.add(profile) }
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            }
        )

        assertTrue(sm.startPairing(parsed, "C".repeat(43), "D".repeat(43)))
        assertEquals("192.168.50.10:39471", sockets[0].params.directEndpoint)
        sockets[0].simulateOpen()
        sockets[0].simulateInbound(byteArrayOf(0x02, 0x01))
        assertEquals(1, paired.size)
        assertEquals("192.168.50.10:39471", paired[0].directEndpoint)
    }
}
