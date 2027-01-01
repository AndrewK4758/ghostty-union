package com.ghosttyunion.android

import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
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
import java.util.Base64

class PaneManageWireTest {

    private val aliveId = "11111111-2222-4333-8444-555555555555"
    private val exitedId = "22222222-2222-4333-8444-555555555555"

    private fun testProfile() = PairedHostProfile(
        hostId = "host-pm",
        hostName = "workstation",
        relayUrl = "wss://relay.example.com",
        admitHex64 = "a".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 1 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 2 }),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 3 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 4 }),
        pairedAtUtcSec = 33000L
    )

    @Test
    fun emitsPaneManageFramesAndGuardsAliveCloseClientSide() {
        val sent = ArrayList<ByteArray>()
        lateinit var listenerRef: RelaySocketListener
        val fakeSock = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray): Boolean {
                sent.add(bytes)
                return true
            }
            override fun close(code: Int, reason: String) {}
        }
        val noise = object : NativeNoiseBridge {
            override fun startXX() = byteArrayOf(0x01)
            override fun startIK() = byteArrayOf(0x02)
            override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult =
                if (outerBytes[0] == 0x02.toByte()) {
                    NoiseStepResult(null, null, true, false, true)
                } else {
                    NoiseStepResult(null, outerBytes.copyOfRange(1, outerBytes.size), false, false, true)
                }
            override fun encryptInnerFrame(innerBytes: ByteArray) = byteArrayOf(0x03) + innerBytes
            override fun close() {}
        }
        val sink = object : TerminalSessionSink {
            override fun decompressDelta(payload: ByteArray, codec: Int) = payload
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
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
                    listenerRef = listener
                    return fakeSock
                }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(clientPrivateKeyB64: String, expectedHostPubB64: String) = noise
            },
            terminalSink = sink,
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: com.ghosttyunion.android.model.ObservabilityEvent) {}
            },
            clockUtcSec = { 33000L }
        )

        sm.connect(testProfile())
        listenerRef.onOpen(fakeSock)
        listenerRef.onBinaryMessage(fakeSock, byteArrayOf(0x02))
        val ws = WireFrameCodec.encodeWorkspaceState(
            listOf(
                PaneSummary(aliveId, "sh", "/tmp", 80, 24, PromptState.UNKNOWN, LeaseHolder.NONE, 1L, true),
                PaneSummary(exitedId, "old", "/tmp", 80, 24, PromptState.UNKNOWN, LeaseHolder.NONE, 1L, false)
            )
        ).getOrThrow()
        listenerRef.onBinaryMessage(fakeSock, byteArrayOf(0x03) + ws)
        assertEquals(ConnectionStatus.CONNECTED, sm.snapshot().status)
        sent.clear()

        assertTrue(sm.requestCreateTab())
        assertTrue(sm.requestSplitPane(aliveId, splitVertical = true))
        assertFalse(sm.requestCloseExitedPane(aliveId))
        assertTrue(sm.requestCloseExitedPane(exitedId))

        assertEquals(3, sent.size)
        val f0 = WireFrameCodec.decode(sent[0].copyOfRange(1, sent[0].size)).getOrThrow() as RemoteWireFrame.PaneManage
        val f1 = WireFrameCodec.decode(sent[1].copyOfRange(1, sent[1].size)).getOrThrow() as RemoteWireFrame.PaneManage
        val f2 = WireFrameCodec.decode(sent[2].copyOfRange(1, sent[2].size)).getOrThrow() as RemoteWireFrame.PaneManage
        assertEquals(WireFrameCodec.PANE_MANAGE_OP_CREATE_TAB, f0.op)
        assertEquals(WireFrameCodec.PANE_MANAGE_OP_SPLIT_PANE, f1.op)
        assertEquals(aliveId, f1.targetPaneId)
        assertTrue(f1.splitVertical)
        assertEquals(WireFrameCodec.PANE_MANAGE_OP_CLOSE_EXITED, f2.op)
        assertEquals(exitedId, f2.targetPaneId)
    }
}
