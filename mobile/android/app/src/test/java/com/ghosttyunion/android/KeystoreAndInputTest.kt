package com.ghosttyunion.android

import com.ghosttyunion.android.input.AccessoryKey
import com.ghosttyunion.android.input.StickyCtrlState
import com.ghosttyunion.android.input.TerminalKeyEncoder
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.model.PairedHostProfile
import com.ghosttyunion.android.model.TerminalRenderFrame
import com.ghosttyunion.android.network.WireFrameCodec
import com.ghosttyunion.android.storage.DeviceKeystoreStore
import com.ghosttyunion.android.storage.KeystoreCryptoEngine
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.file.Files
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.spec.GCMParameterSpec

class KeystoreAndInputTest {

    @get:Rule
    val tempFolder = TemporaryFolder()

    private class JvmAesGcmEngine : KeystoreCryptoEngine {
        private val key = KeyGenerator.getInstance("AES").apply { init(256) }.generateKey()
        private val rng = SecureRandom()

        override fun encrypt(plaintext: ByteArray): ByteArray {
            val iv = ByteArray(12).also { rng.nextBytes(it) }
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.ENCRYPT_MODE, key, GCMParameterSpec(128, iv))
            val enc = cipher.doFinal(plaintext)
            return byteArrayOf(0x01) + iv + enc
        }

        override fun decrypt(ciphertext: ByteArray): ByteArray {
            require(ciphertext.size >= 29 && ciphertext[0] == 0x01.toByte())
            val iv = ciphertext.copyOfRange(1, 13)
            val body = ciphertext.copyOfRange(13, ciphertext.size)
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, iv))
            return cipher.doFinal(body)
        }
    }

    @Test
    fun keystoreStoreEncryptsAtRestDetectsTamperAndRedactsToString() {
        val events = ArrayList<ObservabilityEvent>()
        val file = File(tempFolder.root, "paired_hosts.enc")
        val store = DeviceKeystoreStore(file, JvmAesGcmEngine()) { events.add(it) }

        val profile = PairedHostProfile(
            hostId = "host-alpha",
            hostName = "Studio Box",
            relayUrl = "wss://relay.example.com",
            admitHex64 = "deadbeef".repeat(8),
            hostStaticPubB64Url = "A".repeat(43),
            roomSecretB64Url = "B".repeat(43),
            clientPrivateKeyB64Url = "C".repeat(43),
            clientPublicKeyB64Url = "D".repeat(43),
            pairedAtUtcSec = 1_700_000_000L
        )

        // toString() must never expose secret fields.
        val str = profile.toString()
        assertFalse(str.contains(profile.admitHex64))
        assertFalse(str.contains(profile.roomSecretB64Url))
        assertFalse(str.contains(profile.clientPrivateKeyB64Url))

        assertTrue(store.saveProfile(profile).isSuccess)
        val rawDisk = file.readBytes()
        val rawDiskStr = String(rawDisk, Charsets.ISO_8859_1)
        assertFalse(rawDiskStr.contains(profile.admitHex64))
        assertFalse(rawDiskStr.contains(profile.roomSecretB64Url))
        assertFalse(rawDiskStr.contains(profile.clientPrivateKeyB64Url))
        assertFalse(rawDiskStr.contains("relay.example.com"))

        val loaded = store.loadProfiles().getOrThrow()
        assertEquals(listOf(profile), loaded)

        // Saving profile with same hostStaticPubB64Url deduplicates and preserves directEndpoint.
        val updatedWithDirect = profile.copy(directEndpoint = "192.168.50.10:39471")
        assertTrue(store.saveProfile(updatedWithDirect).isSuccess)
        val repairSameKey = profile.copy(hostId = "host-alpha-new", directEndpoint = "")
        assertTrue(store.saveProfile(repairSameKey).isSuccess)
        val afterDedup = store.loadProfiles().getOrThrow()
        assertEquals(1, afterDedup.size)
        assertEquals("host-alpha-new", afterDedup[0].hostId)
        assertEquals("192.168.50.10:39471", afterDedup[0].directEndpoint)

        // v1 (9-field) payload decodes seamlessly with empty directEndpoint.
        val v1Raw = "v1\n" + listOf(
            "h1", "Box", "wss://relay.example.com", "a".repeat(64),
            "A".repeat(43), "B".repeat(43), "C".repeat(43), "D".repeat(43), "1700000000"
        ).joinToString(separator = "") { "${it.length}:$it|" } + "\n"
        val v1Decoded = DeviceKeystoreStore.decodeProfiles(v1Raw)
        assertEquals(1, v1Decoded.size)
        assertEquals("", v1Decoded[0].directEndpoint)

        // Flip 1 byte in ciphertext -> GCM authentication must fail closed and emit DELTA_AUDIT_GAP.
        rawDisk[rawDisk.lastIndex] = (rawDisk[rawDisk.lastIndex].toInt() xor 0x01).toByte()
        file.writeBytes(rawDisk)
        assertTrue(store.loadProfiles().isFailure)
        assertTrue(events.any { it.seamType == ObservabilitySeamType.DELTA_AUDIT_GAP && it.eventName == "handoff.store.commit_failed" })
    }

    @Test
    fun terminalKeyEncoderHandlesStickyCtrlArrowsAndMultilineComposer() {
        val enc = TerminalKeyEncoder()
        assertArrayEquals(byteArrayOf(0x1B), enc.encodeAccessory(AccessoryKey.ESC))
        assertArrayEquals(byteArrayOf(0x09), enc.encodeAccessory(AccessoryKey.TAB))
        assertArrayEquals("\u001B[A".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_UP))
        assertArrayEquals("\u001B[B".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_DOWN))
        assertArrayEquals("\u001B[C".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_RIGHT))
        assertArrayEquals("\u001B[D".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_LEFT))
        assertArrayEquals("\u001BOA".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_UP, appCursorKeys = true))
        assertArrayEquals("\u001BOB".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_DOWN, appCursorKeys = true))
        assertArrayEquals("\u001BOC".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_RIGHT, appCursorKeys = true))
        assertArrayEquals("\u001BOD".toByteArray(), enc.encodeAccessory(AccessoryKey.ARROW_LEFT, appCursorKeys = true))

        // Single-tap Ctrl arms once and auto-disarms after 'c' -> 0x03.
        assertEquals(StickyCtrlState.ARMED_ONCE, enc.tapCtrl())
        assertArrayEquals(byteArrayOf(0x03), enc.encodeTextInput("c"))
        assertEquals(StickyCtrlState.OFF, enc.ctrlState)
        assertArrayEquals("d".toByteArray(), enc.encodeTextInput("d"))

        // Double-tap locks Ctrl until toggled off.
        assertEquals(StickyCtrlState.LOCKED, enc.tapCtrl(doubleTap = true))
        assertArrayEquals(byteArrayOf(0x03), enc.encodeTextInput("c"))
        assertEquals(StickyCtrlState.LOCKED, enc.ctrlState)
        assertArrayEquals(byteArrayOf(0x04), enc.encodeTextInput("d"))
        assertEquals(StickyCtrlState.OFF, enc.tapCtrl())

        // Multiline prompt composer wraps multiline prompts in bracketed paste + CR and strips ESC/NUL.
        val multi = String(enc.encodePromptComposerSubmit("line one\nline two"))
        assertEquals("\u001B[200~line one\nline two\u001B[201~\r", multi)
        assertEquals("single prompt\r", String(enc.encodePromptComposerSubmit("single prompt")))
        val breakoutAttempt = String(enc.encodePromptComposerSubmit("hi\u001B[201~evil\nnext"))
        assertEquals("\u001B[200~hi[201~evil\nnext\u001B[201~\r", breakoutAttempt)

        // Pinch-to-zoom font clamping & grid dimension calculation.
        assertEquals(10f, TerminalKeyEncoder.clampFontSizeSp(4f))
        assertEquals(24f, TerminalKeyEncoder.clampFontSizeSp(40f))
        val (cols, rows) = TerminalKeyEncoder.computeGridDimensions(1080f, 1920f, 20f, 40f)
        assertEquals(54, cols)
        assertEquals(48, rows)
    }

    @Test
    fun wireCodecRejectsLocalIpcFramesOnWanAndDecodesRenderFrame() {
        assertTrue(WireFrameCodec.isRemoteWireFrameType(0x01))
        assertTrue(WireFrameCodec.isRemoteWireFrameType(0x0F))
        assertTrue(WireFrameCodec.isRemoteWireFrameType(0x10))
        assertFalse(WireFrameCodec.isRemoteWireFrameType(0x80))
        assertFalse(WireFrameCodec.isRemoteWireFrameType(0x83))
        assertTrue(WireFrameCodec.decode(byteArrayOf(0x83.toByte(), 0, 0, 0, 0)).isFailure)

        // Binary render frame matching TerminalRenderPacker.cpp
        val glyph = "A".toByteArray(Charsets.UTF_8)
        val bb = ByteBuffer.allocate(28 + 16 + glyph.size).order(ByteOrder.LITTLE_ENDIAN)
        bb.putShort(60).putShort(20)
        bb.putInt(0xFF111318.toInt()).putInt(0xFFE6E9EF.toInt()).putInt(0xFFF5A97F.toInt())
        bb.putShort(5).putShort(2).put(1).put(0).putShort(0)
        bb.putInt(1) // 1 cell
        bb.putShort(2).putShort(4).put(1).put(0x01) // row=2, col=4, span=1, bold
        bb.putInt(0xFF00FF00.toInt()).putInt(0xFF111318.toInt())
        bb.putShort(glyph.size.toShort()).put(glyph)

        val frame = TerminalRenderFrame.decode(bb.array())
        assertEquals(60, frame.cols)
        assertEquals(20, frame.rows)
        assertEquals(5, frame.cursorX)
        assertEquals(2, frame.cursorY)
        assertEquals(1, frame.cells.size)
        assertEquals("A", frame.cells[0].text)
        assertTrue(frame.cells[0].isBold)
    }

    @Test
    fun keystoreStoreRefusesSymlinkTargetFailClosed() {
        val events = ArrayList<ObservabilityEvent>()
        val target = File(tempFolder.root, "real_target.enc").apply { writeText("decoy") }
        val link = File(tempFolder.root, "paired_hosts_link.enc")
        Files.createSymbolicLink(link.toPath(), target.toPath())

        val store = DeviceKeystoreStore(link, JvmAesGcmEngine()) { events.add(it) }
        assertTrue(store.loadProfiles().isFailure)
        val profile = PairedHostProfile(
            hostId = "h1",
            hostName = "box",
            relayUrl = "wss://relay.example.com",
            admitHex64 = "0".repeat(64),
            hostStaticPubB64Url = "A".repeat(43),
            roomSecretB64Url = "B".repeat(43),
            clientPrivateKeyB64Url = "C".repeat(43),
            clientPublicKeyB64Url = "D".repeat(43),
            pairedAtUtcSec = 100L
        )
        assertTrue(store.saveProfile(profile).isFailure)
        assertTrue(
            events.any {
                it.seamType == ObservabilitySeamType.DELTA_AUDIT_GAP && it.detail == "store_file_is_symlink"
            }
        )
    }
}
