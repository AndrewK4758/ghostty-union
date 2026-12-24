package com.ghosttyunion.android.network

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.net.ConnectivityManager
import android.net.Network
import com.ghosttyunion.android.crypto.PairingUriValidator
import okhttp3.ConnectionSpec
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.util.concurrent.TimeUnit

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
        val baseUrl = PairingUriValidator.validateRelayUrl(params.relayUrl, allowLoopbackWs)
            .getOrThrow()
        val wsUrl = "$baseUrl/v1/relay?room=${params.roomId}&role=${params.role}"

        val request = Request.Builder()
            .url(wsUrl)
            .header("Authorization", "Bearer ${params.admitHex64}")
            .header("X-Room-Token", params.roomToken)
            .build()

        lateinit var handle: RelaySocketHandle
        val ws = client.newWebSocket(
            request,
            object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) {
                    listener.onOpen(handle)
                }

                override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                    listener.onBinaryMessage(handle, bytes.toByteArray())
                }

                override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                    webSocket.close(code, reason)
                }

                override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
                    listener.onClosed(handle, code, reason)
                }

                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                    listener.onFailure(handle, response?.code, t.javaClass.simpleName)
                }
            }
        )
        handle = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray): Boolean = ws.send(bytes.toByteString())
            override fun close(code: Int, reason: String) {
                ws.close(code, reason)
            }
        }
        return handle
    }
}

class AndroidNetworkAndScreenMonitor(
    private val context: Context,
    private val onNetworkChanged: (Long) -> Unit,
    private val onScreenOff: () -> Unit,
    private val onScreenOn: () -> Unit
) {
    private val connectivity =
        context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
    private var registered = false

    private val networkCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) {
            onNetworkChanged(network.networkHandle)
        }

        override fun onLost(network: Network) {
            onNetworkChanged(0L)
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
