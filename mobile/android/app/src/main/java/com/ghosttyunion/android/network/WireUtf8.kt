package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.CharBuffer
import java.nio.charset.CodingErrorAction

internal object WireUtf8 {
    const val MAX_PANE_COUNT = 1024
    const val UUID_CANONICAL_LENGTH = 36
    const val MAX_TITLE_BYTES = 512
    const val MAX_PATH_BYTES = 4096
    const val MAX_TAB_ID_BYTES = 64
    const val MAX_TAB_TITLE_BYTES = 512
    const val MAX_FOREGROUND_PROCESS_BYTES = 128

    fun isCanonicalUuid(value: String): Boolean {
        if (value.length != UUID_CANONICAL_LENGTH) return false
        for (i in value.indices) {
            val ch = value[i]
            if (i == 8 || i == 13 || i == 18 || i == 23) {
                if (ch != '-') return false
            } else if (ch !in '0'..'9' && ch !in 'a'..'f') {
                return false
            }
        }
        return true
    }

    /**
     * Strict RFC 3629 UTF-8 validator: rejects overlong encodings, UTF-16 surrogates
     * (U+D800..U+DFFF), codepoints above U+10FFFF, stray continuations, and truncated sequences.
     */
    fun isValidUtf8(bytes: ByteArray): Boolean {
        val n = bytes.size
        var i = 0
        while (i < n) {
            val b0 = bytes[i].toInt() and 0xFF
            when {
                b0 <= 0x7F -> {
                    i += 1
                }
                b0 in 0xC2..0xDF -> {
                    if (i + 1 >= n) return false
                    val b1 = bytes[i + 1].toInt() and 0xFF
                    if ((b1 and 0xC0) != 0x80) return false
                    i += 2
                }
                b0 in 0xE0..0xEF -> {
                    if (i + 2 >= n) return false
                    val b1 = bytes[i + 1].toInt() and 0xFF
                    val b2 = bytes[i + 2].toInt() and 0xFF
                    if ((b2 and 0xC0) != 0x80) return false
                    val b1Valid = when (b0) {
                        0xE0 -> b1 in 0xA0..0xBF
                        0xED -> b1 in 0x80..0x9F
                        else -> (b1 and 0xC0) == 0x80
                    }
                    if (!b1Valid) return false
                    i += 3
                }
                b0 in 0xF0..0xF4 -> {
                    if (i + 3 >= n) return false
                    val b1 = bytes[i + 1].toInt() and 0xFF
                    val b2 = bytes[i + 2].toInt() and 0xFF
                    val b3 = bytes[i + 3].toInt() and 0xFF
                    if ((b2 and 0xC0) != 0x80 || (b3 and 0xC0) != 0x80) return false
                    val b1Valid = when (b0) {
                        0xF0 -> b1 in 0x90..0xBF
                        0xF4 -> b1 in 0x80..0x8F
                        else -> (b1 and 0xC0) == 0x80
                    }
                    if (!b1Valid) return false
                    i += 4
                }
                else -> return false
            }
        }
        return true
    }

    fun encodeStrictUtf8(value: String, maxBytes: Int, fieldName: String): ByteArray {
        val encoder = Charsets.UTF_8.newEncoder()
            .onMalformedInput(CodingErrorAction.REPORT)
            .onUnmappableCharacter(CodingErrorAction.REPORT)
        val encodedBuf = encoder.encode(CharBuffer.wrap(value))
        val bytes = ByteArray(encodedBuf.remaining())
        encodedBuf.get(bytes)
        if (bytes.size > maxBytes) {
            throw IllegalArgumentException("$fieldName exceeds $maxBytes bytes")
        }
        if (!isValidUtf8(bytes)) {
            throw IllegalArgumentException("$fieldName is not valid UTF-8")
        }
        return bytes
    }

    fun decodeStrictUtf8(bytes: ByteArray, fieldName: String): String {
        if (!isValidUtf8(bytes)) {
            throw IllegalArgumentException("$fieldName is not valid UTF-8")
        }
        return String(bytes, Charsets.UTF_8)
    }

    fun decodeWorkspaceStatePayload(bb: ByteBuffer): RemoteWireFrame.WorkspaceState {
        val count = readU16(bb)
        if (count > MAX_PANE_COUNT) {
            throw IllegalArgumentException("too many panes: $count")
        }
        val panes = ArrayList<PaneSummary>(count)
        for (i in 0 until count) {
            val paneId = readBoundedString16(bb, UUID_CANONICAL_LENGTH, "pane_id")
            if (!isCanonicalUuid(paneId)) {
                throw IllegalArgumentException("invalid canonical UUID")
            }
            val title = readBoundedString16(bb, MAX_TITLE_BYTES, "title")
            val cwd = readBoundedString16(bb, MAX_PATH_BYTES, "cwd")
            val cols = readU16(bb)
            val rows = readU16(bb)
            val rawPrompt = readU8(bb)
            if (rawPrompt > PromptState.WAITING_FOR_INPUT.wireCode) {
                throw IllegalArgumentException("invalid prompt_state: $rawPrompt")
            }
            val rawLease = readU8(bb)
            if (rawLease > LeaseHolder.MOBILE.wireCode) {
                throw IllegalArgumentException("invalid lease_holder: $rawLease")
            }
            val leaseEpoch = bb.long
            val rawAlive = readU8(bb)
            if (rawAlive > 1) {
                throw IllegalArgumentException("invalid boolean byte: $rawAlive")
            }
            val tabId = readStrictUtf8String16(bb, MAX_TAB_ID_BYTES, "tab_id")
            val tabTitle = readStrictUtf8String16(bb, MAX_TAB_TITLE_BYTES, "tab_title")
            val tabIndex = bb.int.toUInt()
            val foregroundProcess = readStrictUtf8String16(
                bb,
                MAX_FOREGROUND_PROCESS_BYTES,
                "foreground_process"
            )
            panes.add(
                PaneSummary(
                    paneId = paneId,
                    title = title,
                    cwd = cwd,
                    cols = cols,
                    rows = rows,
                    promptState = PromptState.fromWire(rawPrompt),
                    leaseHolder = LeaseHolder.fromWire(rawLease),
                    leaseEpoch = leaseEpoch,
                    alive = rawAlive == 1,
                    tabId = tabId,
                    tabTitle = tabTitle,
                    tabIndex = tabIndex,
                    foregroundProcess = foregroundProcess
                )
            )
        }
        return RemoteWireFrame.WorkspaceState(panes)
    }

    fun encodeWorkspaceStateFrame(panes: List<PaneSummary>): Result<ByteArray> = runCatching {
        if (panes.size > MAX_PANE_COUNT) {
            throw IllegalArgumentException("too many panes: ${panes.size}")
        }
        val body = ByteArrayOutputStream()
        writeU16(body, panes.size)
        for (p in panes) {
            if (!isCanonicalUuid(p.paneId)) {
                throw IllegalArgumentException("invalid canonical UUID")
            }
            require(p.cols in 0..0xFFFF) { "cols out of u16 range" }
            require(p.rows in 0..0xFFFF) { "rows out of u16 range" }
            writeBoundedString16(body, p.paneId, UUID_CANONICAL_LENGTH, "pane_id")
            writeBoundedString16(body, p.title, MAX_TITLE_BYTES, "title")
            writeBoundedString16(body, p.cwd, MAX_PATH_BYTES, "cwd")
            writeU16(body, p.cols)
            writeU16(body, p.rows)
            body.write(p.promptState.wireCode)
            body.write(p.leaseHolder.wireCode)
            writeU64(body, p.leaseEpoch)
            body.write(if (p.alive) 1 else 0)
            writeStrictUtf8String16(body, p.tabId, MAX_TAB_ID_BYTES, "tab_id")
            writeStrictUtf8String16(body, p.tabTitle, MAX_TAB_TITLE_BYTES, "tab_title")
            writeU32(body, p.tabIndex.toInt())
            writeStrictUtf8String16(
                body,
                p.foregroundProcess,
                MAX_FOREGROUND_PROCESS_BYTES,
                "foreground_process"
            )
        }
        val payload = body.toByteArray()
        if (payload.size > WireFrameCodec.MAX_INNER_PAYLOAD_BYTES) {
            throw IllegalArgumentException("inner payload exceeds 1 MiB")
        }
        val out = ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
        out.put(WireFrameCodec.TYPE_WORKSPACE_STATE.toByte())
        out.putInt(payload.size)
        out.put(payload)
        out.array()
    }

    private fun readU8(bb: ByteBuffer): Int = bb.get().toInt() and 0xFF

    private fun readU16(bb: ByteBuffer): Int = bb.short.toInt() and 0xFFFF

    private fun readBoundedString16(bb: ByteBuffer, maxBytes: Int, fieldName: String): String {
        val len = readU16(bb)
        if (len > maxBytes) throw IllegalArgumentException("$fieldName exceeds $maxBytes bytes")
        if (bb.remaining() < len) throw IllegalArgumentException("truncated $fieldName")
        val tmp = ByteArray(len).also { bb.get(it) }
        return String(tmp, Charsets.UTF_8)
    }

    private fun readStrictUtf8String16(bb: ByteBuffer, maxBytes: Int, fieldName: String): String {
        val len = readU16(bb)
        if (len > maxBytes) throw IllegalArgumentException("$fieldName exceeds $maxBytes bytes")
        if (bb.remaining() < len) throw IllegalArgumentException("truncated $fieldName")
        val tmp = ByteArray(len).also { bb.get(it) }
        return decodeStrictUtf8(tmp, fieldName)
    }

    private fun writeU16(out: ByteArrayOutputStream, v: Int) {
        out.write((v ushr 8) and 0xFF)
        out.write(v and 0xFF)
    }

    private fun writeU32(out: ByteArrayOutputStream, v: Int) {
        out.write((v ushr 24) and 0xFF)
        out.write((v ushr 16) and 0xFF)
        out.write((v ushr 8) and 0xFF)
        out.write(v and 0xFF)
    }

    private fun writeU64(out: ByteArrayOutputStream, v: Long) {
        for (shift in 56 downTo 0 step 8) out.write(((v ushr shift) and 0xFFL).toInt())
    }

    private fun writeBoundedString16(
        out: ByteArrayOutputStream,
        value: String,
        maxBytes: Int,
        fieldName: String
    ) {
        val bytes = value.toByteArray(Charsets.UTF_8)
        if (bytes.size > maxBytes) {
            throw IllegalArgumentException("$fieldName exceeds $maxBytes bytes")
        }
        writeU16(out, bytes.size)
        out.write(bytes)
    }

    private fun writeStrictUtf8String16(
        out: ByteArrayOutputStream,
        value: String,
        maxBytes: Int,
        fieldName: String
    ) {
        val bytes = encodeStrictUtf8(value, maxBytes, fieldName)
        writeU16(out, bytes.size)
        out.write(bytes)
    }
}
