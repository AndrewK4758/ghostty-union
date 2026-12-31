package com.ghosttyunion.android

import com.ghosttyunion.android.input.PromptInputController
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.input.TerminalKeyEncoder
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
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64

class PromptInputControllerTest {

    private val paneId = "11111111-2222-4333-8444-555555555555"

    private fun testProfile(): PairedHostProfile = PairedHostProfile(
        hostId = "host-prompt",
        hostName = "archlaptop",
        relayUrl = "wss://relay.example.com/v1/relay",
        admitHex64 = "f".repeat(64),
        hostStaticPubB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 31 }),
        roomSecretB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 32 }),
        clientPrivateKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 33 }),
        clientPublicKeyB64Url = Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 34 }),
        pairedAtUtcSec = 33000L
    )

    private class FakeSocket(val listener: RelaySocketListener) : RelaySocketHandle {
        val sent = ArrayList<ByteArray>()
        override fun sendBinary(bytes: ByteArray): Boolean = sent.add(bytes)
        override fun close(code: Int, reason: String) {}
        fun open() = listener.onOpen(this)
        fun inbound(bytes: ByteArray) = listener.onBinaryMessage(this, bytes)
        fun sentInputs(): List<RemoteWireFrame.PaneInput> = sent
            .filter { it.isNotEmpty() && (it[0].toInt() and 0xFF) == 0x03 }
            .mapNotNull { WireFrameCodec.decode(it.copyOfRange(1, it.size)).getOrNull() as? RemoteWireFrame.PaneInput }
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

    @Test
    fun draftChangesBufferNormallyWhenCtrlIsOff() {
        val c1 = PromptInputController.onDraftChanged("", "h", StickyCtrlState.OFF)
        assertEquals("h", c1.draft)
        assertNull(c1.immediateControlChar)

        val autocomplete = PromptInputController.onDraftChanged("hel", "hello world", StickyCtrlState.OFF)
        assertEquals("hello world", autocomplete.draft)
        assertNull(autocomplete.immediateControlChar)

        val multiline = PromptInputController.onDraftChanged("line 1", "line 1\nline 2", StickyCtrlState.OFF)
        assertEquals("line 1\nline 2", multiline.draft)
        assertNull(multiline.immediateControlChar)

        val cleared = PromptInputController.onDraftChanged("hello", "", StickyCtrlState.OFF)
        assertEquals("", cleared.draft)
        assertNull(cleared.immediateControlChar)
    }

    @Test
    fun stickyCtrlInterceptsSingleCharFromEmptyDraftWithoutPollutingDraft() {
        val encoder = TerminalKeyEncoder()
        assertEquals(StickyCtrlState.ARMED_ONCE, encoder.tapCtrl())

        val ctrlC = PromptInputController.onDraftChanged("", "c", encoder.ctrlState)
        assertEquals("", ctrlC.draft)
        assertEquals("c", ctrlC.immediateControlChar)
        assertArrayEquals(byteArrayOf(0x03), encoder.encodeTextInput(ctrlC.immediateControlChar!!))
        assertEquals(StickyCtrlState.OFF, encoder.ctrlState)

        assertEquals(StickyCtrlState.LOCKED, encoder.tapCtrl(doubleTap = true))
        val ctrlD = PromptInputController.onDraftChanged("", "d", encoder.ctrlState)
        assertEquals("", ctrlD.draft)
        assertEquals("d", ctrlD.immediateControlChar)
        assertArrayEquals(byteArrayOf(0x04), encoder.encodeTextInput(ctrlD.immediateControlChar!!))
        assertEquals(StickyCtrlState.LOCKED, encoder.ctrlState)

        // Multi-char paste or typing into a non-empty draft must buffer instead of intercepting.
        val pasted = PromptInputController.onDraftChanged("", "cmd", encoder.ctrlState)
        assertEquals("cmd", pasted.draft)
        assertNull(pasted.immediateControlChar)

        val appended = PromptInputController.onDraftChanged("a", "ab", encoder.ctrlState)
        assertEquals("ab", appended.draft)
        assertNull(appended.immediateControlChar)
    }

    @Test
    fun canSendAndUiCopyReflectModeLeaseAndPaneLifecycle() {
        assertFalse(PromptInputController.canSend("", paneAlive = true))
        assertFalse(PromptInputController.canSend("hi", paneAlive = false))
        assertTrue(PromptInputController.canSend("hi", paneAlive = true))

        assertEquals("Prompt", PromptInputController.modeChipLabel(true))
        assertEquals("Raw", PromptInputController.modeChipLabel(false))

        assertEquals("Pane exited (read-only)", PromptInputController.placeholder(true, false, false))
        assertEquals("Pane exited (read-only)", PromptInputController.placeholder(false, false, true))
        assertEquals("Prompt (tap Send to take control)...", PromptInputController.placeholder(true, true, true))
        assertEquals("Prompt (autocomplete, tap Send)...", PromptInputController.placeholder(true, true, false))
        assertEquals("Raw keys — tap Take Control or type...", PromptInputController.placeholder(false, true, true))
        assertEquals("Raw keys (sent immediately)...", PromptInputController.placeholder(false, true, false))
    }

    @Test
    fun submittingBufferedPromptSendsSinglePaneInputFrameInsteadOfPerChar() {
        lateinit var sock: FakeSocket
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener) =
                    FakeSocket(listener).also { sock = it }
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
            clockUtcSec = { 33000L }
        )
        sm.connect(testProfile())
        sock.open()
        sock.inbound(byteArrayOf(0x02))
        val ws = WireFrameCodec.encodeWorkspaceState(
            listOf(PaneSummary(paneId, "agy", "/proj", 80, 24, PromptState.WAITING_FOR_INPUT, LeaseHolder.MOBILE, 1L, true))
        ).getOrThrow()
        sock.inbound(byteArrayOf(0x03) + ws)

        val encoder = TerminalKeyEncoder()
        assertTrue(sm.sendUserInput(encoder.encodePromptComposerSubmit("check git status")))
        assertEquals(1, sock.sentInputs().size)
        assertEquals("check git status\r", String(sock.sentInputs()[0].data, Charsets.UTF_8))

        val multi = "line 1\u001B\u0000\nline 2 — café"
        assertTrue(sm.sendUserInput(encoder.encodePromptComposerSubmit(multi)))
        assertEquals(2, sock.sentInputs().size)
        assertEquals(
            "\u001B[200~line 1\nline 2 — café\u001B[201~\r",
            String(sock.sentInputs()[1].data, Charsets.UTF_8)
        )
    }
}
