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
import com.ghosttyunion.android.notifications.AlertChannel
import com.ghosttyunion.android.notifications.PaneNotificationPolicy
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.UiPrefStore
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PaneNotificationPolicyTest {
    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"

    private fun samplePane(
        id: String,
        prompt: PromptState = PromptState.WAITING_FOR_INPUT,
        alive: Boolean = true,
        title: String = "cargo"
    ) = PaneSummary(
        paneId = id,
        title = title,
        cwd = "/work/app",
        cols = 80,
        rows = 24,
        promptState = prompt,
        leaseHolder = LeaseHolder.DESKTOP,
        leaseEpoch = 1L,
        alive = alive,
        tabId = "tab-0",
        tabTitle = "Main",
        tabIndex = 0u,
        foregroundProcess = "bash"
    )

    @Test
    fun wireFrameCodecRoundTripsPaneNotificationAndRejectsInvalidFields() {
        assertTrue(WireFrameCodec.isRemoteWireFrameType(0x11))
        val frame = RemoteWireFrame.PaneNotification(
            paneId = pane1,
            kind = RemoteWireFrame.PaneNotificationKind.COMMAND_FINISHED,
            hasExitCode = true,
            exitCode = -7,
            title = "Command failed",
            body = "pytest -q",
            eventId = 99L
        )
        val encoded = WireFrameCodec.encode(frame).getOrThrow()
        val decoded = WireFrameCodec.decode(encoded).getOrThrow()
        assertEquals(frame, decoded)

        // Reject invalid UUID, oversized title, and control chars.
        assertTrue(WireFrameCodec.encode(frame.copy(paneId = "bad")).isFailure)
        assertTrue(WireFrameCodec.encode(frame.copy(title = "x".repeat(129))).isFailure)
        assertTrue(WireFrameCodec.encode(frame.copy(body = "bad\nline")).isFailure)
    }

    @Test
    fun policyHandlesChannelsSuppressionDedupAndWorkspaceFallback() {
        val policy = PaneNotificationPolicy()
        val panes = listOf(samplePane(pane1), samplePane(pane2, title = "vim"))
        val settings = NotificationSettings()

        val finished = RemoteWireFrame.PaneNotification(
            paneId = pane1,
            kind = RemoteWireFrame.PaneNotificationKind.COMMAND_FINISHED,
            hasExitCode = true,
            exitCode = 2,
            title = "Command failed",
            body = "make",
            eventId = 10L
        )
        // Suppressed while active pane is visible in foreground.
        assertNull(
            policy.evaluateDaemonNotification(
                finished, "Arch", panes, activePaneId = pane1,
                isAppInForeground = true, settings = settings, nowMs = 1_000L
            )
        )
        // Duplicate eventId is dropped even after going to background.
        assertNull(
            policy.evaluateDaemonNotification(
                finished, "Arch", panes, activePaneId = pane1,
                isAppInForeground = false, settings = settings, nowMs = 1_500L
            )
        )
        // New eventId for background pane notifies with exit code and pane label.
        val alert = policy.evaluateDaemonNotification(
            finished.copy(eventId = 11L), "Arch", panes, activePaneId = pane2,
            isAppInForeground = true, settings = settings, nowMs = 2_000L
        )
        assertNotNull(alert)
        assertEquals(AlertChannel.ACTION_FINISHED, alert!!.channel)
        assertTrue(alert.title.contains("exit 2"))
        assertTrue(alert.body.contains("Arch"))

        // Needs-attention toggle gates BELL/OSC alerts cleanly.
        val attention = finished.copy(
            kind = RemoteWireFrame.PaneNotificationKind.NEEDS_ATTENTION,
            hasExitCode = false,
            exitCode = 0,
            title = "Pane needs attention",
            body = "Terminal bell",
            eventId = 12L
        )
        assertNull(
            policy.evaluateDaemonNotification(
                attention, "Arch", panes, activePaneId = null,
                isAppInForeground = false,
                settings = settings.copy(notifyNeedsAttention = false),
                nowMs = 2_500L
            )
        )

        // Legacy WorkspaceState fallback suppressed within 3s of daemon notification for pane1,
        // then fires after cooldown elapses.
        val prev = listOf(samplePane(pane1, prompt = PromptState.RUNNING))
        val next = listOf(samplePane(pane1, prompt = PromptState.WAITING_FOR_INPUT))
        assertTrue(
            policy.evaluateWorkspaceTransitions(
                prev, next, "Arch", activePaneId = null,
                isAppInForeground = false, settings = settings, nowMs = 4_000L
            ).isEmpty()
        )
        val fallbackAlerts = policy.evaluateWorkspaceTransitions(
            prev, next, "Arch", activePaneId = null,
            isAppInForeground = false, settings = settings, nowMs = 7_000L
        )
        assertEquals(1, fallbackAlerts.size)
        assertEquals("Action finished", fallbackAlerts[0].title)
    }

    @Test
    fun notificationSettingsPersistAndControlPauseOnScreenOff() {
        val map = HashMap<String, Any>()
        val prefs = MobileUiPreferences(object : UiPrefStore {
            override fun getBoolean(key: String, defaultValue: Boolean) = (map[key] as? Boolean) ?: defaultValue
            override fun putBoolean(key: String, value: Boolean) { map[key] = value }
            override fun getInt(key: String, defaultValue: Int) = (map[key] as? Int) ?: defaultValue
            override fun putInt(key: String, value: Int) { map[key] = value }
            override fun getFloat(key: String, defaultValue: Float) = (map[key] as? Float) ?: defaultValue
            override fun putFloat(key: String, value: Float) { map[key] = value }
        })
        assertEquals(NotificationSettings(), prefs.notificationSettings())
        prefs.setKeepAlertsOnScreenOff(true)
        prefs.setNotifyActionFinished(false)
        assertEquals(
            NotificationSettings(
                notificationsEnabled = true,
                notifyActionFinished = false,
                notifyNeedsAttention = true,
                keepAlertsOnScreenOff = true
            ),
            prefs.notificationSettings()
        )

        var keepAwake = true
        val sm = SessionStateMachine(
            transportFactory = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener) =
                    object : RelaySocketHandle {
                        override fun sendBinary(bytes: ByteArray) = true
                        override fun close(code: Int, reason: String) {}
                    }
            },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(c: String, h: String) = object : NativeNoiseBridge {
                    override fun startXX(): ByteArray = byteArrayOf(1)
                    override fun startIK(): ByteArray = byteArrayOf(2)
                    override fun handleOuterMessage(outer: ByteArray): NoiseStepResult? = null
                    override fun encryptInnerFrame(inner: ByteArray): ByteArray? = inner
                    override fun close() {}
                }
            },
            terminalSink = object : TerminalSessionSink {
                override fun decompressDelta(payload: ByteArray, codec: Int) = payload
                override fun beginSnapshot(p: String, s: Long, f: Int, c: Int, v: String) = true
                override fun feedSnapshotChunk(p: String, s: Long, idx: Int, d: ByteArray) = true
                override fun finishSnapshot(p: String, s: Long, sha: ByteArray, sz: Long) = ByteArray(0)
                override fun applyDelta(plainVtBytes: ByteArray) = true
                override fun applyBinarySnapshot(snapshotBytes: ByteArray) = true
                override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int) = true
                override fun resize(cols: Int, rows: Int) = true
                override fun encodePaste(text: String, allowUnsafe: Boolean) = text.toByteArray()
                override fun currentRenderFrame() = TerminalRenderFrame.EMPTY
            },
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
            },
            pauseOnScreenOff = { !keepAwake }
        )
        sm.connect(
            PairedHostProfile(
                hostId = "h1",
                hostName = "Arch",
                relayUrl = "wss://relay.example.com",
                admitHex64 = "0".repeat(64),
                hostStaticPubB64Url = "A".repeat(43),
                roomSecretB64Url = "B".repeat(43),
                clientPrivateKeyB64Url = "C".repeat(43),
                clientPublicKeyB64Url = "D".repeat(43),
                pairedAtUtcSec = 100L
            )
        )
        sm.onScreenOff()
        assertEquals(ConnectionStatus.CONNECTING, sm.snapshot().status)
        keepAwake = false
        sm.onScreenOff()
        assertEquals(ConnectionStatus.PAUSED_SCREEN_OFF, sm.snapshot().status)
    }
}
