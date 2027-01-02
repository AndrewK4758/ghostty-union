package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

sealed interface RemoteWireFrame {
    data class WorkspaceState(val panes: List<PaneSummary>) : RemoteWireFrame
    data class PaneAttach(
        val paneId: String,
        val lastSeenSeq: Long,
        val ghosttyVtVersion: String = WireFrameCodec.GHOSTTY_VT_VERSION,
        val supportedCodecs: Int = WireFrameCodec.CODEC_BIT_RAW or WireFrameCodec.CODEC_BIT_ZLIB,
        val clientInstanceId: String,
        val forceFormatter: Boolean = false,
        val lastAppliedInputSeq: Long = 0L
    ) : RemoteWireFrame

    data class PaneDelta(
        val paneId: String,
        val seq: Long,
        val codec: Int,
        val data: ByteArray
    ) : RemoteWireFrame

    data class PaneSnapshotBegin(
        val paneId: String,
        val snapshotSeq: Long,
        val format: Int,
        val codec: Int,
        val ghosttyVtVersion: String
    ) : RemoteWireFrame

    data class PaneSnapshotChunk(
        val paneId: String,
        val snapshotSeq: Long,
        val chunkIndex: Int,
        val data: ByteArray
    ) : RemoteWireFrame

    data class PaneSnapshotEnd(
        val paneId: String,
        val snapshotSeq: Long,
        val uncompressedSha256: ByteArray,
        val uncompressedSize: Long
    ) : RemoteWireFrame

    data class PaneInput(
        val paneId: String,
        val clientInstanceId: String,
        val clientInputSeq: Long,
        val data: ByteArray
    ) : RemoteWireFrame

    data class InputAck(
        val paneId: String,
        val clientInstanceId: String,
        val lastAppliedInputSeq: Long
    ) : RemoteWireFrame

    data class LeaseAcquire(
        val paneId: String,
        val expectedEpoch: Long,
        val cols: Int,
        val rows: Int,
        val force: Boolean
    ) : RemoteWireFrame

    data class LeaseState(
        val paneId: String,
        val leaseEpoch: Long,
        val holder: LeaseHolder,
        val holderDeviceId: String,
        val cols: Int,
        val rows: Int
    ) : RemoteWireFrame

    data class LeaseRelease(val paneId: String, val leaseEpoch: Long) : RemoteWireFrame
    data class Ping(val nonce: Long) : RemoteWireFrame
    data class Pong(val nonce: Long) : RemoteWireFrame
    data class Error(val code: Int, val reason: String) : RemoteWireFrame
    data class RotatePrepare(
        val nextEpoch: Long,
        val nextRoomId: String,
        val nextRoomToken: String
    ) : RemoteWireFrame

    data class PaneManage(
        val op: Int,
        val targetPaneId: String,
        val cols: Int,
        val rows: Int,
        val splitVertical: Boolean
    ) : RemoteWireFrame

    enum class PaneNotificationKind(val wireValue: Int) {
        COMMAND_FINISHED(0),
        NEEDS_ATTENTION(1),
        TERMINAL_NOTIFICATION(2);

        companion object {
            fun fromWire(value: Int): PaneNotificationKind? =
                entries.firstOrNull { it.wireValue == value }
        }
    }

    data class PaneNotification(
        val paneId: String,
        val kind: PaneNotificationKind,
        val hasExitCode: Boolean,
        val exitCode: Int,
        val title: String,
        val body: String,
        val eventId: Long
    ) : RemoteWireFrame

    enum class FileAckStatus(val wireValue: Int) {
        ACCEPT(0),
        CHUNK_ACK(1),
        COMPLETED(2),
        REJECTED(3);

        companion object {
            fun fromWire(value: Int): FileAckStatus? =
                entries.firstOrNull { it.wireValue == value }
        }
    }

    data class FileOpenRequest(
        val paneId: String,
        val path: String,
        val requestId: Long
    ) : RemoteWireFrame

    data class FileOffer(
        val transferId: String,
        val requestId: Long,
        val filename: String,
        val mimeType: String,
        val uncompressedSize: Long,
        val codec: Int,
        val uncompressedSha256: ByteArray
    ) : RemoteWireFrame

    data class FileChunk(
        val transferId: String,
        val chunkIndex: Int,
        val isLast: Boolean,
        val data: ByteArray
    ) : RemoteWireFrame

    data class FileAck(
        val transferId: String,
        val status: FileAckStatus,
        val nextChunkIndex: Int,
        val reason: String
    ) : RemoteWireFrame
}

object WireFrameCodec {
    const val GHOSTTY_VT_VERSION = "1.1.0"
    const val MAX_INNER_PAYLOAD_BYTES = 1_048_576
    const val CODEC_RAW = 0
    const val CODEC_ZLIB = 1
    const val CODEC_BIT_RAW = 1 shl 0
    const val CODEC_BIT_ZLIB = 1 shl 1
    const val SNAPSHOT_FORMAT_BINARY = 0
    const val SNAPSHOT_FORMAT_FORMATTER_VT = 1

    const val TYPE_WORKSPACE_STATE = 0x01
    const val TYPE_PANE_ATTACH = 0x02
    const val TYPE_PANE_DELTA = 0x03
    const val TYPE_PANE_SNAPSHOT_BEGIN = 0x04
    const val TYPE_PANE_SNAPSHOT_CHUNK = 0x05
    const val TYPE_PANE_SNAPSHOT_END = 0x06
    const val TYPE_PANE_INPUT = 0x07
    const val TYPE_INPUT_ACK = 0x08
    const val TYPE_LEASE_ACQUIRE = 0x09
    const val TYPE_LEASE_STATE = 0x0A
    const val TYPE_LEASE_RELEASE = 0x0B
    const val TYPE_PING = 0x0C
    const val TYPE_PONG = 0x0D
    const val TYPE_ERROR = 0x0E
    const val TYPE_ROTATE_PREPARE = 0x0F
    const val TYPE_PANE_MANAGE = 0x10
    const val TYPE_PANE_NOTIFICATION = 0x11
    const val TYPE_FILE_OPEN_REQUEST = 0x12
    const val TYPE_FILE_OFFER = 0x13
    const val TYPE_FILE_CHUNK = 0x14
    const val TYPE_FILE_ACK = 0x15

    const val MAX_NOTIFICATION_TITLE_BYTES = 128
    const val MAX_NOTIFICATION_BODY_BYTES = 256
    const val MAX_REMOTE_FILE_BYTES = 16L * 1024L * 1024L
    const val MAX_REMOTE_FILE_NAME_BYTES = 255
    const val MAX_REMOTE_FILE_MIME_BYTES = 128
    const val MAX_REMOTE_FILE_REASON_BYTES = 256
    const val MAX_REMOTE_FILE_CHUNK_BYTES = MAX_INNER_PAYLOAD_BYTES - 64

    const val PANE_MANAGE_OP_CREATE_TAB = 0
    const val PANE_MANAGE_OP_SPLIT_PANE = 1
    const val PANE_MANAGE_OP_CLOSE_EXITED = 2

    fun isRemoteWireFrameType(rawType: Int): Boolean = rawType in 0x01..0x15

    fun isSafeRemoteFilename(name: String): Boolean {
        val bytes = name.toByteArray(Charsets.UTF_8)
        if (bytes.isEmpty() || bytes.size > MAX_REMOTE_FILE_NAME_BYTES) return false
        if (name == "." || name == "..") return false
        return name.none { it.code < 0x20 || it.code == 0x7F || it == '/' || it == '\\' || it == '\u0000' }
    }

    fun encodeWorkspaceState(panes: List<PaneSummary>): Result<ByteArray> =
        WireUtf8.encodeWorkspaceStateFrame(panes)

    fun encode(frame: RemoteWireFrame): Result<ByteArray> {
        val body = ByteArrayOutputStream()
        val type = when (frame) {
            is RemoteWireFrame.PaneAttach -> {
                writeString16(body, frame.paneId)
                writeU64(body, frame.lastSeenSeq)
                writeString16(body, frame.ghosttyVtVersion)
                writeU32(body, frame.supportedCodecs)
                writeString16(body, frame.clientInstanceId)
                body.write(if (frame.forceFormatter) 1 else 0)
                writeU64(body, frame.lastAppliedInputSeq)
                TYPE_PANE_ATTACH
            }
            is RemoteWireFrame.PaneInput -> {
                writeString16(body, frame.paneId)
                writeString16(body, frame.clientInstanceId)
                writeU64(body, frame.clientInputSeq)
                writeBytes32(body, frame.data)
                TYPE_PANE_INPUT
            }
            is RemoteWireFrame.LeaseAcquire -> {
                writeString16(body, frame.paneId)
                writeU64(body, frame.expectedEpoch)
                writeU16(body, frame.cols)
                writeU16(body, frame.rows)
                body.write(if (frame.force) 1 else 0)
                TYPE_LEASE_ACQUIRE
            }
            is RemoteWireFrame.LeaseRelease -> {
                writeString16(body, frame.paneId)
                writeU64(body, frame.leaseEpoch)
                TYPE_LEASE_RELEASE
            }
            is RemoteWireFrame.Ping -> {
                writeU64(body, frame.nonce)
                TYPE_PING
            }
            is RemoteWireFrame.Pong -> {
                writeU64(body, frame.nonce)
                TYPE_PONG
            }
            is RemoteWireFrame.PaneManage -> {
                if (frame.op !in PANE_MANAGE_OP_CREATE_TAB..PANE_MANAGE_OP_CLOSE_EXITED) {
                    return Result.failure(IllegalArgumentException("invalid pane manage op"))
                }
                if (frame.op == PANE_MANAGE_OP_CREATE_TAB) {
                    if (frame.targetPaneId.isNotEmpty()) {
                        return Result.failure(
                            IllegalArgumentException("CreateTab targetPaneId must be empty")
                        )
                    }
                } else if (!WireUtf8.isCanonicalUuid(frame.targetPaneId)) {
                    return Result.failure(IllegalArgumentException("invalid canonical targetPaneId"))
                }
                body.write(frame.op)
                writeString16(body, frame.targetPaneId)
                writeU16(body, frame.cols)
                writeU16(body, frame.rows)
                body.write(if (frame.splitVertical) 1 else 0)
                TYPE_PANE_MANAGE
            }
            is RemoteWireFrame.PaneNotification -> {
                if (!WireUtf8.isCanonicalUuid(frame.paneId)) {
                    return Result.failure(IllegalArgumentException("invalid canonical paneId"))
                }
                val titleBytes = frame.title.toByteArray(Charsets.UTF_8)
                val bodyBytes = frame.body.toByteArray(Charsets.UTF_8)
                if (titleBytes.size > MAX_NOTIFICATION_TITLE_BYTES ||
                    bodyBytes.size > MAX_NOTIFICATION_BODY_BYTES ||
                    hasAsciiControlChar(frame.title) || hasAsciiControlChar(frame.body)
                ) {
                    return Result.failure(IllegalArgumentException("invalid pane notification text"))
                }
                writeString16(body, frame.paneId)
                body.write(frame.kind.wireValue)
                body.write(if (frame.hasExitCode) 1 else 0)
                writeU32(body, frame.exitCode)
                writeU16(body, titleBytes.size)
                body.write(titleBytes)
                writeU16(body, bodyBytes.size)
                body.write(bodyBytes)
                writeU64(body, frame.eventId)
                TYPE_PANE_NOTIFICATION
            }
            is RemoteWireFrame.FileOpenRequest -> {
                if (frame.paneId.isNotEmpty() && !WireUtf8.isCanonicalUuid(frame.paneId)) {
                    return Result.failure(IllegalArgumentException("invalid file request paneId"))
                }
                if (frame.path.isEmpty() || hasAsciiControlChar(frame.path)) {
                    return Result.failure(IllegalArgumentException("invalid file request path"))
                }
                writeString16(body, frame.paneId)
                writeString16(body, frame.path)
                writeU64(body, frame.requestId)
                TYPE_FILE_OPEN_REQUEST
            }
            is RemoteWireFrame.FileAck -> {
                if (!WireUtf8.isCanonicalUuid(frame.transferId)) {
                    return Result.failure(IllegalArgumentException("invalid transferId"))
                }
                if (hasAsciiControlChar(frame.reason) ||
                    frame.reason.toByteArray(Charsets.UTF_8).size > MAX_REMOTE_FILE_REASON_BYTES
                ) {
                    return Result.failure(IllegalArgumentException("invalid file ack reason"))
                }
                writeString16(body, frame.transferId)
                body.write(frame.status.wireValue)
                writeU32(body, frame.nextChunkIndex)
                writeString16(body, frame.reason)
                TYPE_FILE_ACK
            }
            else -> return Result.failure(IllegalArgumentException("unsupported outbound frame"))
        }
        val payload = body.toByteArray()
        if (payload.size > MAX_INNER_PAYLOAD_BYTES) {
            return Result.failure(IllegalArgumentException("inner payload exceeds 1 MiB"))
        }
        val out = ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
        out.put(type.toByte())
        out.putInt(payload.size)
        out.put(payload)
        return Result.success(out.array())
    }

    fun decode(raw: ByteArray): Result<RemoteWireFrame> {
        if (raw.size < 5) return Result.failure(IllegalArgumentException("truncated inner frame"))
        val bb = ByteBuffer.wrap(raw).order(ByteOrder.BIG_ENDIAN)
        val rawType = bb.get().toInt() and 0xFF
        if (!isRemoteWireFrameType(rawType)) {
            return Result.failure(SecurityException("disallowed_remote_frame_type_$rawType"))
        }
        val len = bb.int
        if (len < 0 || len > MAX_INNER_PAYLOAD_BYTES || bb.remaining() != len) {
            return Result.failure(IllegalArgumentException("inner frame length invalid"))
        }
        return try {
            val frame: RemoteWireFrame = when (rawType) {
                TYPE_WORKSPACE_STATE -> WireUtf8.decodeWorkspaceStatePayload(bb)
                TYPE_PANE_ATTACH -> RemoteWireFrame.PaneAttach(
                    paneId = readString16(bb),
                    lastSeenSeq = bb.long,
                    ghosttyVtVersion = readString16(bb),
                    supportedCodecs = bb.int,
                    clientInstanceId = readString16(bb),
                    forceFormatter = (bb.get().toInt() and 0xFF) != 0,
                    lastAppliedInputSeq = bb.long
                )
                TYPE_PANE_DELTA -> RemoteWireFrame.PaneDelta(
                    paneId = readString16(bb),
                    seq = bb.long,
                    codec = bb.get().toInt() and 0xFF,
                    data = readBytes32(bb)
                )
                TYPE_PANE_SNAPSHOT_BEGIN -> RemoteWireFrame.PaneSnapshotBegin(
                    paneId = readString16(bb),
                    snapshotSeq = bb.long,
                    format = bb.get().toInt() and 0xFF,
                    codec = bb.get().toInt() and 0xFF,
                    ghosttyVtVersion = readString16(bb)
                )
                TYPE_PANE_SNAPSHOT_CHUNK -> RemoteWireFrame.PaneSnapshotChunk(
                    paneId = readString16(bb),
                    snapshotSeq = bb.long,
                    chunkIndex = bb.int,
                    data = readBytes32(bb)
                )
                TYPE_PANE_SNAPSHOT_END -> {
                    val paneId = readString16(bb)
                    val seq = bb.long
                    val sha = ByteArray(32).also { bb.get(it) }
                    val sz = bb.long
                    RemoteWireFrame.PaneSnapshotEnd(paneId, seq, sha, sz)
                }
                TYPE_PANE_INPUT -> RemoteWireFrame.PaneInput(
                    paneId = readString16(bb),
                    clientInstanceId = readString16(bb),
                    clientInputSeq = bb.long,
                    data = readBytes32(bb)
                )
                TYPE_INPUT_ACK -> {
                    val paneId = readString16(bb)
                    val clientInstanceId = readString16(bb)
                    if (!WireUtf8.isCanonicalUuid(paneId) || !WireUtf8.isCanonicalUuid(clientInstanceId)) {
                        return Result.failure(IllegalArgumentException("invalid canonical uuid in InputAck"))
                    }
                    RemoteWireFrame.InputAck(
                        paneId = paneId,
                        clientInstanceId = clientInstanceId,
                        lastAppliedInputSeq = bb.long
                    )
                }
                TYPE_LEASE_ACQUIRE -> RemoteWireFrame.LeaseAcquire(
                    paneId = readString16(bb),
                    expectedEpoch = bb.long,
                    cols = readU16(bb),
                    rows = readU16(bb),
                    force = (bb.get().toInt() and 0xFF) != 0
                )
                TYPE_LEASE_STATE -> RemoteWireFrame.LeaseState(
                    paneId = readString16(bb),
                    leaseEpoch = bb.long,
                    holder = LeaseHolder.fromWire(bb.get().toInt() and 0xFF),
                    holderDeviceId = readString16(bb),
                    cols = readU16(bb),
                    rows = readU16(bb)
                )
                TYPE_LEASE_RELEASE -> RemoteWireFrame.LeaseRelease(
                    paneId = readString16(bb),
                    leaseEpoch = bb.long
                )
                TYPE_PING -> RemoteWireFrame.Ping(bb.long)
                TYPE_PONG -> RemoteWireFrame.Pong(bb.long)
                TYPE_ERROR -> RemoteWireFrame.Error(readU16(bb), sanitizeErrorReason(readString16(bb)))
                TYPE_ROTATE_PREPARE -> RemoteWireFrame.RotatePrepare(
                    nextEpoch = bb.long,
                    nextRoomId = readString16(bb),
                    nextRoomToken = readString16(bb)
                )
                TYPE_PANE_MANAGE -> {
                    val op = bb.get().toInt() and 0xFF
                    if (op !in PANE_MANAGE_OP_CREATE_TAB..PANE_MANAGE_OP_CLOSE_EXITED) {
                        return Result.failure(IllegalArgumentException("invalid pane manage op"))
                    }
                    val target = readString16(bb)
                    if (op == PANE_MANAGE_OP_CREATE_TAB) {
                        if (target.isNotEmpty()) {
                            return Result.failure(IllegalArgumentException("CreateTab targetPaneId must be empty"))
                        }
                    } else if (!WireUtf8.isCanonicalUuid(target)) {
                        return Result.failure(IllegalArgumentException("invalid canonical targetPaneId"))
                    }
                    val cols = readU16(bb)
                    val rows = readU16(bb)
                    val splitRaw = bb.get().toInt() and 0xFF
                    if (splitRaw > 1) {
                        return Result.failure(IllegalArgumentException("invalid boolean byte"))
                    }
                    RemoteWireFrame.PaneManage(op, target, cols, rows, splitRaw == 1)
                }
                TYPE_PANE_NOTIFICATION -> {
                    val paneId = readString16(bb)
                    if (!WireUtf8.isCanonicalUuid(paneId)) {
                        return Result.failure(IllegalArgumentException("invalid canonical paneId"))
                    }
                    val kind = RemoteWireFrame.PaneNotificationKind.fromWire(bb.get().toInt() and 0xFF)
                        ?: return Result.failure(IllegalArgumentException("invalid pane notification kind"))
                    val hasExitRaw = bb.get().toInt() and 0xFF
                    if (hasExitRaw > 1) {
                        return Result.failure(IllegalArgumentException("invalid boolean byte"))
                    }
                    val exitCode = bb.int
                    val title = readString16StrictUtf8(bb, MAX_NOTIFICATION_TITLE_BYTES)
                    val textBody = readString16StrictUtf8(bb, MAX_NOTIFICATION_BODY_BYTES)
                    if (hasAsciiControlChar(title) || hasAsciiControlChar(textBody)) {
                        return Result.failure(IllegalArgumentException("control char in notification text"))
                    }
                    val eventId = bb.long
                    RemoteWireFrame.PaneNotification(
                        paneId = paneId,
                        kind = kind,
                        hasExitCode = hasExitRaw == 1,
                        exitCode = exitCode,
                        title = title,
                        body = textBody,
                        eventId = eventId
                    )
                }
                TYPE_FILE_OPEN_REQUEST -> {
                    val paneId = readString16(bb)
                    if (paneId.isNotEmpty() && !WireUtf8.isCanonicalUuid(paneId)) {
                        return Result.failure(IllegalArgumentException("invalid file request paneId"))
                    }
                    val path = readString16StrictUtf8(bb, 4096)
                    if (path.isEmpty() || hasAsciiControlChar(path)) {
                        return Result.failure(IllegalArgumentException("invalid file request path"))
                    }
                    val reqId = bb.long
                    RemoteWireFrame.FileOpenRequest(paneId, path, reqId)
                }
                TYPE_FILE_OFFER -> {
                    val transferId = readString16(bb)
                    if (!WireUtf8.isCanonicalUuid(transferId)) {
                        return Result.failure(IllegalArgumentException("invalid transferId"))
                    }
                    val reqId = bb.long
                    val filename = readString16StrictUtf8(bb, MAX_REMOTE_FILE_NAME_BYTES)
                    if (!isSafeRemoteFilename(filename)) {
                        return Result.failure(IllegalArgumentException("unsafe filename"))
                    }
                    val mime = readString16StrictUtf8(bb, MAX_REMOTE_FILE_MIME_BYTES)
                    if (mime.isEmpty() || mime.any { it.code <= 0x20 || it.code >= 0x7F }) {
                        return Result.failure(IllegalArgumentException("invalid mime type"))
                    }
                    val size = bb.long
                    if (size < 0L || size > MAX_REMOTE_FILE_BYTES) {
                        return Result.failure(IllegalArgumentException("file exceeds 16 MiB cap"))
                    }
                    val codec = bb.get().toInt() and 0xFF
                    if (codec != CODEC_RAW && codec != CODEC_ZLIB) {
                        return Result.failure(IllegalArgumentException("unsupported codec"))
                    }
                    val sha = ByteArray(32)
                    if (bb.remaining() < 32) {
                        return Result.failure(IllegalArgumentException("truncated sha256"))
                    }
                    bb.get(sha)
                    RemoteWireFrame.FileOffer(transferId, reqId, filename, mime, size, codec, sha)
                }
                TYPE_FILE_CHUNK -> {
                    val transferId = readString16(bb)
                    if (!WireUtf8.isCanonicalUuid(transferId)) {
                        return Result.failure(IllegalArgumentException("invalid transferId"))
                    }
                    val idx = bb.int
                    val isLastRaw = bb.get().toInt() and 0xFF
                    if (isLastRaw > 1) {
                        return Result.failure(IllegalArgumentException("invalid boolean byte"))
                    }
                    val data = readBytes32(bb)
                    if (data.size > MAX_REMOTE_FILE_CHUNK_BYTES) {
                        return Result.failure(IllegalArgumentException("file chunk exceeds cap"))
                    }
                    RemoteWireFrame.FileChunk(transferId, idx, isLastRaw == 1, data)
                }
                TYPE_FILE_ACK -> {
                    val transferId = readString16(bb)
                    if (!WireUtf8.isCanonicalUuid(transferId)) {
                        return Result.failure(IllegalArgumentException("invalid transferId"))
                    }
                    val status = RemoteWireFrame.FileAckStatus.fromWire(bb.get().toInt() and 0xFF)
                        ?: return Result.failure(IllegalArgumentException("invalid file ack status"))
                    val nextIdx = bb.int
                    val reason = readString16StrictUtf8(bb, MAX_REMOTE_FILE_REASON_BYTES)
                    if (hasAsciiControlChar(reason)) {
                        return Result.failure(IllegalArgumentException("control char in file ack reason"))
                    }
                    RemoteWireFrame.FileAck(transferId, status, nextIdx, reason)
                }
                else -> return Result.failure(IllegalArgumentException("unexpected inbound frame $rawType"))
            }
            if (bb.remaining() != 0) {
                return Result.failure(IllegalArgumentException("trailing bytes in frame"))
            }
            Result.success(frame)
        } catch (e: Exception) {
            Result.failure(IllegalArgumentException("malformed wire frame", e))
        }
    }

    private fun sanitizeErrorReason(raw: String): String =
        raw.take(256).filter { it.code in 0x20..0x7E }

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

    private fun writeString16(out: ByteArrayOutputStream, s: String) {
        val b = s.toByteArray(Charsets.UTF_8)
        require(b.size <= 0xFFFF)
        writeU16(out, b.size)
        out.write(b)
    }

    private fun writeBytes32(out: ByteArrayOutputStream, b: ByteArray) {
        writeU32(out, b.size)
        out.write(b)
    }

    private fun readU16(bb: ByteBuffer): Int = bb.short.toInt() and 0xFFFF

    private fun hasAsciiControlChar(s: String): Boolean =
        s.any { it.code < 0x20 || it.code == 0x7F }

    private fun readString16StrictUtf8(bb: ByteBuffer, maxBytes: Int): String {
        val len = readU16(bb)
        if (len > maxBytes || bb.remaining() < len) {
            throw IllegalArgumentException("string exceeds limit or truncated")
        }
        val tmp = ByteArray(len).also { bb.get(it) }
        val decoder = Charsets.UTF_8.newDecoder()
            .onMalformedInput(java.nio.charset.CodingErrorAction.REPORT)
            .onUnmappableCharacter(java.nio.charset.CodingErrorAction.REPORT)
        return decoder.decode(ByteBuffer.wrap(tmp)).toString()
    }

    private fun readString16(bb: ByteBuffer): String {
        val len = readU16(bb)
        if (bb.remaining() < len) throw IllegalArgumentException("truncated string")
        val tmp = ByteArray(len).also { bb.get(it) }
        return String(tmp, Charsets.UTF_8)
    }

    private fun readBytes32(bb: ByteBuffer): ByteArray {
        val len = bb.int
        if (len < 0 || bb.remaining() < len) throw IllegalArgumentException("truncated bytes")
        return ByteArray(len).also { bb.get(it) }
    }
}
