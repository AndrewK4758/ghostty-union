package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.ActiveTransportMode
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

/**
 * Attempts a direct LAN / WireGuard Noise_IK TCP connection when configured
 * (and never during initial pairing). If direct fails, closes before receiving
 * the first binary reply, or times out during handshake, transparently switches
 * the returned handle to the Cloud Run WebSocket relay.
 */
class FallbackRelayTransport(
    private val directTransport: RelayTransportFactory,
    private val relayTransport: RelayTransportFactory,
    private val handshakeTimeoutMs: Long = DEFAULT_HANDSHAKE_TIMEOUT_MS,
    private val onTransportSelected: (ActiveTransportMode) -> Unit = {},
    private val scheduler: ScheduledExecutorService = defaultScheduler
) : RelayTransportFactory {

    override fun connect(
        params: RelayConnectParams,
        listener: RelaySocketListener
    ): RelaySocketHandle {
        if (params.isPairing || params.directEndpoint.isBlank()) {
            onTransportSelected(ActiveTransportMode.RELAY)
            return relayTransport.connect(params, listener)
        }

        val closed = AtomicBoolean(false)
        val fellBack = AtomicBoolean(false)
        val directLocked = AtomicBoolean(false)
        val activeSocket = AtomicReference<RelaySocketHandle?>(null)
        val bufferedMsg1 = AtomicReference<ByteArray?>(null)
        val relayOpenSeen = AtomicBoolean(false)
        val timeoutTask = AtomicReference<ScheduledFuture<*>?>(null)

        lateinit var proxyHandle: RelaySocketHandle

        fun cancelTimeout() {
            timeoutTask.getAndSet(null)?.cancel(false)
        }

        fun switchToRelay() {
            if (closed.get() || directLocked.get() || !fellBack.compareAndSet(false, true)) return
            cancelTimeout()
            try { activeSocket.get()?.close(1000, "fallback_to_relay") } catch (_: Exception) {}
            onTransportSelected(ActiveTransportMode.RELAY)
            val relaySock = relayTransport.connect(
                params,
                object : RelaySocketListener {
                    override fun onOpen(socket: RelaySocketHandle) {
                        if (closed.get()) return
                        activeSocket.set(socket)
                        relayOpenSeen.set(true)
                        // Re-emit onOpen so SessionStateMachine starts a fresh Noise_IK msg1 on relay.
                        listener.onOpen(proxyHandle)
                    }

                    override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {
                        if (closed.get()) return
                        listener.onBinaryMessage(proxyHandle, bytes)
                    }

                    override fun onClosed(socket: RelaySocketHandle, code: Int, reason: String) {
                        if (closed.get()) return
                        listener.onClosed(proxyHandle, code, reason)
                    }

                    override fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String) {
                        if (closed.get()) return
                        listener.onFailure(proxyHandle, httpStatus, message)
                    }
                }
            )
            if (!closed.get()) {
                activeSocket.set(relaySock)
            } else {
                try { relaySock.close() } catch (_: Exception) {}
            }
        }

        proxyHandle = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray): Boolean {
                if (closed.get()) return false
                if (!fellBack.get() && !directLocked.get()) {
                    bufferedMsg1.set(bytes)
                }
                return activeSocket.get()?.sendBinary(bytes) ?: false
            }

            override fun close(code: Int, reason: String) {
                if (closed.compareAndSet(false, true)) {
                    cancelTimeout()
                    try { activeSocket.get()?.close(code, reason) } catch (_: Exception) {}
                }
            }
        }

        timeoutTask.set(
            scheduler.schedule({ switchToRelay() }, handshakeTimeoutMs, TimeUnit.MILLISECONDS)
        )

        val directSock = directTransport.connect(
            params,
            object : RelaySocketListener {
                override fun onOpen(socket: RelaySocketHandle) {
                    if (closed.get() || fellBack.get()) return
                    activeSocket.set(socket)
                    listener.onOpen(proxyHandle)
                }

                override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {
                    if (closed.get() || fellBack.get()) return
                    if (directLocked.compareAndSet(false, true)) {
                        cancelTimeout()
                        bufferedMsg1.set(null)
                        onTransportSelected(ActiveTransportMode.DIRECT)
                    }
                    listener.onBinaryMessage(proxyHandle, bytes)
                }

                override fun onClosed(socket: RelaySocketHandle, code: Int, reason: String) {
                    if (closed.get() || fellBack.get()) return
                    if (!directLocked.get()) {
                        switchToRelay()
                    } else {
                        listener.onClosed(proxyHandle, code, reason)
                    }
                }

                override fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String) {
                    if (closed.get() || fellBack.get()) return
                    if (!directLocked.get()) {
                        switchToRelay()
                    } else {
                        listener.onFailure(proxyHandle, httpStatus, message)
                    }
                }
            }
        )
        if (!fellBack.get() && !closed.get()) {
            activeSocket.compareAndSet(null, directSock)
        } else {
            try { directSock.close() } catch (_: Exception) {}
        }
        return proxyHandle
    }

    companion object {
        const val DEFAULT_HANDSHAKE_TIMEOUT_MS = 2_500L
        private val defaultScheduler: ScheduledExecutorService =
            Executors.newSingleThreadScheduledExecutor { r ->
                Thread(r, "gu-direct-fallback").apply { isDaemon = true }
            }
    }
}
