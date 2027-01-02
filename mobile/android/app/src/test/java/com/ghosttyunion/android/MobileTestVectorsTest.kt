package com.ghosttyunion.android

import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.WireFrameCodec
import java.io.File
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class MobileTestVectorsTest {
    private class JsonParser(private val src: String) {
        private var pos = 0

        fun parse(): Any? {
            skipWs()
            return parseValue()
        }

        private fun skipWs() {
            while (pos < src.length && src[pos].isWhitespace()) pos++
        }

        private fun parseValue(): Any? {
            skipWs()
            return when (src[pos]) {
                '{' -> parseObject()
                '[' -> parseArray()
                '"' -> parseString()
                't' -> { pos += 4; true }
                'f' -> { pos += 5; false }
                'n' -> { pos += 4; null }
                else -> parseNumber()
            }
        }

        private fun parseString(): String {
            pos++ // '"'
            val sb = StringBuilder()
            while (pos < src.length) {
                val c = src[pos++]
                if (c == '"') break
                if (c == '\\') {
                    val esc = src[pos++]
                    sb.append(
                        when (esc) {
                            '"' -> '"'
                            '\\' -> '\\'
                            '/' -> '/'
                            'n' -> '\n'
                            'r' -> '\r'
                            't' -> '\t'
                            else -> esc
                        }
                    )
                } else {
                    sb.append(c)
                }
            }
            return sb.toString()
        }

        private fun parseNumber(): Long {
            val start = pos
            while (pos < src.length && src[pos].isDigit()) pos++
            return src.substring(start, pos).toLong()
        }

        private fun parseArray(): List<Any?> {
            pos++ // '['
            val list = mutableListOf<Any?>()
            skipWs()
            if (src[pos] == ']') {
                pos++
                return list
            }
            while (pos < src.length) {
                list.add(parseValue())
                skipWs()
                val c = src[pos++]
                if (c == ']') break
            }
            return list
        }

        private fun parseObject(): Map<String, Any?> {
            pos++ // '{'
            val map = linkedMapOf<String, Any?>()
            skipWs()
            if (src[pos] == '}') {
                pos++
                return map
            }
            while (pos < src.length) {
                skipWs()
                val key = parseString()
                skipWs()
                pos++ // ':'
                map[key] = parseValue()
                skipWs()
                val c = src[pos++]
                if (c == '}') break
            }
            return map
        }
    }

    private fun vectorsDir(): File {
        val candidates = listOf(
            File("../../test-vectors"),
            File("../test-vectors"),
            File("mobile/test-vectors")
        )
        return candidates.firstOrNull { File(it, "pairing_uri_vectors.json").isFile }
            ?: error("Could not locate mobile/test-vectors from cwd=${File(".").absolutePath}")
    }

    @Suppress("UNCHECKED_CAST")
    private fun loadObject(name: String): Map<String, Any?> {
        val text = File(vectorsDir(), name).readText(Charsets.UTF_8)
        return JsonParser(text).parse() as Map<String, Any?>
    }

    private fun hexToBytes(hex: String): ByteArray {
        if (hex.isEmpty()) return ByteArray(0)
        val out = ByteArray(hex.length / 2)
        for (i in out.indices) {
            out[i] = hex.substring(i * 2, i * 2 + 2).toInt(16).toByte()
        }
        return out
    }

    @Test
    @Suppress("UNCHECKED_CAST")
    fun pairingUriVectorsMatchSharedSpec() {
        val doc = loadObject("pairing_uri_vectors.json")

        for (raw in doc["valid"] as List<Map<String, Any?>>) {
            val name = raw["name"] as String
            val uri = raw["uri"] as String
            val allowLb = raw["allow_loopback_ws"] as Boolean
            val res = PairingUriValidator.parsePairingUri(uri, allowLoopbackWs = allowLb)
            assertTrue("Expected valid pairing vector '$name' to parse: $res", res.isSuccess)
            val parsed = res.getOrThrow()
            assertEquals(name, raw["relay_url"] as String, parsed.relayUrl)
            assertEquals(name, raw["admit_hex64"] as String, parsed.admitHex64)
            assertEquals(name, raw["host_pub_b64url"] as String, parsed.hostStaticPubB64Url)
            assertEquals(name, raw["room_secret_b64url"] as String, parsed.roomSecretB64Url)
            assertEquals(name, raw["host_name"] as String, parsed.hostName)
            assertEquals(name, raw["direct_endpoint"] as String, parsed.directEndpoint)

            val epoch = raw["epoch"] as Long
            val room = RoomDerivation.deriveRoom(parsed.roomSecretBytes, epoch)
            assertEquals(name, raw["expected_room_id"] as String, room.roomId)
            assertEquals(name, raw["expected_room_token"] as String, room.roomToken)
            parsed.wipeSecrets()
        }

        for (raw in doc["invalid"] as List<Map<String, Any?>>) {
            val name = raw["name"] as String
            val uri = raw["uri"] as String
            val allowLb = raw["allow_loopback_ws"] as Boolean
            assertTrue(
                "Expected invalid pairing vector '$name' to be rejected",
                PairingUriValidator.parsePairingUri(uri, allowLoopbackWs = allowLb).isFailure
            )
        }

        val eps = doc["direct_endpoints"] as Map<String, List<String>>
        for (ep in eps["valid"]!!) {
            assertTrue("Expected valid direct endpoint '$ep'", PairingUriValidator.validateDirectEndpoint(ep).isSuccess)
        }
        for (ep in eps["invalid"]!!) {
            assertTrue("Expected invalid direct endpoint '$ep'", PairingUriValidator.validateDirectEndpoint(ep).isFailure)
        }
    }

    @Test
    @Suppress("UNCHECKED_CAST")
    fun wireFrameVectorsMatchSharedSpec() {
        val doc = loadObject("wire_frame_vectors.json")

        for (raw in doc["valid"] as List<Map<String, Any?>>) {
            val name = raw["name"] as String
            val bytes = hexToBytes(raw["hex"] as String)
            val expectedType = (raw["frame_type"] as Long).toInt()
            assertEquals(name, expectedType, bytes[0].toInt() and 0xFF)

            val decodedRes = WireFrameCodec.decode(bytes)
            assertTrue("Expected valid frame vector '$name' to decode: $decodedRes", decodedRes.isSuccess)
            val decoded = decodedRes.getOrThrow()

            val reencoded: ByteArray? = when (decoded) {
                is RemoteWireFrame.WorkspaceState -> WireFrameCodec.encodeWorkspaceState(decoded.panes).getOrThrow()
                is RemoteWireFrame.PaneAttach,
                is RemoteWireFrame.PaneInput,
                is RemoteWireFrame.LeaseAcquire,
                is RemoteWireFrame.LeaseRelease,
                is RemoteWireFrame.Ping,
                is RemoteWireFrame.Pong,
                is RemoteWireFrame.PaneManage,
                is RemoteWireFrame.PaneNotification,
                is RemoteWireFrame.FileOpenRequest,
                is RemoteWireFrame.FileAck -> WireFrameCodec.encode(decoded).getOrThrow()
                else -> null
            }
            if (reencoded != null) {
                assertArrayEquals("Round-trip mismatch for '$name'", bytes, reencoded)
            }
        }

        for (raw in doc["invalid_frames"] as List<Map<String, Any?>>) {
            val name = raw["name"] as String
            val bytes = hexToBytes(raw["hex"] as String)
            assertTrue(
                "Expected invalid frame vector '$name' to fail decode",
                WireFrameCodec.decode(bytes).isFailure
            )
        }
    }
}
