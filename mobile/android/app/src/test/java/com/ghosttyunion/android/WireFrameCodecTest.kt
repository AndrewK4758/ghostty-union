package com.ghosttyunion.android

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.network.WireFrameCodec
import com.ghosttyunion.android.network.WireUtf8
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

class WireFrameCodecTest {

    private val pane1 = "11111111-2222-4333-8444-555555555555"
    private val pane2 = "22222222-2222-4333-8444-555555555555"

    private fun buildRawWorkspaceState(
        paneId: String = pane1,
        title: String = "zsh",
        cwd: String = "/home/ak",
        cols: Int = 80,
        rows: Int = 24,
        promptState: Int = PromptState.WAITING_FOR_INPUT.wireCode,
        leaseHolder: Int = LeaseHolder.MOBILE.wireCode,
        leaseEpoch: Long = 7L,
        aliveByte: Int = 1,
        tabIdBytes: ByteArray = "tab-1".toByteArray(Charsets.UTF_8),
        tabTitleBytes: ByteArray = "Backend".toByteArray(Charsets.UTF_8),
        tabIndex: UInt = 3u,
        fgProcBytes: ByteArray = "agy".toByteArray(Charsets.UTF_8),
        trailingBytes: ByteArray = ByteArray(0),
        declaredCount: Int = 1
    ): ByteArray {
        val out = ByteArrayOutputStream()
        fun u16(v: Int) { out.write((v ushr 8) and 0xFF); out.write(v and 0xFF) }
        fun u32(v: Int) {
            out.write((v ushr 24) and 0xFF)
            out.write((v ushr 16) and 0xFF)
            out.write((v ushr 8) and 0xFF)
            out.write(v and 0xFF)
        }
        fun u64(v: Long) { for (sh in 56 downTo 0 step 8) out.write(((v ushr sh) and 0xFFL).toInt()) }
        fun bytes16(b: ByteArray) { u16(b.size); out.write(b) }

        u16(declaredCount)
        if (declaredCount == 1) {
            bytes16(paneId.toByteArray(Charsets.UTF_8))
            bytes16(title.toByteArray(Charsets.UTF_8))
            bytes16(cwd.toByteArray(Charsets.UTF_8))
            u16(cols)
            u16(rows)
            out.write(promptState)
            out.write(leaseHolder)
            u64(leaseEpoch)
            out.write(aliveByte)
            bytes16(tabIdBytes)
            bytes16(tabTitleBytes)
            u32(tabIndex.toInt())
            bytes16(fgProcBytes)
        }
        out.write(trailingBytes)
        val payload = out.toByteArray()
        val frame = ByteBuffer.allocate(5 + payload.size).order(ByteOrder.BIG_ENDIAN)
        frame.put(WireFrameCodec.TYPE_WORKSPACE_STATE.toByte())
        frame.putInt(payload.size)
        frame.put(payload)
        return frame.array()
    }

    @Test
    fun workspaceStateRoundTripsWithTabFieldsUnsignedTabIndexAndFourByteUtf8() {
        val panes = listOf(
            PaneSummary(
                paneId = pane1,
                title = "ghostty-union",
                cwd = "/home/ak/projects/ghostty-union",
                cols = 120,
                rows = 40,
                promptState = PromptState.WAITING_FOR_INPUT,
                leaseHolder = LeaseHolder.MOBILE,
                leaseEpoch = 42L,
                alive = true,
                tabId = "tab-α",
                tabTitle = "Dev 🚀 \uDB80\uDE4B",
                tabIndex = 0x8000_0000u,
                foregroundProcess = "agy"
            ),
            PaneSummary(
                paneId = pane2,
                title = "shell",
                cwd = "/tmp",
                cols = 80,
                rows = 24,
                promptState = PromptState.RUNNING,
                leaseHolder = LeaseHolder.DESKTOP,
                leaseEpoch = 9L,
                alive = false,
                tabId = "default",
                tabTitle = "Terminal",
                tabIndex = UInt.MAX_VALUE,
                foregroundProcess = ""
            )
        )

        val encoded = WireFrameCodec.encodeWorkspaceState(panes).getOrThrow()
        val decoded = WireFrameCodec.decode(encoded).getOrThrow() as RemoteWireFrame.WorkspaceState
        assertEquals(panes, decoded.panes)
        assertEquals(0x8000_0000u, decoded.panes[0].tabIndex)
        assertEquals(UInt.MAX_VALUE, decoded.panes[1].tabIndex)
        assertEquals("agy", decoded.panes[0].foregroundProcess)

        // Exact byte-for-byte parity with manual wire serializer
        val singlePane = PaneSummary(
            paneId = pane1,
            title = "zsh",
            cwd = "/home/ak",
            cols = 80,
            rows = 24,
            promptState = PromptState.WAITING_FOR_INPUT,
            leaseHolder = LeaseHolder.MOBILE,
            leaseEpoch = 7L,
            alive = true,
            tabId = "tab-1",
            tabTitle = "Backend",
            tabIndex = 3u,
            foregroundProcess = "agy"
        )
        assertArrayEquals(
            buildRawWorkspaceState(),
            WireFrameCodec.encodeWorkspaceState(listOf(singlePane)).getOrThrow()
        )

        // Empty 0-pane workspace round-trips cleanly
        val emptyEnc = WireFrameCodec.encodeWorkspaceState(emptyList()).getOrThrow()
        val emptyDec = WireFrameCodec.decode(emptyEnc).getOrThrow() as RemoteWireFrame.WorkspaceState
        assertTrue(emptyDec.panes.isEmpty())
    }

    @Test
    fun enforcesExactFieldByteCapsOnBothEncodeAndDecode() {
        val maxPane = PaneSummary(
            paneId = pane1,
            title = "t".repeat(WireUtf8.MAX_TITLE_BYTES),
            cwd = "c".repeat(WireUtf8.MAX_PATH_BYTES),
            cols = 80,
            rows = 24,
            promptState = PromptState.RUNNING,
            leaseHolder = LeaseHolder.DESKTOP,
            leaseEpoch = 1L,
            alive = true,
            tabId = "i".repeat(64),
            tabTitle = "x".repeat(512),
            tabIndex = 10u,
            foregroundProcess = "p".repeat(128)
        )
        val okBytes = WireFrameCodec.encodeWorkspaceState(listOf(maxPane)).getOrThrow()
        val okDecoded = WireFrameCodec.decode(okBytes).getOrThrow() as RemoteWireFrame.WorkspaceState
        assertEquals(listOf(maxPane), okDecoded.panes)

        // Encode rejects +1 byte over cap (including multi-byte UTF-8 byte counts)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(maxPane.copy(tabId = "i".repeat(65)))).isFailure)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(maxPane.copy(tabTitle = "x".repeat(513)))).isFailure)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(maxPane.copy(foregroundProcess = "p".repeat(129)))).isFailure)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(maxPane.copy(tabTitle = "🚀".repeat(128)))).isSuccess)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(maxPane.copy(tabTitle = "🚀".repeat(129)))).isFailure)

        // Decode rejects +1 byte over cap on raw frames
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(tabIdBytes = ByteArray(65) { 'a'.code.toByte() })).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(tabTitleBytes = ByteArray(513) { 'b'.code.toByte() })).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(fgProcBytes = ByteArray(129) { 'c'.code.toByte() })).isFailure)
    }

    @Test
    fun rejectsStrictRfc3629InvalidUtf8VectorsAcrossAllNewFieldsWithoutReplacement() {
        val invalidVectors = listOf(
            byteArrayOf(0x80.toByte()), // stray continuation
            byteArrayOf(0xBF.toByte()), // stray continuation
            byteArrayOf(0xC0.toByte(), 0xAF.toByte()), // overlong '/'
            byteArrayOf(0xC1.toByte(), 0xBF.toByte()), // overlong 2-byte
            byteArrayOf(0xE0.toByte(), 0x80.toByte(), 0xAF.toByte()), // overlong 3-byte
            byteArrayOf(0xE0.toByte(), 0x9F.toByte(), 0xBF.toByte()), // overlong 3-byte boundary
            byteArrayOf(0xED.toByte(), 0xA0.toByte(), 0x80.toByte()), // UTF-16 high surrogate U+D800
            byteArrayOf(0xED.toByte(), 0xBF.toByte(), 0xBF.toByte()), // UTF-16 low surrogate U+DFFF
            byteArrayOf(0xF0.toByte(), 0x80.toByte(), 0x80.toByte(), 0xAF.toByte()), // overlong 4-byte
            byteArrayOf(0xF4.toByte(), 0x90.toByte(), 0x80.toByte(), 0x80.toByte()), // > U+10FFFF
            byteArrayOf(0xF5.toByte(), 0x80.toByte(), 0x80.toByte(), 0x80.toByte()), // invalid lead > F4
            byteArrayOf(0xC2.toByte()), // truncated 2-byte
            byteArrayOf(0xE2.toByte(), 0x82.toByte()), // truncated 3-byte
            byteArrayOf(0xF0.toByte(), 0x9F.toByte(), 0x9A.toByte()), // truncated 4-byte
            byteArrayOf(0xFF.toByte()) // invalid byte
        )

        for (bad in invalidVectors) {
            assertFalse(WireUtf8.isValidUtf8(bad))
            assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(tabIdBytes = bad)).isFailure)
            assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(tabTitleBytes = bad)).isFailure)
            assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(fgProcBytes = bad)).isFailure)
        }

        // Encode must reject lone UTF-16 surrogates instead of replacing with '?'
        val loneSurrogate = "\uD800"
        val base = PaneSummary(pane1, "t", "/", 80, 24, PromptState.UNKNOWN, LeaseHolder.NONE, 0L, true)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(base.copy(tabId = loneSurrogate))).isFailure)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(base.copy(tabTitle = loneSurrogate))).isFailure)
        assertTrue(WireFrameCodec.encodeWorkspaceState(listOf(base.copy(foregroundProcess = loneSurrogate))).isFailure)
    }

    @Test
    fun rejectsTruncationTrailingBytesInvalidEnumsCountAndLocalIpc0x86() {
        val valid = buildRawWorkspaceState()
        assertTrue(WireFrameCodec.decode(valid).isSuccess)

        // Exhaustive byte-by-byte truncation (both raw and with patched header length)
        for (cut in 0 until valid.size) {
            val truncatedRaw = valid.copyOf(cut)
            assertTrue("raw cut=$cut should fail", WireFrameCodec.decode(truncatedRaw).isFailure)
            if (cut >= 5) {
                val patched = truncatedRaw.copyOf()
                val newLen = cut - 5
                patched[1] = ((newLen ushr 24) and 0xFF).toByte()
                patched[2] = ((newLen ushr 16) and 0xFF).toByte()
                patched[3] = ((newLen ushr 8) and 0xFF).toByte()
                patched[4] = (newLen and 0xFF).toByte()
                assertTrue("patched cut=$cut should fail", WireFrameCodec.decode(patched).isFailure)
            }
        }

        // Trailing bytes inside payload and after frame
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(trailingBytes = byteArrayOf(0x00))).isFailure)
        assertTrue(WireFrameCodec.decode(valid + byteArrayOf(0x00)).isFailure)

        // Invalid boolean / enum / UUID / pane count > 1024
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(aliveByte = 2)).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(promptState = 3)).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(leaseHolder = 3)).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(paneId = "NOT-A-CANONICAL-UUID")).isFailure)
        assertTrue(WireFrameCodec.decode(buildRawWorkspaceState(declaredCount = 1025)).isFailure)

        // Local-only 0x86 (LocalWorkspaceLayout) must be rejected fail-closed on WAN
        assertFalse(WireFrameCodec.isRemoteWireFrameType(0x86))
        val localLayout = byteArrayOf(0x86.toByte(), 0, 0, 0, 2, 0, 0)
        val localRes = WireFrameCodec.decode(localLayout)
        assertTrue(localRes.isFailure)
        assertTrue(localRes.exceptionOrNull() is SecurityException)
    }

    @Test
    fun roundTripsPaneManageFrame0x10AndRejectsMalformedVariants() {
        val uuid = "123e4567-e89b-12d3-a456-426614174000"
        val cases = listOf(
            com.ghosttyunion.android.network.RemoteWireFrame.PaneManage(
                WireFrameCodec.PANE_MANAGE_OP_CREATE_TAB, "", 100, 32, false
            ),
            com.ghosttyunion.android.network.RemoteWireFrame.PaneManage(
                WireFrameCodec.PANE_MANAGE_OP_SPLIT_PANE, uuid, 80, 24, true
            ),
            com.ghosttyunion.android.network.RemoteWireFrame.PaneManage(
                WireFrameCodec.PANE_MANAGE_OP_CLOSE_EXITED, uuid, 80, 24, false
            )
        )
        for (c in cases) {
            val enc = WireFrameCodec.encode(c).getOrThrow()
            assertEquals(WireFrameCodec.TYPE_PANE_MANAGE, enc[0].toInt() and 0xFF)
            val dec = WireFrameCodec.decode(enc).getOrThrow()
            assertEquals(c, dec)
        }
        assertTrue(
            WireFrameCodec.encode(
                com.ghosttyunion.android.network.RemoteWireFrame.PaneManage(
                    WireFrameCodec.PANE_MANAGE_OP_CREATE_TAB, uuid, 80, 24, false
                )
            ).isFailure
        )
        assertTrue(
            WireFrameCodec.encode(
                com.ghosttyunion.android.network.RemoteWireFrame.PaneManage(
                    WireFrameCodec.PANE_MANAGE_OP_SPLIT_PANE, "", 80, 24, false
                )
            ).isFailure
        )
    }
}
