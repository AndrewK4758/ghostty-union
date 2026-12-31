package com.ghosttyunion.android.network

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import com.ghosttyunion.android.crypto.PairingUriValidator
import okhttp3.ConnectionSpec
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.net.URI
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicReference

class OkHttpRelayTransport(
    private val allowLoopbackWs: Boolean = false
) : RelayTransportFactory {

    private val client: OkHttpClient = OkHttpClient.Builder()
        .connectionSpecs(
            if (allowLoopbackWs) {
                listOf(ConnectionSpec.MODERN_TLS, ConnectionSpec.CLEARTEXT)
            } else {
                listOf(ConnectionSpec.MODERN_TLS)
            }
        )
        .connectTimeout(15, TimeUnit.SECONDS)
        .readTimeout(0, TimeUnit.MILLISECONDS)
        .pingInterval(25, TimeUnit.SECONDS)
        .retryOnConnectionFailure(false)
        .build()

    override fun connect(
        params: RelayConnectParams,
        listener: RelaySocketListener
    ): RelaySocketHandle {
        val wsUrl = buildRelayWebSocketUrl(
            relayUrl = params.relayUrl,
            roomId = params.roomId,
            role = params.role,
            allowLoopbackWs = allowLoopbackWs
        )

        val request = Request.Builder()
            .url(wsUrl)
            .header("Authorization", "Bearer ${params.admitHex64}")
            .header("X-Room-Token", params.roomToken)
            .build()

        // Pre-allocate handle backed by AtomicReference BEFORE newWebSocket() so fast
        // background callbacks can never race with handle initialization.
        val wsRef = AtomicReference<WebSocket?>(null)
        val handle = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray): Boolean =
                wsRef.get()?.send(bytes.toByteString()) ?: false

            override fun close(code: Int, reason: String) {
                wsRef.get()?.close(code, reason)
            }
        }

        val ws = client.newWebSocket(
            request,
            object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    wsRef.compareAndSet(null, webSocket)
                    listener.onOpen(handle)
                }

                override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                    wsRef.compareAndSet(null, webSocket)
                    listener.onBinaryMessage(handle, bytes.toByteArray())
                }

                override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                    wsRef.compareAndSet(null, webSocket)
                    webSocket.close(code, reason)
                }

                override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                    wsRef.compareAndSet(null, webSocket)
                    listener.onClosed(handle, code, reason)
                }

                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    wsRef.compareAndSet(null, webSocket)
                    listener.onFailure(handle, response?.code, t.javaClass.simpleName)
                }
            }
        )
        wsRef.compareAndSet(null, ws)
        return handle
    }

    companion object {
        // Matches daemon WsClientCodec path normalization: appends /v1/relay only when path is empty or "/".
        fun buildRelayWebSocketUrl(
            relayUrl: String,
            roomId: String,
            role: String,
            allowLoopbackWs: Boolean = false
        ): String {
            val baseUrl = PairingUriValidator.validateRelayUrl(relayUrl, allowLoopbackWs).getOrThrow()
            val parsed = URI(baseUrl)
            val rawPath = parsed.rawPath.orEmpty().trimEnd('/')
            val endpointBase = if (rawPath.isEmpty()) "$baseUrl/v1/relay" else baseUrl
            return "$endpointBase?room=$roomId&role=$role"
        }
    }
}

internal class NetworkValidationTracker {
    private var activeHandle: Long = -1L
    private var validatedHandle: Long = -1L

    @Synchronized
    fun onAvailable(handle: Long) {
        if (activeHandle != handle) {
            activeHandle = handle
            if (validatedHandle != handle) validatedHandle = -1L
        }
    }

    /** Returns true only on a false->true validation transition for [handle]. */
    @Synchronized
    fun onCapabilitiesChanged(handle: Long, validated: Boolean): Boolean {
        if (validated) {
            activeHandle = handle
            if (validatedHandle == handle) return false
            validatedHandle = handle
            return true
        }
        if (validatedHandle == handle) validatedHandle = -1L
        return false
    }

    /** Returns replacement handle, 0L when offline, or null when a stale network was lost. */
    @Synchronized
    fun onLost(handle: Long, replacementHandle: Long?): Long? {
        if (validatedHandle == handle) validatedHandle = -1L
        if (activeHandle != -1L && handle != activeHandle) return null
        return if (replacementHandle != null && replacementHandle != handle) {
            activeHandle = replacementHandle
            if (validatedHandle != replacementHandle) validatedHandle = -1L
            replacementHandle
        } else {
            activeHandle = -1L
            0L
        }
    }
}

class AndroidNetworkAndScreenMonitor(
    private val context: Context,
    private val onNetworkChanged: (Long) -> Unit,
    private val onScreenOff: () -> Unit,
    private val onScreenOn: () -> Unit,
    private val onNetworkValidated: (Long) -> Unit = {}
) {
    private val connectivity =
        context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
    private var registered = false
    private val validationTracker = NetworkValidationTracker()

    private val networkCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            val h = network.networkHandle
            validationTracker.onAvailable(h)
            onNetworkChanged(h)
        }

        override fun onCapabilitiesChanged(network: Network, caps: NetworkCapabilities) {
            val validated = caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) &&
                caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)
            val h = network.networkHandle
            if (validationTracker.onCapabilitiesChanged(h, validated)) {
                onNetworkValidated(h)
            }
        }

        override fun onLost(network: Network) {
            val next = validationTracker.onLost(
                network.networkHandle,
                connectivity.activeNetwork?.networkHandle
            )
            if (next != null) onNetworkChanged(next)
        }
    }

    private val screenReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context?, intent: Intent?) {
            when (intent?.action) {
                Intent.ACTION_SCREEN_OFF -> onScreenOff()
                Intent.ACTION_USER_PRESENT, Intent.ACTION_SCREEN_ON -> onScreenOn()
            }
        }
    }

    fun start() {
        if (registered) return
        registered = true
        connectivity.registerDefaultNetworkCallback(networkCallback)
        val filter = IntentFilter().apply {
            addAction(Intent.ACTION_SCREEN_OFF)
            addAction(Intent.ACTION_USER_PRESENT)
            addAction(Intent.ACTION_SCREEN_ON)
        }
        context.registerReceiver(screenReceiver, filter)
    }

    fun stop() {
        if (!registered) return
        registered = false
        try { connectivity.unregisterNetworkCallback(networkCallback) } catch (_: Exception) {}
        try { context.unregisterReceiver(screenReceiver) } catch (_: Exception) {}
    }
}
