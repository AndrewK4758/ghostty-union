package com.ghosttyunion.android.nativebridge

import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.network.TerminalSessionSink

class NativeTerminalSessionSink(
    private val terminalBridge: NativeTerminalBridge,
    private val snapshotAssembler: NativeSnapshotAssemblerBridge,
    private val decompressDeltaFn: (ByteArray, Int) -> ByteArray? = NativeBridge::nativeDecompressDelta
) : TerminalSessionSink, AutoCloseable {
    override fun decompressDelta(payload: ByteArray, codec: Int): ByteArray? =
        decompressDeltaFn(payload, codec)

    override fun beginSnapshot(
        paneId: String,
        seq: Long,
        format: Int,
        codec: Int,
        vtVersion: String
    ): Boolean = snapshotAssembler.begin(paneId, seq, format, codec, vtVersion)

    override fun feedSnapshotChunk(
        paneId: String,
        seq: Long,
        chunkIndex: Int,
        data: ByteArray
    ): Boolean = snapshotAssembler.feed(paneId, seq, chunkIndex, data)

    override fun finishSnapshot(
        paneId: String,
        seq: Long,
        sha256: ByteArray,
        uncompressedSize: Long
    ): ByteArray? = snapshotAssembler.finish(paneId, seq, sha256, uncompressedSize)

    override fun applyDelta(plainVtBytes: ByteArray): Boolean =
        terminalBridge.feedVt(plainVtBytes)

    override fun applyBinarySnapshot(snapshotBytes: ByteArray): Boolean =
        terminalBridge.applyBinarySnapshot(snapshotBytes)

    override fun applyFormatterSnapshot(vtBytes: ByteArray, cols: Int, rows: Int): Boolean =
        terminalBridge.applyFormatterSnapshot(vtBytes, cols, rows)

    override fun resize(cols: Int, rows: Int): Boolean = terminalBridge.resize(cols, rows)

    override fun scrollToBottom(): Boolean = terminalBridge.scrollToBottom()

    fun scrollDelta(deltaLines: Int): Boolean = terminalBridge.scrollDelta(deltaLines)

    override fun encodePaste(text: String, allowUnsafe: Boolean): ByteArray? =
        terminalBridge.encodePaste(text, allowUnsafe)

    override fun encodeMouseEvent(
        action: Int,
        button: Int,
        col: Int,
        row: Int,
        mods: Int
    ): ByteArray? = terminalBridge.encodeMouseEvent(action, button, col, row, mods)

    override fun currentRenderFrame(): TerminalRenderFrame =
        terminalBridge.packRenderFrame()?.let { TerminalRenderFrame.decode(it) }
            ?: TerminalRenderFrame.EMPTY

    override fun close() {
        snapshotAssembler.close()
        terminalBridge.close()
    }
}
