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
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import java.util.Base64
import java.util.zip.Deflater
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FileTransferSessionTest {
    private val paneId = "11111111-2222-4333-8444-555555555555"
    private val transferId = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"

    private class FakeSocket : RelaySocketHandle {
        val sent = mutableListOf<ByteArray>()
        override fun sendBinary(bytes: ByteArray): Boolean {
            sent.add(bytes.copyOf())
            return true
        }
        override fun close(code: Int, reason: String) {}
    }

    private class FakeTransport(val socket: FakeSocket) : RelayTransportFactory {
        var listener: RelaySocketListener? = null
        override fun connect(params: RelayConnectParams, listener: RelaySocketListener): RelaySocketHandle {
            this.listener = listener
            return socket
        }
    }

    private class PassthroughNoise : NativeNoiseBridge {
        var completed = false
        override fun startXX(): ByteArray = byteArrayOf(0x01)
        override fun startIK(): ByteArray = byteArrayOf(0x02)
        override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult {
            val done = !completed
            completed = true
            return NoiseStepResult(null, outerBytes, done, false, true)
        }
        override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray = innerBytes.copyOf()
        override fun close() {}
    }

    private class FakeSink : TerminalSessionSink {
        override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray = payload
        override fun beginSnapshot(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String) = true
        override fun feedSnapshotChunk(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray) = true
        override fun finishSnapshot(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long): ByteArray? = null
        override fun applyDelta(plainVtBytes: ByteArray) = true
        override fun applyBinarySnapshot(snapshotBytes: ByteArray) = true
        override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int) = true
        override fun resize(cols: Int, rows: Int) = true
        override fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray? = null
        override fun currentRenderFrame(): TerminalRenderFrame = TerminalRenderFrame.EMPTY
    }

    private fun b64url32(fill: Byte): String =
        Base64.getUrlEncoder().withoutPadding().encodeToString(ByteArray(32) { fill })

    private fun zlibCompress(raw: ByteArray): ByteArray {
        val deflater = Deflater()
        deflater.setInput(raw)
        deflater.finish()
        val out = ByteArrayOutputStream()
        val buf = ByteArray(1024)
        while (!deflater.finished()) {
            val n = deflater.deflate(buf)
            if (n > 0) out.write(buf, 0, n)
        }
        deflater.end()
        return out.toByteArray()
    }

    private fun encodeFileOffer(
        id: String,
        reqId: Long,
        filename: String,
        mime: String,
        size: Long,
        codec: Int,
        sha256: ByteArray
    ): ByteArray {
        val body = ByteArrayOutputStream()
        fun u16(v: Int) { body.write((v ushr 8) and 0xFF); body.write(v and 0xFF) }
        fun u64(v: Long) { for (s in 56 downTo 0 step 8) body.write(((v ushr s) and 0xFFL).toInt()) }
        fun str16(s: String) { val b = s.toByteArray(Charsets.UTF_8); u16(b.size); body.write(b) }
        str16(id); u64(reqId); str16(filename); str16(mime); u64(size); body.write(codec); body.write(sha256)
        val payload = body.toByteArray()
        return ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
            .put(WireFrameCodec.TYPE_FILE_OFFER.toByte())
            .putInt(payload.size)
            .put(payload)
            .array()
    }

    private fun encodeFileChunk(id: String, idx: Int, isLast: Boolean, data: ByteArray): ByteArray {
        val body = ByteArrayOutputStream()
        val idBytes = id.toByteArray(Charsets.UTF_8)
        body.write((idBytes.size ushr 8) and 0xFF); body.write(idBytes.size and 0xFF); body.write(idBytes)
        for (s in 24 downTo 0 step 8) body.write((idx ushr s) and 0xFF)
        body.write(if (isLast) 1 else 0)
        for (s in 24 downTo 0 step 8) body.write((data.size ushr s) and 0xFF)
        body.write(data)
        val payload = body.toByteArray()
        return ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
            .put(WireFrameCodec.TYPE_FILE_CHUNK.toByte())
            .putInt(payload.size)
            .put(payload)
            .array()
    }

    @Test
    fun receivesMultiChunkZlibFileVerifiesShaAndClearsOnDisconnect() {
        var wiped = false
        val sm2Sock = FakeSocket()
        val sm2Transport = FakeTransport(sm2Sock)
        val sm2Received = mutableListOf<Triple<String, String, ByteArray>>()
        val sm2 = SessionStateMachine(
            transportFactory = sm2Transport,
            noiseFactory = object : NoiseBridgeFactory {
                override fun create(clientPrivateKeyB64: String, expectedHostPubB64: String): NativeNoiseBridge =
                    PassthroughNoise()
            },
            terminalSink = FakeSink(),
            callbacks = object : SessionCallbacks {
                override fun onUiChanged(snapshot: SessionUiSnapshot) {}
                override fun onPaired(profile: PairedHostProfile) {}
                override fun onObservabilityEvent(event: ObservabilityEvent) {}
                override fun onFileReceived(filename: String, mimeType: String, bytes: ByteArray) {
                    sm2Received.add(Triple(filename, mimeType, bytes))
                }
                override fun onClearSharedFiles() { wiped = true }
            },
            clockUtcSec = { 3300L }
        )
        val profile = PairedHostProfile(
            hostId = "h1", hostName = "Desk", relayUrl = "wss://relay.example.com",
            admitHex64 = "a".repeat(64), hostStaticPubB64Url = b64url32(1), roomSecretB64Url = b64url32(2),
            clientPrivateKeyB64Url = b64url32(3), clientPublicKeyB64Url = b64url32(4), pairedAtUtcSec = 3300L
        )
        sm2.connect(profile)
        sm2Transport.listener!!.onOpen(sm2Sock)
        val pane = PaneSummary(paneId, "sh", "/tmp", 80, 24, PromptState.WAITING_FOR_INPUT, LeaseHolder.DESKTOP, 1L, true)
        sm2Transport.listener!!.onBinaryMessage(sm2Sock, WireFrameCodec.encodeWorkspaceState(listOf(pane)).getOrThrow())
        sm2Sock.sent.clear()

        assertTrue(sm2.requestOpenFile("/tmp/report.html"))
        val req = WireFrameCodec.decode(sm2Sock.sent.last()).getOrThrow() as RemoteWireFrame.FileOpenRequest
        assertEquals(paneId, req.paneId)
        assertEquals("/tmp/report.html", req.path)
        assertEquals(1L, req.requestId)

        val html = ("<html><body>" + "hello-world-".repeat(200) + "</body></html>").toByteArray(Charsets.UTF_8)
        val sha = MessageDigest.getInstance("SHA-256").digest(html)
        val compressed = zlibCompress(html)
        val split = compressed.size / 2
        val c0 = compressed.copyOfRange(0, split)
        val c1 = compressed.copyOfRange(split, compressed.size)

        sm2Transport.listener!!.onBinaryMessage(
            sm2Sock,
            encodeFileOffer(transferId, 1L, "report.html", "text/html", html.size.toLong(), WireFrameCodec.CODEC_ZLIB, sha)
        )
        val acceptAck = WireFrameCodec.decode(sm2Sock.sent.last()).getOrThrow() as RemoteWireFrame.FileAck
        assertEquals(RemoteWireFrame.FileAckStatus.ACCEPT, acceptAck.status)

        sm2Transport.listener!!.onBinaryMessage(sm2Sock, encodeFileChunk(transferId, 0, false, c0))
        val chunkAck = WireFrameCodec.decode(sm2Sock.sent.last()).getOrThrow() as RemoteWireFrame.FileAck
        assertEquals(RemoteWireFrame.FileAckStatus.CHUNK_ACK, chunkAck.status)
        assertEquals(1, chunkAck.nextChunkIndex)

        sm2Transport.listener!!.onBinaryMessage(sm2Sock, encodeFileChunk(transferId, 1, true, c1))
        val doneAck = WireFrameCodec.decode(sm2Sock.sent.last()).getOrThrow() as RemoteWireFrame.FileAck
        assertEquals(RemoteWireFrame.FileAckStatus.COMPLETED, doneAck.status)
        assertEquals(1, sm2Received.size)
        assertEquals("report.html", sm2Received[0].first)
        assertEquals("text/html", sm2Received[0].second)
        assertArrayEquals(html, sm2Received[0].third)
        assertNull(sm2.snapshot().fileTransferStatus)

        // Corrupt checksum must reject and NOT deliver bytes.
        val badSha = sha.copyOf().also { it[0] = (it[0].toInt() xor 0xFF).toByte() }
        sm2Transport.listener!!.onBinaryMessage(
            sm2Sock,
            encodeFileOffer(transferId, 2L, "bad.html", "text/html", html.size.toLong(), WireFrameCodec.CODEC_RAW, badSha)
        )
        sm2Transport.listener!!.onBinaryMessage(sm2Sock, encodeFileChunk(transferId, 0, true, html))
        val rejectAck = WireFrameCodec.decode(sm2Sock.sent.last()).getOrThrow() as RemoteWireFrame.FileAck
        assertEquals(RemoteWireFrame.FileAckStatus.REJECTED, rejectAck.status)
        assertEquals("checksum_mismatch", rejectAck.reason)
        assertEquals(1, sm2Received.size)
        assertNotNull(sm2.snapshot().fileTransferStatus?.error)

        sm2.disconnect()
        assertTrue(wiped)
        assertNull(sm2.snapshot().fileTransferStatus)
        sm2.close()
    }
}
