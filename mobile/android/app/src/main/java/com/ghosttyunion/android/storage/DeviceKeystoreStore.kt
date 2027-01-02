package com.ghosttyunion.android.storage

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import com.ghosttyunion.android.model.ObservabilityEvent
import com.ghosttyunion.android.model.ObservabilitySeamType
import com.ghosttyunion.android.model.PairedHostProfile
import java.io.File
import java.io.FileOutputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

interface KeystoreCryptoEngine {
    fun encrypt(plaintext: ByteArray): ByteArray
    fun decrypt(ciphertext: ByteArray): ByteArray
}

class AndroidKeystoreCryptoEngine(
    private val keyAlias: String = "ghostty_union_host_store_v1"
) : KeystoreCryptoEngine {
    private val transformation = "AES/GCM/NoPadding"

    private fun getOrCreateKey(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        val existing = ks.getKey(keyAlias, null) as? SecretKey
        if (existing != null) return existing

        val gen = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
        val spec = KeyGenParameterSpec.Builder(
            keyAlias,
            KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT
        )
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .setRandomizedEncryptionRequired(true)
            .build()
        gen.init(spec)
        return gen.generateKey()
    }

    override fun encrypt(plaintext: ByteArray): ByteArray {
        val cipher = Cipher.getInstance(transformation)
        cipher.init(Cipher.ENCRYPT_MODE, getOrCreateKey())
        val iv = cipher.iv
        require(iv.size == 12) { "expected 12-byte GCM IV" }
        val enc = cipher.doFinal(plaintext)
        return ByteArray(1 + 12 + enc.size).apply {
            this[0] = FORMAT_VERSION
            System.arraycopy(iv, 0, this, 1, 12)
            System.arraycopy(enc, 0, this, 13, enc.size)
        }
    }

    override fun decrypt(ciphertext: ByteArray): ByteArray {
        if (ciphertext.size < 1 + 12 + 16 || ciphertext[0] != FORMAT_VERSION) {
            throw IllegalArgumentException("invalid encrypted store header")
        }
        val iv = ciphertext.copyOfRange(1, 13)
        val body = ciphertext.copyOfRange(13, ciphertext.size)
        val cipher = Cipher.getInstance(transformation)
        cipher.init(Cipher.DECRYPT_MODE, getOrCreateKey(), GCMParameterSpec(128, iv))
        return cipher.doFinal(body)
    }

    companion object {
        const val FORMAT_VERSION: Byte = 0x01
    }
}

class DeviceKeystoreStore(
    private val storeFile: File,
    private val crypto: KeystoreCryptoEngine,
    private val onEvent: (ObservabilityEvent) -> Unit = {}
) : HostProfileStore {
    @Synchronized
    override fun loadProfiles(): Result<List<PairedHostProfile>> {
        if (Files.isSymbolicLink(storeFile.toPath())) {
            emitStoreFailure("store_file_is_symlink")
            return Result.failure(SecurityException("profile store must not be a symlink"))
        }
        if (!storeFile.exists()) return Result.success(emptyList())
        return try {
            if (storeFile.length() > MAX_STORE_BYTES) {
                emitStoreFailure("store_file_too_large")
                return Result.failure(IllegalStateException("encrypted profile store exceeds limit"))
            }
            val raw = storeFile.readBytes()
            val plain = crypto.decrypt(raw)
            val parsed = try {
                decodeProfiles(String(plain, Charsets.UTF_8))
            } finally {
                plain.fill(0)
            }
            Result.success(parsed)
        } catch (e: Exception) {
            emitStoreFailure("keystore_decrypt_failed")
            Result.failure(IllegalStateException("failed to decrypt host profiles", e))
        }
    }

    @Synchronized
    override fun saveProfile(profile: PairedHostProfile): Result<Unit> {
        val current = loadProfiles().getOrElse { return Result.failure(it) }
        val priorMatch = current.firstOrNull {
            it.hostId == profile.hostId ||
                (profile.hostStaticPubB64Url.isNotEmpty() && it.hostStaticPubB64Url == profile.hostStaticPubB64Url)
        }
        val merged = if (profile.directEndpoint.isBlank() && priorMatch != null && priorMatch.directEndpoint.isNotBlank()) {
            profile.copy(directEndpoint = priorMatch.directEndpoint)
        } else {
            profile
        }
        val updated = current.filterNot {
            it.hostId == merged.hostId ||
                (merged.hostStaticPubB64Url.isNotEmpty() && it.hostStaticPubB64Url == merged.hostStaticPubB64Url)
        } + merged
        return writeProfilesAtomic(updated)
    }

    @Synchronized
    override fun updateDirectEndpoint(hostId: String, directEndpoint: String): Result<Unit> {
        val current = loadProfiles().getOrElse { return Result.failure(it) }
        if (current.none { it.hostId == hostId }) {
            return Result.failure(NoSuchElementException("unknown hostId"))
        }
        val updated = current.map {
            if (it.hostId == hostId) it.copy(directEndpoint = directEndpoint) else it
        }
        return writeProfilesAtomic(updated)
    }

    @Synchronized
    override fun removeProfile(hostId: String): Result<Unit> {
        val current = loadProfiles().getOrElse { return Result.failure(it) }
        val updated = current.filterNot { it.hostId == hostId }
        return writeProfilesAtomic(updated)
    }

    private fun writeProfilesAtomic(profiles: List<PairedHostProfile>): Result<Unit> {
        val encodedBytes = encodeProfiles(profiles).toByteArray(Charsets.UTF_8)
        return try {
            val encrypted = try {
                crypto.encrypt(encodedBytes)
            } finally {
                encodedBytes.fill(0)
            }
            val parent = storeFile.parentFile
            if (parent != null && !parent.exists()) parent.mkdirs()
            if (Files.isSymbolicLink(storeFile.toPath())) {
                emitStoreFailure("store_file_is_symlink")
                return Result.failure(SecurityException("profile store must not be a symlink"))
            }

            val tmp = File(storeFile.parentFile, "${storeFile.name}.tmp")
            if (Files.isSymbolicLink(tmp.toPath())) tmp.delete()
            FileOutputStream(tmp).use { fos ->
                fos.write(encrypted)
                fos.flush()
                fos.fd.sync()
            }
            tmp.setReadable(false, false)
            tmp.setReadable(true, true)
            tmp.setWritable(false, false)
            tmp.setWritable(true, true)
            try {
                Files.move(
                    tmp.toPath(),
                    storeFile.toPath(),
                    StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE
                )
            } catch (_: Exception) {
                if (!tmp.renameTo(storeFile)) {
                    tmp.delete()
                    emitStoreFailure("atomic_rename_failed")
                    return Result.failure(IllegalStateException("atomic store rename failed"))
                }
            }
            Result.success(Unit)
        } catch (e: Exception) {
            emitStoreFailure("keystore_encrypt_commit_failed")
            Result.failure(IllegalStateException("failed to persist encrypted profiles", e))
        }
    }

    private fun emitStoreFailure(detail: String) {
        onEvent(
            ObservabilityEvent(
                seamType = ObservabilitySeamType.DELTA_AUDIT_GAP,
                eventName = "handoff.store.commit_failed",
                detail = detail
            )
        )
    }

    companion object {
        private const val MAX_STORE_BYTES = 2 * 1024 * 1024L

        // Deterministic length-prefixed UTF-8 record format (avoids android.org.json JVM stubs).
        internal fun encodeProfiles(profiles: List<PairedHostProfile>): String {
            val sb = StringBuilder()
            sb.append("v2\n")
            for (p in profiles) {
                val fields = listOf(
                    p.hostId,
                    p.hostName,
                    p.relayUrl,
                    p.admitHex64,
                    p.hostStaticPubB64Url,
                    p.roomSecretB64Url,
                    p.clientPrivateKeyB64Url,
                    p.clientPublicKeyB64Url,
                    p.pairedAtUtcSec.toString(),
                    p.directEndpoint
                )
                for (f in fields) {
                    sb.append(f.length).append(':').append(f).append('|')
                }
                sb.append('\n')
            }
            return sb.toString()
        }

        internal fun decodeProfiles(data: String): List<PairedHostProfile> {
            val nl = data.indexOf('\n')
            if (nl < 0) throw IllegalArgumentException("unsupported profile store format")
            val header = data.substring(0, nl)
            val fieldCount = when (header) {
                "v1" -> 9
                "v2" -> 10
                else -> throw IllegalArgumentException("unsupported profile store format")
            }
            var pos = nl + 1
            val out = ArrayList<PairedHostProfile>()
            while (pos < data.length) {
                val fields = ArrayList<String>(fieldCount)
                for (idx in 0 until fieldCount) {
                    val colon = data.indexOf(':', pos)
                    if (colon <= pos) throw IllegalArgumentException("corrupt field length")
                    val len = data.substring(pos, colon).toInt()
                    val start = colon + 1
                    val end = start + len
                    if (len < 0 || end >= data.length || data[end] != '|') {
                        throw IllegalArgumentException("corrupt field delimiter")
                    }
                    fields.add(data.substring(start, end))
                    pos = end + 1
                }
                if (pos >= data.length || data[pos] != '\n') {
                    throw IllegalArgumentException("missing record newline")
                }
                pos += 1
                out.add(
                    PairedHostProfile(
                        hostId = fields[0],
                        hostName = fields[1],
                        relayUrl = fields[2],
                        admitHex64 = fields[3],
                        hostStaticPubB64Url = fields[4],
                        roomSecretB64Url = fields[5],
                        clientPrivateKeyB64Url = fields[6],
                        clientPublicKeyB64Url = fields[7],
                        pairedAtUtcSec = fields[8].toLong(),
                        directEndpoint = if (fieldCount >= 10) fields[9] else ""
                    )
                )
            }
            return out
        }
    }
}
