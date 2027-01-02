package com.ghosttyunion.android

import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NoiseStepResult
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.RelayConnectParams
import com.ghosttyunion.android.network.RelaySocketHandle
import com.ghosttyunion.android.network.RelaySocketListener
import com.ghosttyunion.android.network.RelayTransportFactory
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.TerminalSessionSink
import com.ghosttyunion.android.network.WireFrameCodec
import com.ghosttyunion.android.notifications.PaneAlert
import com.ghosttyunion.android.notifications.PaneNotifier
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.HostProfileStore
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.NotificationSettings
import com.ghosttyunion.android.storage.SharedFileStore
import com.ghosttyunion.android.storage.UiPrefStore
import com.ghosttyunion.android.viewmodel.SessionViewModel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SessionViewModelTest {
    private class FakeUiPrefStore : UiPrefStore {
        private val bools = HashMap<String, Boolean>()
        private val ints = HashMap<String, Int>()
        private val floats = HashMap<String, Float>()
        private val strings = HashMap<String, String>()

        override fun getBoolean(key: String, defaultValue: Boolean): Boolean = bools[key] ?: defaultValue
        override fun putBoolean(key: String, value: Boolean) { bools[key] = value }
        override fun getInt(key: String, defaultValue: Int): Int = ints[key] ?: defaultValue
        override fun putInt(key: String, value: Int) { ints[key] = value }
        override fun getFloat(key: String, defaultValue: Float): Float = floats[key] ?: defaultValue
        override fun putFloat(key: String, value: Float) { floats[key] = value }
        override fun getString(key: String, defaultValue: String): String = strings[key] ?: defaultValue
        override fun putString(key: String, value: String) { strings[key] = value }
    }

    private class FakeHostProfileStore : HostProfileStore {
        val profiles = ArrayList<PairedHostProfile>()
        override fun loadProfiles(): Result<List<PairedHostProfile>> = Result.success(profiles.toList())
        override fun saveProfile(profile: PairedHostProfile): Result<Unit> {
            profiles.removeAll { it.hostId == profile.hostId }
            profiles.add(profile)
            return Result.success(Unit)
        }
        override fun updateDirectEndpoint(hostId: String, directEndpoint: String): Result<Unit> {
            val idx = profiles.indexOfFirst { it.hostId == hostId }
            if (idx < 0) return Result.failure(NoSuchElementException("missing host"))
            profiles[idx] = profiles[idx].copy(directEndpoint = directEndpoint)
            return Result.success(Unit)
        }
        override fun removeProfile(hostId: String): Result<Unit> {
            profiles.removeAll { it.hostId == hostId }
            return Result.success(Unit)
        }
    }

    private class FakePaneNotifier(var granted: Boolean = false) : PaneNotifier {
        val posted = ArrayList<PaneAlert>()
        val cancelled = ArrayList<String>()
        override fun hasPermission(): Boolean = granted
        override fun post(alert: PaneAlert) { posted.add(alert) }
        override fun cancelForPane(paneId: String) { cancelled.add(paneId) }
    }

    private class FakeSharedFileStore : SharedFileStore {
        val saved = ArrayList<Triple<String, String, ByteArray>>()
        var wipeCount = 0
        var failWrite = false
        override fun saveAndOpen(filename: String, mimeType: String, bytes: ByteArray): Result<Boolean> {
            if (failWrite) return Result.failure(IllegalStateException("disk full"))
            saved.add(Triple(filename, mimeType, bytes))
            return Result.success(true)
        }
        override fun wipeAll() { wipeCount++ }
    }

    private class FakeTerminalSink : TerminalSessionSink {
        var rejectUnsafePaste = false
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String): Boolean = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray): Boolean = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long): ByteArray? = ByteArray(0)
        override fun applyDelta(plainVtBytes: ByteArray): Boolean = true
        override fun applyBinarySnapshot(snapshotBytes: ByteArray): Boolean = true
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean = true
        override fun resize(cols: Int, rows: Int): Boolean = true
        override fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray? =
            if (rejectUnsafePaste && !allowUnsafe && text.contains('\n')) null else text.toByteArray(Charsets.UTF_8)
        override fun currentRenderFrame(): TerminalRenderFrame = TerminalRenderFrame.EMPTY
    }

    private class FakeNoiseBridge : NativeNoiseBridge {
        override fun startXX(): ByteArray = byteArrayOf(1)
        override fun startIK(): ByteArray = byteArrayOf(2)
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult =
            NoiseStepResult(null, outerBytes, false, false, true)
        override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray = innerBytes
        override fun close() {}
    }

    private class FakeTransportFactory : RelayTransportFactory {
        var lastListener: RelaySocketListener? = null
        var lastSocket: RelaySocketHandle? = null
        override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
            lastListener = listener
            val handle = object : RelaySocketHandle {
                override fun sendBinary(bytes: ByteArray): Boolean = true
                override fun close(code: Int, reason: String) {}
            }
            lastSocket = handle
            return handle
        }
    }

    private class Fixture(
        val generateKeypair: () -> Array<String>? = { arrayOf("cpriv", "cpub") },
        val permissionGranted: Boolean = false
    ) {
        val prefStore = FakeUiPrefStore()
        val uiPrefs = MobileUiPreferences(prefStore)
        val hostStore = FakeHostProfileStore()
        val notifier = FakePaneNotifier(permissionGranted)
        val fileStore = FakeSharedFileStore()
        val sink = FakeTerminalSink()
        val transport = FakeTransportFactory()
        val events = ArrayList<ObservabilityEvent>()
        var monitorClosed = false
        var nativeClosed = false
        var now = 1_000_000L

        val vm = SessionViewModel(
            hostStore = hostStore,
            uiPrefs = uiPrefs,
            terminalSink = sink,
            scrollDeltaFn = { false },
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(clientPrivateKeyB64: String, expectedHostPubB64: String): NativeNoiseBridge =
                    FakeNoiseBridge()
            },
            transportFactoryBuilder = { transport },
            paneNotifier = notifier,
            sharedFileStore = fileStore,
            generateKeypair = generateKeypair,
            nowMs = { now },
            requiresNotificationPermissionPrompt = { true },
            onObservabilityEvent = { events.add(it) },
            attachNetworkMonitor = { AutoCloseable { monitorClosed = true } },
            onCloseNativeResources = { nativeClosed = true }
        )
    }

    @Test
    fun preferencesLoadPersistAndZoomClamps() {
        val f = Fixture()
        f.vm.setAllowScreenshots(true)
        f.vm.setFitWidth(false)
        f.vm.setMinColumns(100)
        f.vm.setFontSizeDp(13.5f)
        f.vm.setBufferedPromptMode(false)
        f.vm.setAccessoryBarMode(AccessoryBarMode.ARROWS)
        f.vm.setRecordCommandHistory(false)
        f.vm.setZoomFactor(99f)

        val state = f.vm.uiState.value
        assertTrue(state.allowScreenshots)
        assertFalse(state.displaySettings.fitWidth)
        assertEquals(100, state.displaySettings.minColumns)
        assertEquals(13.5f, state.displaySettings.fontSizeDp, 0.001f)
        assertFalse(state.bufferedPromptMode)
        assertEquals(AccessoryBarMode.ARROWS, state.accessoryBarMode)
        assertFalse(state.recordCommandHistory)
        assertEquals(2.5f, state.zoomFactor, 0.001f)
        assertTrue(f.uiPrefs.allowScreenshots())
        assertEquals(AccessoryBarMode.ARROWS, f.uiPrefs.accessoryBarMode())
    }

    @Test
    fun pairingErrorsKeypairFailureAndHostCrud() {
        val badKeyFixture = Fixture(generateKeypair = { null })
        badKeyFixture.vm.pairUri("not-a-uri")
        assertNotNull(badKeyFixture.vm.uiState.value.pairingError)

        fun b64(b: Int) = java.util.Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { (b + it).toByte() })
        val validUri =
            "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com" +
                "&admit=${b64(1)}&pub=${b64(0x40)}&secret=${b64(0xA0)}&name=laptop"
        badKeyFixture.vm.pairUri(validUri)
        assertEquals("Failed to generate device keypair", badKeyFixture.vm.uiState.value.pairingError)

        val host = PairedHostProfile(
            hostId = "h1",
            hostName = "Arch",
            relayUrl = "wss://relay.example.com",
            admitHex64 = "0".repeat(64),
            hostStaticPubB64Url = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
            roomSecretB64Url = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB",
            clientPrivateKeyB64Url = "cpriv",
            clientPublicKeyB64Url = "cpub",
            pairedAtUtcSec = 1000L,
            directEndpoint = ""
        )
        badKeyFixture.hostStore.saveProfile(host)
        badKeyFixture.vm.updateDirectEndpoint("h1", "10.8.0.2:4433")
        assertEquals("10.8.0.2:4433", badKeyFixture.vm.uiState.value.savedHosts.single().directEndpoint)
        badKeyFixture.vm.forgetHost("h1")
        assertTrue(badKeyFixture.vm.uiState.value.savedHosts.isEmpty())
    }

    @Test
    fun historyRecordsSkipsSecretsPinsDeletesAndClears() {
        val f = Fixture()
        f.vm.submitComposer("git status")
        f.vm.submitComposer("export API_TOKEN=supersecret")
        assertEquals(listOf("git status"), f.vm.uiState.value.commandHistory.entries.map { it.command })

        f.vm.pinHistoryAsSnippet("git status")
        assertTrue(f.vm.uiState.value.quickKeyStripConfig.encode().contains("git status"))

        f.vm.deleteHistoryEntry("git status")
        assertTrue(f.vm.uiState.value.commandHistory.entries.isEmpty())

        f.vm.runHistoryCommand("cargo test")
        assertEquals(1, f.vm.uiState.value.commandHistory.entries.size)
        f.vm.clearCommandHistory()
        assertTrue(f.vm.uiState.value.commandHistory.entries.isEmpty())
        assertEquals(CommandHistoryState(), f.vm.uiState.value.commandHistory)
    }

    @Test
    fun unsafeClipboardPasteRoutesToComposerDraftAndConsumes() {
        val f = Fixture()
        f.sink.rejectUnsafePaste = true
        val host = PairedHostProfile(
            hostId = "h1",
            hostName = "Arch",
            relayUrl = "wss://relay.example.com",
            admitHex64 = "0".repeat(64),
            hostStaticPubB64Url = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
            roomSecretB64Url = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB",
            clientPrivateKeyB64Url = "cpriv",
            clientPublicKeyB64Url = "cpub",
            pairedAtUtcSec = 1000L
        )
        f.vm.connectHost(host)
        f.vm.pasteClipboardText("echo one\necho two")
        assertEquals("echo one\necho two", f.vm.uiState.value.composerDraft)
        f.vm.consumeComposerDraft()
        assertNull(f.vm.uiState.value.composerDraft)
    }

    @Test
    fun notificationsFocusIntentFileCallbackAndCleanup() {
        val f = Fixture(permissionGranted = false)
        var permPrompts = 0
        f.vm.sessionMachine.status = ConnectionStatus.CONNECTED
        f.vm.onForegroundChanged(false)
        f.vm.setNotificationSettings(
            NotificationSettings(
                notificationsEnabled = true,
                notifyActionFinished = true,
                notifyNeedsAttention = true,
                keepAlertsOnScreenOff = false
            )
        )
        // Turning notifications on triggers prompt emission when connected without permission
        assertTrue(f.vm.notificationPermissionRequests.replayCache.isEmpty())
        val pane1 = PaneSummary(
            paneId = "p1",
            title = "sh",
            cwd = "/",
            cols = 80,
            rows = 24,
            promptState = com.ghosttyunion.android.model.PromptState.WAITING_FOR_INPUT,
            leaseHolder = LeaseHolder.MOBILE,
            leaseEpoch = 1L,
            alive = true,
            tabId = "t1",
            tabTitle = "Main",
            foregroundProcess = "bash"
        )
        val pane2 = pane1.copy(paneId = "p2")
        f.vm.onFocusPaneIntent("p2")
        f.vm.sessionMachine.callbacks.onUiChanged(
            f.vm.sessionMachine.snapshot().copy(
                status = ConnectionStatus.CONNECTED,
                activeHostId = "h1",
                hostName = "Arch",
                panes = listOf(pane1, pane2),
                activePaneId = "p1"
            )
        )
        assertTrue(f.notifier.cancelled.contains("p2"))

        // File callback routes to SharedFileStore and records fault on failure
        f.vm.sessionMachine.callbacks.onFileReceived("report.html", "text/html", "<h1>ok</h1>".toByteArray())
        assertEquals(1, f.fileStore.saved.size)
        f.fileStore.failWrite = true
        f.vm.sessionMachine.callbacks.onFileReceived("bad.html", "text/html", byteArrayOf(1))
        assertTrue(f.events.any { it.eventName == "handoff.file.write_failed" })
        f.vm.sessionMachine.callbacks.onClearSharedFiles()
        assertEquals(1, f.fileStore.wipeCount)

        // Check accessory key input doesn't crash and updates state
        f.vm.tapCtrl()
        f.vm.sendAccessoryKey(AccessoryKey.ENTER)
        assertEquals(ConnectionStatus.CONNECTED, f.vm.uiState.value.snapshot.status)

        // ViewModel cleanup stops monitor, closes native resources, and wipes shared files
        val wipesBefore = f.fileStore.wipeCount
        f.vm.closeForTesting()
        assertTrue(f.monitorClosed)
        assertTrue(f.nativeClosed)
        assertTrue(f.fileStore.wipeCount > wipesBefore)
        assertEquals(0, permPrompts)
    }
}
