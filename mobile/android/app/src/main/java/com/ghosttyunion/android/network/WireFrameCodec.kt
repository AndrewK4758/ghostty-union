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

    fun isRemoteWireFrameType(rawType: Int): Boolean = rawType in 0x01..0x0F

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
                TYPE_WORKSPACE_STATE -> {
                    val count = readU16(bb)
                    val panes = ArrayList<PaneSummary>(minOf(count, 1024))
                    for (i in 0 until count) {
                        panes.add(
                            PaneSummary(
                                paneId = readString16(bb),
                                title = readString16(bb),
                                cwd = readString16(bb),
                                cols = readU16(bb),
                                rows = readU16(bb),
                                promptState = PromptState.fromWire(bb.get().toInt() and 0xFF),
                                leaseHolder = LeaseHolder.fromWire(bb.get().toInt() and 0xFF),
                                leaseEpoch = bb.long,
                                alive = (bb.get().toInt() and 0xFF) != 0
                            )
                        )
                    }
                    RemoteWireFrame.WorkspaceState(panes)
                }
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
                TYPE_INPUT_ACK -> RemoteWireFrame.InputAck(
                    paneId = readString16(bb),
                    clientInstanceId = readString16(bb),
                    lastAppliedInputSeq = bb.long
                )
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
