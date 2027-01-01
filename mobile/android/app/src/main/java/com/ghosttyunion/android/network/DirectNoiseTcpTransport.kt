package com.ghosttyunion.android.network

import com.ghosttyunion.android.crypto.PairingUriValidator
import java.io.BufferedInputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

/**
 * Direct LAN / WireGuard TCP transport carrying length-prefixed Noise_IK envelopes
 * ([4-byte big-endian length][Noise outer envelope]). Uses zero cleartext HTTP.
 */
class DirectNoiseTcpTransport(
    private val connectTimeoutMs: Int = DEFAULT_CONNECT_TIMEOUT_MS
) : RelayTransportFactory {

    override fun connect(
        params: RelayConnectParams,
        listener: RelaySocketListener
    ): RelaySocketHandle {
        val parsed = parseHostPort(params.directEndpoint)
        val closed = AtomicBoolean(false)
        val socketRef = AtomicReference<Socket?>(null)
        val outRef = AtomicReference<DataOutputStream?>(null)
        val writeLock = Any()

        val handle = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray): Boolean {
                if (closed.get() || bytes.isEmpty() ||
                    bytes.size > SessionStateMachine.MAX_VALID_TRANSPORT_OUTER_BYTES
                ) {
                    return false
                }
                return synchronized(writeLock) {
                    val out = outRef.get() ?: return@synchronized false
                    try {
                        out.writeInt(bytes.size)
                        out.write(bytes)
                        out.flush()
                        true
                    } catch (_: Exception) {
                        false
                    }
                }
            }

            override fun close(code: Int, reason: String) {
                if (closed.compareAndSet(false, true)) {
                    try { socketRef.get()?.close() } catch (_: Exception) {}
                }
            }
        }

        if (parsed == null) {
            closed.set(true)
            ioPool.execute {
                listener.onFailure(handle, null, "InvalidDirectEndpoint")
            }
            return handle
        }

        val (host, port) = parsed
        val readerThread = Thread({
            var sock: Socket? = null
            try {
                sock = Socket()
                sock.tcpNoDelay = true
                sock.keepAlive = true
                sock.connect(InetSocketAddress(host, port), connectTimeoutMs)
                if (closed.get()) {
                    try { sock.close() } catch (_: Exception) {}
                    return@Thread
                }
                socketRef.set(sock)
                val out = DataOutputStream(sock.getOutputStream())
                outRef.set(out)
                val inp = DataInputStream(BufferedInputStream(sock.getInputStream()))
                listener.onOpen(handle)

                while (!closed.get()) {
                    val len = inp.readInt()
                    if (len <= 0 || len > SessionStateMachine.MAX_VALID_TRANSPORT_OUTER_BYTES) {
                        if (closed.compareAndSet(false, true)) {
                            listener.onFailure(handle, null, "DirectFrameSizeInvalid")
                        }
                        break
                    }
                    val buf = ByteArray(len)
                    inp.readFully(buf)
                    listener.onBinaryMessage(handle, buf)
                }
            } catch (_: EOFException) {
                if (closed.compareAndSet(false, true)) {
                    listener.onClosed(handle, 1000, "direct_eof")
                }
            } catch (e: Exception) {
                if (closed.compareAndSet(false, true)) {
                    listener.onFailure(handle, null, e.javaClass.simpleName)
                }
            } finally {
                outRef.set(null)
                try { sock?.close() } catch (_: Exception) {}
            }
        }, "gu-direct-tcp-$host:$port")
        readerThread.isDaemon = true
        readerThread.start()
        return handle
    }

    companion object {
        const val DEFAULT_CONNECT_TIMEOUT_MS = 1_500
        private val ioPool = Executors.newCachedThreadPool { r ->
            Thread(r, "gu-direct-io").apply { isDaemon = true }
        }

        internal fun parseHostPort(endpoint: String): Pair<String, Int>? {
            if (PairingUriValidator.validateDirectEndpoint(endpoint).isFailure) return null
            return if (endpoint.startsWith("[")) {
                val close = endpoint.indexOf(']')
                endpoint.substring(1, close) to endpoint.substring(close + 2).toInt()
            } else {
                val colon = endpoint.lastIndexOf(':')
                endpoint.substring(0, colon) to endpoint.substring(colon + 1).toInt()
            }
        }
    }
}
