package com.ghosttyunion.android

import com.ghosttyunion.android.model.ActiveTransportMode
import com.ghosttyunion.android.network.DirectNoiseTcpTransport
import com.ghosttyunion.android.network.FallbackRelayTransport
import com.ghosttyunion.android.network.RelayConnectParams
import com.ghosttyunion.android.network.RelaySocketHandle
import com.ghosttyunion.android.network.RelaySocketListener
import com.ghosttyunion.android.network.RelayTransportFactory
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.DataInputStream
import java.io.DataOutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

class FallbackRelayTransportTest {

    private fun sampleParams(directEndpoint: String, isPairing: Boolean = false) = RelayConnectParams(
        relayUrl = "wss://relay.example.com",
        roomId = "a".repeat(32),
        roomToken = "b".repeat(64),
        admitHex64 = "c".repeat(64),
        directEndpoint = directEndpoint,
        isPairing = isPairing
    )

    @Test
    fun pairingSkipsDirectAndFailureFallsBackToRelay() {
        val directCalled = AtomicBoolean(false)
        val relayCalled = AtomicBoolean(false)
        val selected = ArrayList<ActiveTransportMode>()

        val failingDirect = object : RelayTransportFactory {
            override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
                directCalled.set(true)
                val h = object : RelaySocketHandle {
                    override fun sendBinary(bytes: ByteArray) = false
                    override fun close(code: Int, reason: String) {}
                }
                listener.onFailure(h, null, "ConnectRefused")
                return h
            }
        }
        val relayHandle = object : RelaySocketHandle {
            override fun sendBinary(bytes: ByteArray) = true
            override fun close(code: Int, reason: String) {}
        }
        val okRelay = object : RelayTransportFactory {
            override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
                relayCalled.set(true)
                listener.onOpen(relayHandle)
                return relayHandle
            }
        }

        val fallback = FallbackRelayTransport(failingDirect, okRelay, onTransportSelected = { selected.add(it) })
        val openCount = CountDownLatch(1)
        val listener = object : RelaySocketListener {
            override fun onOpen(socket: RelaySocketHandle) { openCount.countDown() }
            override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {}
            override fun onClosed(socket: RelaySocketHandle, code: Int, reason: String) {}
            override fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String) {}
        }

        // Pairing always goes straight to relay.
        fallback.connect(sampleParams("127.0.0.1:9999", isPairing = true), listener)
        assertEquals(false, directCalled.get())
        assertTrue(relayCalled.get())
        assertEquals(listOf(ActiveTransportMode.RELAY), selected)

        // Direct failure before first binary frame transparently falls back to relay.
        relayCalled.set(false)
        selected.clear()
        fallback.connect(sampleParams("127.0.0.1:9999", isPairing = false), listener)
        assertTrue(directCalled.get())
        assertTrue(relayCalled.get())
        assertTrue(openCount.await(2, TimeUnit.SECONDS))
        assertEquals(listOf(ActiveTransportMode.RELAY), selected)
    }

    @Test
    fun directNoiseTcpRoundTripsLengthPrefixedFrameOverLoopback() {
        ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")).use { server ->
            val echo = byteArrayOf(0x02, 0x11, 0x22, 0x33)
            val serverLatch = CountDownLatch(1)
            val serverRecv = AtomicReference<ByteArray?>()
            val t = Thread {
                server.accept().use { sock ->
                    val inp = DataInputStream(sock.getInputStream())
                    val out = DataOutputStream(sock.getOutputStream())
                    val len = inp.readInt()
                    val buf = ByteArray(len).also { inp.readFully(it) }
                    serverRecv.set(buf)
                    out.writeInt(echo.size)
                    out.write(echo)
                    out.flush()
                    serverLatch.countDown()
                }
            }
            t.start()

            val selected = AtomicReference<ActiveTransportMode?>(null)
            val received = AtomicReference<ByteArray?>()
            val done = CountDownLatch(1)
            val relayNeverUsed = object : RelayTransportFactory {
                override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
                    throw AssertionError("relay must not be used when direct succeeds")
                }
            }
            val transport = FallbackRelayTransport(
                DirectNoiseTcpTransport(connectTimeoutMs = 1500),
                relayNeverUsed,
                handshakeTimeoutMs = 2000,
                onTransportSelected = { selected.set(it) }
            )
            val sentPayload = byteArrayOf(0x02, 0x44, 0x55)
            val handle = transport.connect(
                sampleParams("127.0.0.1:${server.localPort}"),
                object : RelaySocketListener {
                    override fun onOpen(socket: RelaySocketHandle) {
                        socket.sendBinary(sentPayload)
                    }
                    override fun onBinaryMessage(socket: RelaySocketHandle, bytes: ByteArray) {
                        received.set(bytes)
                        done.countDown()
                    }
                    override fun onClosed(socket: RelaySocketHandle, code: Int, reason: String) {}
                    override fun onFailure(socket: RelaySocketHandle, httpStatus: Int?, message: String) {}
                }
            )
            assertTrue(serverLatch.await(3, TimeUnit.SECONDS))
            assertTrue(done.await(3, TimeUnit.SECONDS))
            assertArrayEquals(sentPayload, serverRecv.get())
            assertArrayEquals(echo, received.get())
            assertEquals(ActiveTransportMode.DIRECT, selected.get())
            handle.close()
            t.join(2000)
        }
    }
}
