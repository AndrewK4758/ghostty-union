package com.ghosttyunion.android.di

import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Log
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.nativebridge.NativeBridge
import com.ghosttyunion.android.nativebridge.NativeNoiseBridge
import com.ghosttyunion.android.nativebridge.NativeTerminalSessionSink
import com.ghosttyunion.android.network.AndroidNetworkAndScreenMonitor
import com.ghosttyunion.android.network.DirectNoiseTcpTransport
import com.ghosttyunion.android.network.FallbackRelayTransport
import com.ghosttyunion.android.network.NoiseBridgeFactory
import com.ghosttyunion.android.network.OkHttpRelayTransport
import com.ghosttyunion.android.notifications.AndroidPaneNotifier
import com.ghosttyunion.android.storage.AndroidKeystoreCryptoEngine
import com.ghosttyunion.android.storage.AndroidSharedFileStore
import com.ghosttyunion.android.storage.DeviceKeystoreStore
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.viewmodel.SessionViewModel
import java.io.File

/**
 * Manual DI composition root for Android runtime dependencies.
 * Keeps Context, Keystore, Handler, JNI loading, and Log wiring out of MainActivity and SessionViewModel.
 */
class AppContainer(context: Context) {
    private val appContext = context.applicationContext
    private val mainHandler = Handler(Looper.getMainLooper())

    fun sessionViewModelFactory(): ViewModelProvider.Factory =
        object : ViewModelProvider.Factory {
            @Suppress("UNCHECKED_CAST")
            override fun <T : ViewModel> create(modelClass: Class<T>): T {
                require(modelClass.isAssignableFrom(SessionViewModel::class.java)) {
                    "Unsupported ViewModel class: ${modelClass.name}"
                }
                return createSessionViewModel() as T
            }
        }

    private fun createSessionViewModel(): SessionViewModel {
        val logEvent: (ObservabilityEvent) -> Unit = { event ->
            // Structured zero-secret event hook; intentionally omits any key or token material.
            Log.i("GhosttyUnion", "${event.seamType}:${event.eventName}:${event.detail}")
        }

        val uiPrefs = MobileUiPreferences(appContext)
        val paneNotifier = AndroidPaneNotifier(appContext)
        val sharedFileStore = AndroidSharedFileStore(
            context = appContext,
            runOnMain = { runnable -> mainHandler.post(runnable) },
            onOpenFailed = {
                logEvent(
                    ObservabilityEvent(
                        ObservabilitySeamType.BOUNDARY_FAULT,
                        "handoff.file.open_failed",
                        "no_viewer"
                    )
                )
            }
        )

        NativeBridge.ensureLoaded()
        val terminalBridge = requireNotNull(NativeBridge.openTerminal(80, 24)) {
            "Failed to initialize native terminal bridge"
        }
        val snapshotAssembler = NativeBridge.openSnapshotAssembler()
        val fileReceiver = NativeBridge.openFileReceiver()
        val terminalSink = NativeTerminalSessionSink(
            terminalBridge = terminalBridge,
            snapshotAssembler = snapshotAssembler
        )

        val hostStore = DeviceKeystoreStore(
            storeFile = File(appContext.filesDir, "paired_hosts.enc"),
            crypto = AndroidKeystoreCryptoEngine(),
            onEvent = logEvent
        )

        val noiseFactory = object : NoiseBridgeFactory {
            override fun create(
                clientPrivateKeyB64: String,
                expectedHostPubB64: String
            ): NativeNoiseBridge? =
                NativeBridge.openNoiseSession(clientPrivateKeyB64, expectedHostPubB64)
        }

        return SessionViewModel(
            hostStore = hostStore,
            uiPrefs = uiPrefs,
            terminalSink = terminalSink,
            scrollDeltaFn = terminalSink::scrollDelta,
            noiseFactory = noiseFactory,
            transportFactoryBuilder = { onTransportSelected ->
                FallbackRelayTransport(
                    directTransport = DirectNoiseTcpTransport(),
                    relayTransport = OkHttpRelayTransport(allowLoopbackWs = false),
                    onTransportSelected = onTransportSelected
                )
            },
            paneNotifier = paneNotifier,
            sharedFileStore = sharedFileStore,
            generateKeypair = NativeBridge::nativeGenerateKeypair,
            fileReceiver = fileReceiver,
            onObservabilityEvent = logEvent,
            requiresNotificationPermissionPrompt = { Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU },
            attachNetworkMonitor = { sessionMachine ->
                val monitor = AndroidNetworkAndScreenMonitor(
                    context = appContext,
                    onNetworkChanged = { handle -> sessionMachine.onNetworkChanged(handle) },
                    onScreenOff = { sessionMachine.onScreenOff() },
                    onScreenOn = { sessionMachine.onScreenOn() },
                    onNetworkValidated = { handle -> sessionMachine.onNetworkValidated(handle) }
                )
                monitor.start()
                AutoCloseable { monitor.stop() }
            },
            onCloseNativeResources = {
                fileReceiver.close()
                terminalSink.close()
            }
        )
    }
}
