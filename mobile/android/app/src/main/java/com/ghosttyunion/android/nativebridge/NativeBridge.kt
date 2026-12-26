package com.ghosttyunion.android.nativebridge

import java.nio.ByteBuffer
import java.nio.ByteOrder

data class NoiseStepResult(
    val outboundOuter: ByteArray?,
    val innerFrame: ByteArray?,
    val handshakeCompleted: Boolean,
    val promotedPending: Boolean,
    val hasActiveTransport: Boolean
)

interface NativeNoiseBridge {
    fun startXX(): ByteArray?
    fun startIK(): ByteArray?
    fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult?
    fun encryptInnerFrame(innerBytes: ByteArray): ByteArray?
    fun close()
}

interface NativeSnapshotAssemblerBridge {
    fun begin(paneId: String, seq: Long, format: Int, codec: Int, vtVersion: String): Boolean
    fun feed(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray): Boolean
    fun finish(paneId: String, seq: Long, sha256: ByteArray, uncompressedSize: Long): ByteArray?
    fun close()
}

interface NativeTerminalBridge {
    fun feedVt(bytes: ByteArray): Boolean
    fun applyBinarySnapshot(bytes: ByteArray): Boolean
    fun applyFormatterSnapshot(bytes: ByteArray, cols: Int, rows: Int): Boolean
    fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray?
    fun encodeMouseEvent(action: Int, button: Int, col: Int, row: Int, mods: Int = 0): ByteArray?
    fun resize(cols: Int, rows: Int): Boolean
    fun scrollDelta(deltaLines: Int): Boolean
    fun scrollToBottom(): Boolean
    fun isCompressHistorySupported(): Boolean
    fun packRenderFrame(): ByteArray?
    fun close()
}

object NativeBridge {
    @Volatile
    private var loaded = false

    fun ensureLoaded() {
        if (loaded) return
        synchronized(this) {
            if (!loaded) {
                System.loadLibrary("ghostty-vt")
                System.loadLibrary("ghostty_union_jni")
                loaded = true
            }
        }
    }

    external fun nativeParsePairingUri(uri: String, allowLoopback: Boolean): Array<String>?
    external fun nativeGenerateKeypair(): Array<String>?
    external fun nativeDeriveRoom(roomSecretB64Url: String, epoch: Long): Array<String>?
    external fun nativeVerifyRotatePrepare(
        roomSecretB64Url: String,
        currentEpoch: Long,
        nextEpoch: Long,
        nextRoomId: String,
        nextRoomToken: String
    ): Boolean

    external fun nativeNoiseCreate(clientPrivB64Url: String, expectedHostPubB64Url: String): Long
    external fun nativeNoiseDestroy(handle: Long)
    external fun nativeNoiseStartXX(handle: Long): ByteArray?
    external fun nativeNoiseStartIK(handle: Long): ByteArray?
    external fun nativeNoiseEncrypt(handle: Long, innerBytes: ByteArray): ByteArray?
    external fun nativeNoiseHandleOuter(handle: Long, outerBytes: ByteArray): ByteArray?

    external fun nativeDecompressDelta(data: ByteArray, codec: Int): ByteArray?

    external fun nativeSnapshotAssemblerCreate(): Long
    external fun nativeSnapshotAssemblerDestroy(handle: Long)
    external fun nativeSnapshotAssemblerBegin(
        handle: Long,
        paneId: String,
        seq: Long,
        format: Int,
        codec: Int,
        vtVersion: String
    ): Boolean
    external fun nativeSnapshotAssemblerFeed(
        handle: Long,
        paneId: String,
        seq: Long,
        chunkIndex: Int,
        data: ByteArray
    ): Boolean
    external fun nativeSnapshotAssemblerFinish(
        handle: Long,
        paneId: String,
        seq: Long,
        sha256: ByteArray,
        uncompressedSize: Long
    ): ByteArray?

    external fun nativeTerminalCreate(cols: Int, rows: Int): Long
    external fun nativeTerminalDestroy(handle: Long)
    external fun nativeTerminalFeedVt(handle: Long, bytes: ByteArray): Boolean
    external fun nativeTerminalApplyBinarySnapshot(handle: Long, bytes: ByteArray): Boolean
    external fun nativeTerminalApplyFormatterSnapshot(
        handle: Long,
        bytes: ByteArray,
        cols: Int,
        rows: Int
    ): Boolean
    external fun nativeTerminalEncodePaste(handle: Long, text: String, allowUnsafe: Boolean): ByteArray?
    external fun nativeTerminalEncodeMouseEvent(
        handle: Long,
        action: Int,
        button: Int,
        col: Int,
        row: Int,
        mods: Int
    ): ByteArray?
    external fun nativeTerminalResize(handle: Long, cols: Int, rows: Int): Boolean
    external fun nativeTerminalScrollDelta(handle: Long, deltaLines: Int): Boolean
    external fun nativeTerminalScrollToBottom(handle: Long): Boolean
    external fun nativeTerminalCompressSupported(handle: Long): Boolean
    external fun nativeTerminalPackRenderFrame(handle: Long): ByteArray?

    fun unpackNoiseStep(packed: ByteArray?): NoiseStepResult? {
        if (packed == null || packed.size < 9) return null
        val bb = ByteBuffer.wrap(packed).order(ByteOrder.LITTLE_ENDIAN)
        val flags = bb.get().toInt() and 0xFF
        val outLen = bb.int
        if (outLen < 0 || bb.remaining() < outLen + 4) return null
        val outBytes = if (outLen > 0) ByteArray(outLen).also { bb.get(it) } else null
        val inLen = bb.int
        if (inLen < 0 || bb.remaining() < inLen) return null
        val inBytes = if (inLen > 0) ByteArray(inLen).also { bb.get(it) } else null
        return NoiseStepResult(
            outboundOuter = outBytes,
            innerFrame = inBytes,
            handshakeCompleted = (flags and 0x01) != 0,
            promotedPending = (flags and 0x02) != 0,
            hasActiveTransport = (flags and 0x04) != 0
        )
    }

    fun openNoiseSession(clientPrivB64: String, expectedHostPubB64: String): NativeNoiseBridge? {
        ensureLoaded()
        val handle = nativeNoiseCreate(clientPrivB64, expectedHostPubB64)
        if (handle == 0L) return null
        return object : NativeNoiseBridge {
            private val lock = Any()
            private var ptr = handle

            override fun startXX(): ByteArray? = synchronized(lock) {
                if (ptr != 0L) nativeNoiseStartXX(ptr) else null
            }

            override fun startIK(): ByteArray? = synchronized(lock) {
                if (ptr != 0L) nativeNoiseStartIK(ptr) else null
            }

            override fun handleOuterMessage(outerBytes: ByteArray): NoiseStepResult? = synchronized(lock) {
                if (ptr != 0L) unpackNoiseStep(nativeNoiseHandleOuter(ptr, outerBytes)) else null
            }

            override fun encryptInnerFrame(innerBytes: ByteArray): ByteArray? = synchronized(lock) {
                if (ptr != 0L) nativeNoiseEncrypt(ptr, innerBytes) else null
            }

            override fun close() = synchronized(lock) {
                val p = ptr
                ptr = 0L
                if (p != 0L) nativeNoiseDestroy(p)
            }
        }
    }

    fun openSnapshotAssembler(): NativeSnapshotAssemblerBridge {
        ensureLoaded()
        val handle = nativeSnapshotAssemblerCreate()
        return object : NativeSnapshotAssemblerBridge {
            private val lock = Any()
            private var ptr = handle

            override fun begin(
                paneId: String,
                seq: Long,
                format: Int,
                codec: Int,
                vtVersion: String
            ): Boolean = synchronized(lock) {
                ptr != 0L && nativeSnapshotAssemblerBegin(ptr, paneId, seq, format, codec, vtVersion)
            }

            override fun feed(paneId: String, seq: Long, chunkIndex: Int, data: ByteArray): Boolean =
                synchronized(lock) {
                    ptr != 0L && nativeSnapshotAssemblerFeed(ptr, paneId, seq, chunkIndex, data)
                }

            override fun finish(
                paneId: String,
                seq: Long,
                sha256: ByteArray,
                uncompressedSize: Long
            ): ByteArray? = synchronized(lock) {
                if (ptr != 0L) nativeSnapshotAssemblerFinish(ptr, paneId, seq, sha256, uncompressedSize)
                else null
            }

            override fun close() = synchronized(lock) {
                val p = ptr
                ptr = 0L
                if (p != 0L) nativeSnapshotAssemblerDestroy(p)
            }
        }
    }

    fun openTerminal(cols: Int, rows: Int): NativeTerminalBridge? {
        ensureLoaded()
        val handle = nativeTerminalCreate(cols, rows)
        if (handle == 0L) return null
        return object : NativeTerminalBridge {
            private val lock = Any()
            private var ptr = handle

            override fun feedVt(bytes: ByteArray) = synchronized(lock) {
                ptr != 0L && nativeTerminalFeedVt(ptr, bytes)
            }

            override fun applyBinarySnapshot(bytes: ByteArray) = synchronized(lock) {
                ptr != 0L && nativeTerminalApplyBinarySnapshot(ptr, bytes)
            }

            override fun applyFormatterSnapshot(bytes: ByteArray, cols: Int, rows: Int) = synchronized(lock) {
                ptr != 0L && nativeTerminalApplyFormatterSnapshot(ptr, bytes, cols, rows)
            }

            override fun encodePaste(text: String, allowUnsafe: Boolean) = synchronized(lock) {
                if (ptr != 0L) nativeTerminalEncodePaste(ptr, text, allowUnsafe) else null
            }

            override fun encodeMouseEvent(
                action: Int,
                button: Int,
                col: Int,
                row: Int,
                mods: Int
            ) = synchronized(lock) {
                if (ptr != 0L) nativeTerminalEncodeMouseEvent(ptr, action, button, col, row, mods)
                else null
            }

            override fun resize(cols: Int, rows: Int) = synchronized(lock) {
                ptr != 0L && nativeTerminalResize(ptr, cols, rows)
            }

            override fun scrollDelta(deltaLines: Int) = synchronized(lock) {
                ptr != 0L && nativeTerminalScrollDelta(ptr, deltaLines)
            }

            override fun scrollToBottom() = synchronized(lock) {
                ptr != 0L && nativeTerminalScrollToBottom(ptr)
            }

            override fun isCompressHistorySupported() = synchronized(lock) {
                ptr != 0L && nativeTerminalCompressSupported(ptr)
            }

            override fun packRenderFrame() = synchronized(lock) {
                if (ptr != 0L) nativeTerminalPackRenderFrame(ptr) else null
            }

            override fun close() = synchronized(lock) {
                val p = ptr
                ptr = 0L
                if (p != 0L) nativeTerminalDestroy(p)
            }
        }
    }
}
