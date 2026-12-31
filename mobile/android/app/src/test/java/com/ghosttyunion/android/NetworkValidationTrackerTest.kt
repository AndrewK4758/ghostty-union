package com.ghosttyunion.android

import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NoiseStepResult
import com.ghosttyunion.android.network.Cancellable
import com.ghosttyunion.android.network.NetworkValidationTracker
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.ReconnectScheduler
import com.ghosttyunion.android.network.RelayConnectParams
import com.ghosttyunion.android.network.RelaySocketHandle
import com.ghosttyunion.android.network.RelaySocketListener
import com.ghosttyunion.android.network.RelayTransportFactory
import com.ghosttyunion.android.network.SessionCallbacks
import com.ghosttyunion.android.network.SessionStateMachine
import com.ghosttyunion.android.network.SessionUiSnapshot
import com.ghosttyunion.android.network.TerminalSessionSink
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64

class NetworkValidationTrackerTest {

    private fun profile() = PairedHostProfile(
        "host-val", "archlaptop", "wss://relay.example.com/v1/relay", "a".repeat(64),
        Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 41 }),
        Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 42 }),
        Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 43 }),
        Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { 44 }),
        33000L
    )

    private class FakeSocket(val listener: RelaySocketListener) : RelaySocketHandle {
        var closed = false
        override fun sendBinary(bytes: ByteArray) = !closed
        override fun close(code: Int, reason: String) { closed = true }
    }

    private class FakeNoise : NativeNoiseBridge {
        override fun startXX() = byteArrayOf(0x01)
        override fun startIK() = byteArrayOf(0x02)
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult? = null
        override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray? = null
        override fun close() {}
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
    fun trackerDeduplicatesRepeatedValidatedCallbacksAndFiltersStaleLoss() {
        val tracker = NetworkValidationTracker()
        tracker.onAvailable(100L)
        assertTrue(tracker.onCapabilitiesChanged(100L, validated = true))
        // Repeated link-speed/RSSI updates on the same validated network must not re-fire.
        assertFalse(tracker.onCapabilitiesChanged(100L, validated = true))
        assertFalse(tracker.onCapabilitiesChanged(100L, validated = true))

        // Losing validation then regaining it emits a fresh transition.
        assertFalse(tracker.onCapabilitiesChanged(100L, validated = false))
        assertTrue(tracker.onCapabilitiesChanged(100L, validated = true))

        // Switching to a new network emits once on the new handle.
        tracker.onAvailable(200L)
        assertTrue(tracker.onCapabilitiesChanged(200L, validated = true))
        assertFalse(tracker.onCapabilitiesChanged(200L, validated = true))

        // Stale loss for 100L is ignored; active loss for 200L reports offline (0L).
        assertNull(tracker.onLost(100L, replacementHandle = 200L))
        assertEquals(0L, tracker.onLost(200L, replacementHandle = null))
    }

    @Test
    fun duplicateValidationDoesNotKillFreshPreOpenDialOnSameNetwork() {
        val sockets = ArrayList<FakeSocket>()
        val clock = longArrayOf(33000L)
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener) =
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
            clockUtcSec = { clock[0] },
            reconnectScheduler = ReconnectScheduler { _, _ -> Cancellable {} }
        )

        sm.connect(profile())
        assertEquals(1, sockets.size)
        // First validation transitions -1L -> 42L and redials once.
        sm.onNetworkValidated(42L)
        assertTrue(sockets[0].closed)
        assertEquals(2, sockets.size)

        // Duplicate validation on the same handle < 5s later must NOT churn the fresh dial.
        clock[0] = 33002L
        sm.onNetworkValidated(42L)
        assertFalse(sockets[1].closed)
        assertEquals(2, sockets.size)

        // After >= 5s stuck pre-open, validation recovers by redialing.
        clock[0] = 33006L
        sm.onNetworkValidated(42L)
        assertTrue(sockets[1].closed)
        assertEquals(3, sockets.size)

        // Validation on a brand-new network handle immediately switches even at t+0.
        sm.onNetworkValidated(99L)
        assertTrue(sockets[2].closed)
        assertEquals(4, sockets.size)
        assertEquals(ConnectionStatus.ROAMING, sm.snapshot().status)
    }
}
