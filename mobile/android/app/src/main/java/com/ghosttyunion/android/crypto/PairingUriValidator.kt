package com.ghosttyunion.android.crypto

import java.net.URI
import java.net.URLDecoder
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

data class ParsedPairingUri(
    val relayUrl: String,
    val admitKeyBytes: ByteArray,
    val admitHex64: String,
    val hostStaticPubB64Url: String,
    val roomSecretB64Url: String,
    val roomSecretBytes: ByteArray,
    val hostName: String,
    val directEndpoint: String = ""
) {
    fun wipeSecrets() {
        admitKeyBytes.fill(0)
        roomSecretBytes.fill(0)
    }

    override fun toString(): String =
        "ParsedPairingUri(relayUrl=$relayUrl, hostName=$hostName, directEndpoint=$directEndpoint, secrets=<redacted>)"
}

data class DerivedRoom(
    val epoch: Long,
    val roomId: String,
    val roomToken: String
) {
    override fun toString(): String =
        "DerivedRoom(epoch=$epoch, roomId=$roomId, roomToken=<redacted>)"
}

object PairingUriValidator {
    const val PAIRING_URI_PREFIX = "ghostty-union://pair/v1?"
    const val MAX_HOST_NAME_BYTES = 64
    private const val B64URL_32_LEN = 43

    fun validateRelayUrl(relayUrl: String, allowLoopbackWs: Boolean = false): Result<String> {
        if (relayUrl.isEmpty() || relayUrl.length > 2048) {
            return Result.failure(IllegalArgumentException("invalid relay URL length"))
        }
        if (relayUrl.any { it.code < 0x20 || it.code >= 0x7F || it.isWhitespace() }) {
            return Result.failure(IllegalArgumentException("non-ASCII, control, or whitespace char in relay URL"))
        }
        if (relayUrl.contains('?') || relayUrl.contains('#') || relayUrl.contains('@')) {
            return Result.failure(IllegalArgumentException("query, fragment, or userinfo disallowed in relay URL"))
        }
        val uri = try {
            URI(relayUrl)
        } catch (_: Exception) {
            return Result.failure(IllegalArgumentException("malformed relay URL"))
        }
        val scheme = uri.scheme?.lowercase() ?: return Result.failure(IllegalArgumentException("missing scheme"))
        val host = uri.host?.lowercase() ?: return Result.failure(IllegalArgumentException("missing host"))
        if (uri.userInfo != null) {
            return Result.failure(IllegalArgumentException("userinfo disallowed"))
        }
        if (uri.port != -1 && uri.port !in 1..65535) {
            return Result.failure(IllegalArgumentException("invalid relay URL port"))
        }
        if (scheme == "wss") {
            return Result.success(relayUrl.trimEnd('/'))
        }
        if (scheme == "ws" && allowLoopbackWs && isLoopbackHost(host)) {
            return Result.success(relayUrl.trimEnd('/'))
        }
        return Result.failure(IllegalArgumentException("relay URL must use wss://"))
    }

    private fun isLoopbackHost(host: String): Boolean =
        host == "127.0.0.1" || host == "::1" || host == "[::1]" || host == "localhost"

    fun validateDirectEndpoint(endpoint: String): Result<String> {
        if (endpoint.isEmpty() || endpoint.length > 256) {
            return Result.failure(IllegalArgumentException("invalid direct endpoint length"))
        }
        for (ch in endpoint) {
            if (ch.code <= 0x20 || ch.code >= 0x7F || ch in charArrayOf('/', '?', '#', '@', '\\', '"', '<', '>')) {
                return Result.failure(IllegalArgumentException("forbidden char in direct endpoint"))
            }
        }
        val host: String
        val portStr: String
        if (endpoint.startsWith("[")) {
            val close = endpoint.indexOf(']')
            if (close <= 1 || close + 1 >= endpoint.length || endpoint[close + 1] != ':') {
                return Result.failure(IllegalArgumentException("malformed IPv6 direct endpoint"))
            }
            host = endpoint.substring(1, close)
            portStr = endpoint.substring(close + 2)
        } else {
            val colon = endpoint.lastIndexOf(':')
            if (colon <= 0) {
                return Result.failure(IllegalArgumentException("direct endpoint must be host:port"))
            }
            host = endpoint.substring(0, colon)
            if (host.contains(':') || host.contains('[') || host.contains(']')) {
                return Result.failure(IllegalArgumentException("malformed direct endpoint host"))
            }
            portStr = endpoint.substring(colon + 1)
        }
        if (host.isEmpty() || portStr.isEmpty() || portStr.length > 5 || !portStr.all { it in '0'..'9' }) {
            return Result.failure(IllegalArgumentException("invalid direct endpoint host or port"))
        }
        val port = portStr.toIntOrNull() ?: return Result.failure(IllegalArgumentException("invalid port"))
        if (port !in 1..65535) {
            return Result.failure(IllegalArgumentException("direct endpoint port out of range"))
        }
        return Result.success(endpoint)
    }

    fun parsePairingUri(rawUri: String, allowLoopbackWs: Boolean = false): Result<ParsedPairingUri> {
        val uri = rawUri.trim()
        if (!uri.startsWith(PAIRING_URI_PREFIX)) {
            return Result.failure(IllegalArgumentException("URI must begin with ghostty-union://pair/v1?"))
        }
        val query = uri.substring(PAIRING_URI_PREFIX.length)
        if (query.isEmpty() || query.contains('#')) {
            return Result.failure(IllegalArgumentException("empty query or fragment disallowed"))
        }

        val params = LinkedHashMap<String, String>()
        for (pair in query.split('&')) {
            val eq = pair.indexOf('=')
            if (eq <= 0 || eq == pair.lastIndex) {
                return Result.failure(IllegalArgumentException("malformed query parameter"))
            }
            val key = pair.substring(0, eq)
            if (key !in setOf("relay", "admit", "pub", "secret", "name", "direct")) {
                return Result.failure(IllegalArgumentException("unknown pairing URI parameter"))
            }
            if (params.containsKey(key)) {
                return Result.failure(IllegalArgumentException("duplicate pairing URI parameter"))
            }
            val decoded = try {
                decodeQueryValueStrict(pair.substring(eq + 1))
            } catch (_: Exception) {
                return Result.failure(IllegalArgumentException("invalid percent encoding"))
            }
            params[key] = decoded
        }

        val requiredKeys = setOf("relay", "admit", "pub", "secret", "name")
        if (!params.keys.containsAll(requiredKeys)) {
            return Result.failure(IllegalArgumentException("missing required pairing URI parameter"))
        }
        val directEndpoint = params["direct"]?.let { rawDirect ->
            validateDirectEndpoint(rawDirect).getOrElse { return Result.failure(it) }
        }.orEmpty()

        val relayUrl = validateRelayUrl(params.getValue("relay"), allowLoopbackWs).getOrElse {
            return Result.failure(it)
        }
        val admitBytes = decodeBase64UrlNoPad32(params.getValue("admit")).getOrElse {
            return Result.failure(IllegalArgumentException("invalid admit key"))
        }
        val pubB64 = params.getValue("pub")
        decodeBase64UrlNoPad32(pubB64).getOrElse {
            admitBytes.fill(0)
            return Result.failure(IllegalArgumentException("invalid host static pubkey"))
        }
        val secretB64 = params.getValue("secret")
        val secretBytes = decodeBase64UrlNoPad32(secretB64).getOrElse {
            admitBytes.fill(0)
            return Result.failure(IllegalArgumentException("invalid room secret"))
        }
        val hostName = params.getValue("name")
        val nameUtf8 = hostName.toByteArray(Charsets.UTF_8)
        if (nameUtf8.isEmpty() || nameUtf8.size > MAX_HOST_NAME_BYTES ||
            hostName.any { it.code < 0x20 || it.code == 0x7F }
        ) {
            admitBytes.fill(0)
            secretBytes.fill(0)
            return Result.failure(IllegalArgumentException("invalid host name"))
        }

        val admitHex = admitKeyToBearerHex(admitBytes)
        return Result.success(
            ParsedPairingUri(
                relayUrl = relayUrl,
                admitKeyBytes = admitBytes,
                admitHex64 = admitHex,
                hostStaticPubB64Url = pubB64,
                roomSecretB64Url = secretB64,
                roomSecretBytes = secretBytes,
                hostName = hostName,
                directEndpoint = directEndpoint
            )
        )
    }

    private fun decodeQueryValueStrict(encoded: String): String {
        // Reject unescaped spaces/controls and preserve '+' literally (RFC 3986, not form '+' -> space).
        for (i in encoded.indices) {
            val c = encoded[i]
            if (c.code < 0x20 || c.code == 0x7F) throw IllegalArgumentException("control char")
        }
        return URLDecoder.decode(encoded.replace("+", "%2B"), "UTF-8")
    }

    fun decodeBase64UrlNoPad32(encoded: String): Result<ByteArray> {
        if (encoded.length != B64URL_32_LEN) {
            return Result.failure(IllegalArgumentException("expected 43-char unpadded base64url"))
        }
        val out = ByteArray(32)
        var outIdx = 0
        var bitBuf = 0
        var bitCount = 0
        for (c in encoded) {
            val v = base64UrlValue(c)
            if (v < 0) return Result.failure(IllegalArgumentException("invalid base64url char"))
            bitBuf = (bitBuf shl 6) or v
            bitCount += 6
            if (bitCount >= 8) {
                bitCount -= 8
                if (outIdx >= 32) return Result.failure(IllegalArgumentException("decoded overflow"))
                out[outIdx++] = ((bitBuf ushr bitCount) and 0xFF).toByte()
            }
        }
        // Trailing 2 bits of 43*6 = 258 bits must be zero for canonical unpadded base64url.
        if (outIdx != 32 || bitCount != 2 || (bitBuf and 0x03) != 0) {
            out.fill(0)
            return Result.failure(IllegalArgumentException("non-canonical trailing base64url bits"))
        }
        return Result.success(out)
    }

    private fun base64UrlValue(c: Char): Int = when (c) {
        in 'A'..'Z' -> c.code - 'A'.code
        in 'a'..'z' -> c.code - 'a'.code + 26
        in '0'..'9' -> c.code - '0'.code + 52
        '-' -> 62
        '_' -> 63
        else -> -1
    }

    fun admitKeyToBearerHex(admit32: ByteArray): String {
        require(admit32.size == 32) { "admit key must be 32 bytes" }
        return bytesToLowerHex(admit32)
    }

    fun bytesToLowerHex(bytes: ByteArray): String {
        val hex = CharArray(bytes.size * 2)
        val alphabet = "0123456789abcdef"
        for (i in bytes.indices) {
            val v = bytes[i].toInt() and 0xFF
            hex[i * 2] = alphabet[v ushr 4]
            hex[i * 2 + 1] = alphabet[v and 0x0F]
        }
        return String(hex)
    }

    fun isLowerHex(s: String, expectedLen: Int): Boolean {
        if (s.length != expectedLen) return false
        return s.all { it in '0'..'9' || it in 'a'..'f' }
    }
}

object RoomDerivation {
    const val ROOM_EPOCH_SECONDS = 3300L
    const val ROTATE_PREPARE_LEAD_SECONDS = 60L
    private val ROOM_ID_DOMAIN = "gu-room-id-v1".toByteArray(Charsets.US_ASCII)
    private val ROOM_TOKEN_DOMAIN = "gu-room-token-v1".toByteArray(Charsets.US_ASCII)

    fun roomEpochForUtc(utcSeconds: Long): Long {
        require(utcSeconds >= 0L) { "utcSeconds must be non-negative" }
        return utcSeconds / ROOM_EPOCH_SECONDS
    }

    fun roomSkewEpochs(centerEpoch: Long): List<Long> {
        require(centerEpoch >= 0L) { "epoch must be non-negative" }
        val result = ArrayList<Long>(3)
        result.add(centerEpoch)
        if (centerEpoch > 0L) result.add(centerEpoch - 1L)
        result.add(centerEpoch + 1L)
        return result
    }

    fun shouldRotatePrepare(utcSeconds: Long, currentEpoch: Long): Boolean {
        val nextBoundary = (currentEpoch + 1L) * ROOM_EPOCH_SECONDS
        return utcSeconds >= (nextBoundary - ROTATE_PREPARE_LEAD_SECONDS)
    }

    fun deriveRoom(roomSecret32: ByteArray, epoch: Long): DerivedRoom {
        require(roomSecret32.size == 32) { "room secret must be 32 bytes" }
        require(epoch >= 0L) { "epoch must be non-negative" }
        val epochBe = ByteBuffer.allocate(8).order(ByteOrder.BIG_ENDIAN).putLong(epoch).array()

        val idMac = hmacSha256(roomSecret32, ROOM_ID_DOMAIN + epochBe)
        val tokMac = hmacSha256(roomSecret32, ROOM_TOKEN_DOMAIN + epochBe)
        val roomId = PairingUriValidator.bytesToLowerHex(idMac.copyOfRange(0, 16))
        val roomToken = PairingUriValidator.bytesToLowerHex(tokMac)
        idMac.fill(0)
        tokMac.fill(0)
        return DerivedRoom(epoch = epoch, roomId = roomId, roomToken = roomToken)
    }

    fun verifyRotatePrepare(
        roomSecret32: ByteArray,
        currentEpoch: Long,
        nextEpoch: Long,
        nextRoomId: String,
        nextRoomToken: String
    ): Boolean {
        if (nextEpoch != currentEpoch + 1L) return false
        if (!PairingUriValidator.isLowerHex(nextRoomId, 32) ||
            !PairingUriValidator.isLowerHex(nextRoomToken, 64)
        ) {
            return false
        }
        val expected = deriveRoom(roomSecret32, nextEpoch)
        val idOk = MessageDigest.isEqual(
            expected.roomId.toByteArray(Charsets.US_ASCII),
            nextRoomId.toByteArray(Charsets.US_ASCII)
        )
        val tokOk = MessageDigest.isEqual(
            expected.roomToken.toByteArray(Charsets.US_ASCII),
            nextRoomToken.toByteArray(Charsets.US_ASCII)
        )
        return idOk && tokOk
    }

    private fun hmacSha256(key: ByteArray, msg: ByteArray): ByteArray {
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(key, "HmacSHA256"))
        return mac.doFinal(msg)
    }
}
