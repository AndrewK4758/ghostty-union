package com.ghosttyunion.android

import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.network.OkHttpRelayTransport
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64

class PairingAndRoomTest {

    private fun b64UrlNoPad(bytes: ByteArray): String =
        Base64.getUrlEncoder().withoutPadding().encodeToString(bytes)

    private fun makeValidUri(
        relay: String = "wss%3A%2F%2Frelay.example.com",
        admitBytes: ByteArray = ByteArray(32) { (it + 1).toByte() },
        pubBytes: ByteArray = ByteArray(32) { (0x40 + it).toByte() },
        secretBytes: ByteArray = ByteArray(32) { (0xA0 + it).toByte() },
        name: String = "dev-workstation"
    ): String =
        "ghostty-union://pair/v1?relay=$relay" +
            "&admit=${b64UrlNoPad(admitBytes)}" +
            "&pub=${b64UrlNoPad(pubBytes)}" +
            "&secret=${b64UrlNoPad(secretBytes)}" +
            "&name=$name"

    @Test
    fun parsesValidPairingUriAndBridgesAdmitKeyToLowerHex64() {
        val admit = ByteArray(32) { (it + 1).toByte() }
        val parsed = PairingUriValidator.parsePairingUri(makeValidUri(admitBytes = admit)).getOrThrow()
        assertEquals("wss://relay.example.com", parsed.relayUrl)
        assertEquals("dev-workstation", parsed.hostName)
        assertEquals(64, parsed.admitHex64.length)
        assertTrue(PairingUriValidator.isLowerHex(parsed.admitHex64, 64))
        assertEquals(
            "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20",
            parsed.admitHex64
        )
        assertFalse(parsed.toString().contains(parsed.admitHex64))
        assertFalse(parsed.toString().contains(parsed.roomSecretB64Url))
        parsed.wipeSecrets()
        assertTrue(parsed.admitKeyBytes.all { it == 0.toByte() })
    }

    @Test
    fun rejectsMalformedOrInsecurePairingUrisFailClosed() {
        // Plaintext non-loopback ws:// rejected
        assertTrue(
            PairingUriValidator.parsePairingUri(
                makeValidUri(relay = "ws%3A%2F%2Frelay.example.com")
            ).isFailure
        )
        // Loopback ws:// rejected by default, allowed only for 127.0.0.1 / [::1] when explicitly enabled
        val loopbackUri = makeValidUri(relay = "ws%3A%2F%2F127.0.0.1%3A8080")
        assertTrue(PairingUriValidator.parsePairingUri(loopbackUri, allowLoopbackWs = false).isFailure)
        assertTrue(PairingUriValidator.parsePairingUri(loopbackUri, allowLoopbackWs = true).isSuccess)
        assertTrue(PairingUriValidator.validateRelayUrl("ws://[::1]:8080", allowLoopbackWs = true).isSuccess)
        assertTrue(PairingUriValidator.validateRelayUrl("ws://localhost:8080", allowLoopbackWs = true).isFailure)

        // Userinfo, query, fragment, non-ASCII, and invalid port in relay rejected
        assertTrue(PairingUriValidator.validateRelayUrl("wss://user@relay.example.com").isFailure)
        assertTrue(PairingUriValidator.validateRelayUrl("wss://relay.example.com?x=1").isFailure)
        assertTrue(PairingUriValidator.validateRelayUrl("wss://relay.example.com#frag").isFailure)
        assertTrue(PairingUriValidator.validateRelayUrl("wss://r\u00E9lay.example.com").isFailure)
        assertTrue(PairingUriValidator.validateRelayUrl("wss://relay.example.com:0").isFailure)
        assertTrue(PairingUriValidator.validateRelayUrl("wss://relay.example.com:99999").isFailure)

        // Padded base64url, unknown key, duplicate key, missing key, oversized/control host name
        assertTrue(PairingUriValidator.parsePairingUri(makeValidUri() + "&extra=1").isFailure)
        assertTrue(PairingUriValidator.parsePairingUri(makeValidUri() + "&name=dup").isFailure)
        assertTrue(
            PairingUriValidator.parsePairingUri(
                makeValidUri().replace("&name=dev-workstation", "")
            ).isFailure
        )
        assertTrue(
            PairingUriValidator.parsePairingUri(
                makeValidUri(name = "a".repeat(65))
            ).isFailure
        )
        assertTrue(
            PairingUriValidator.parsePairingUri(
                makeValidUri(name = "bad%0Aname")
            ).isFailure
        )
        assertTrue(PairingUriValidator.decodeBase64UrlNoPad32("A".repeat(43) + "=").isFailure)
        // Non-canonical trailing bits (last char 'B' = 0x01 has bit 0 set in trailing 2 bits)
        assertTrue(PairingUriValidator.decodeBase64UrlNoPad32("A".repeat(42) + "B").isFailure)

        // Optional &direct= endpoint validation (IPv4 + IPv6 valid, scheme/bad-port/dup rejected).
        val withDirect = PairingUriValidator.parsePairingUri(
            makeValidUri() + "&direct=192.168.50.10%3A39471"
        ).getOrThrow()
        assertEquals("192.168.50.10:39471", withDirect.directEndpoint)
        val withV6 = PairingUriValidator.parsePairingUri(
            makeValidUri() + "&direct=%5Bfd00%3A%3A1%5D%3A39471"
        ).getOrThrow()
        assertEquals("[fd00::1]:39471", withV6.directEndpoint)
        assertEquals("", PairingUriValidator.parsePairingUri(makeValidUri()).getOrThrow().directEndpoint)
        assertTrue(PairingUriValidator.validateDirectEndpoint("http://192.168.1.1:80").isFailure)
        assertTrue(PairingUriValidator.validateDirectEndpoint("192.168.1.1:0").isFailure)
        assertTrue(PairingUriValidator.validateDirectEndpoint("192.168.1.1:70000").isFailure)
        assertTrue(PairingUriValidator.validateDirectEndpoint("user@192.168.1.1:80").isFailure)
        assertTrue(PairingUriValidator.parsePairingUri(makeValidUri() + "&direct=bad:0").isFailure)
        assertTrue(
            PairingUriValidator.parsePairingUri(
                makeValidUri() + "&direct=10.0.0.1:1234&direct=10.0.0.2:1234"
            ).isFailure
        )
    }

    @Test
    fun derivesDriftFree3300sEpochsSkewCandidatesAndVerifiesRotatePrepare() {
        val secret = ByteArray(32) { (0x10 + it).toByte() }
        assertEquals(0L, RoomDerivation.roomEpochForUtc(0L))
        assertEquals(0L, RoomDerivation.roomEpochForUtc(3299L))
        assertEquals(1L, RoomDerivation.roomEpochForUtc(3300L))

        // Skew clamped at 0 without underflow
        assertEquals(listOf(0L, 1L), RoomDerivation.roomSkewEpochs(0L))
        assertEquals(listOf(50L, 49L, 51L), RoomDerivation.roomSkewEpochs(50L))

        // 60s pre-boundary rollover trigger across 20 consecutive epochs with zero drift
        for (ep in 100L until 120L) {
            val boundary = (ep + 1L) * 3300L
            assertFalse(RoomDerivation.shouldRotatePrepare(boundary - 61L, ep))
            assertTrue(RoomDerivation.shouldRotatePrepare(boundary - 60L, ep))
            assertTrue(RoomDerivation.shouldRotatePrepare(boundary, ep))
        }

        val r10 = RoomDerivation.deriveRoom(secret, 10L)
        val r11 = RoomDerivation.deriveRoom(secret, 11L)
        assertTrue(PairingUriValidator.isLowerHex(r10.roomId, 32))
        assertTrue(PairingUriValidator.isLowerHex(r10.roomToken, 64))
        assertNotEquals(r10.roomId, r11.roomId)
        assertNotEquals(r10.roomToken, r11.roomToken)
        assertFalse(r10.toString().contains(r10.roomToken))

        // Valid ROTATE_PREPARE verified in constant time
        assertTrue(
            RoomDerivation.verifyRotatePrepare(secret, 10L, 11L, r11.roomId, r11.roomToken)
        )
        // Wrong epoch or forged room/token rejected
        assertFalse(
            RoomDerivation.verifyRotatePrepare(secret, 10L, 12L, r11.roomId, r11.roomToken)
        )
        val forgedToken = (if (r11.roomToken[0] == 'a') 'b' else 'a') + r11.roomToken.substring(1)
        assertFalse(
            RoomDerivation.verifyRotatePrepare(secret, 10L, 11L, r11.roomId, forgedToken)
        )
    }

    @Test
    fun normalizesRelayWebSocketUrlPathWithoutDuplicatingV1Relay() {
        val roomId = "0123456789abcdef0123456789abcdef"
        assertEquals(
            "wss://relay.example.com/v1/relay?room=$roomId&role=client",
            OkHttpRelayTransport.buildRelayWebSocketUrl("wss://relay.example.com", roomId, "client")
        )
        assertEquals(
            "wss://relay.example.com/v1/relay?room=$roomId&role=client",
            OkHttpRelayTransport.buildRelayWebSocketUrl("wss://relay.example.com/", roomId, "client")
        )
        assertEquals(
            "wss://relay.example.com/v1/relay?room=$roomId&role=client",
            OkHttpRelayTransport.buildRelayWebSocketUrl("wss://relay.example.com/v1/relay", roomId, "client")
        )
        assertEquals(
            "wss://relay.example.com/v1/relay?room=$roomId&role=client",
            OkHttpRelayTransport.buildRelayWebSocketUrl("wss://relay.example.com/v1/relay/", roomId, "client")
        )
        assertEquals(
            "wss://relay.example.com:8443/custom/ws?room=$roomId&role=client",
            OkHttpRelayTransport.buildRelayWebSocketUrl("wss://relay.example.com:8443/custom/ws", roomId, "client")
        )
    }
}
