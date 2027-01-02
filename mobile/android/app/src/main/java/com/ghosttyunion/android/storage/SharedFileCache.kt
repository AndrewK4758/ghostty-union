package com.ghosttyunion.android.storage

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import androidx.core.content.FileProvider
import java.io.File
import java.io.FileOutputStream

object SharedFileCache {
    private const val SUBDIR = "shared_files"

    fun cacheDir(context: Context): File = File(context.cacheDir, SUBDIR)

    fun sanitizeFilename(raw: String): String {
        val base = raw.substringAfterLast('/').substringAfterLast('\\')
            .filter { it.code >= 0x20 && it.code != 0x7F }
            .trim()
        if (base.isEmpty() || base == "." || base == "..") return "file.bin"
        return base.take(255)
    }

    fun writeFile(context: Context, filename: String, bytes: ByteArray): File {
        val dir = cacheDir(context)
        if (!dir.exists()) dir.mkdirs()
        val safeName = sanitizeFilename(filename)
        val target = File(dir, safeName)
        val tmp = File(dir, "$safeName.tmp")
        FileOutputStream(tmp).use { fos ->
            fos.write(bytes)
            fos.fd.sync()
        }
        if (!tmp.renameTo(target)) {
            target.writeBytes(bytes)
            tmp.delete()
        }
        return target
    }

    fun wipeAll(context: Context) {
        try {
            val dir = cacheDir(context)
            if (dir.exists()) {
                dir.deleteRecursively()
            }
        } catch (_: Exception) {
        }
    }

    fun openInExternalApp(context: Context, file: File, mimeType: String): Boolean {
        val authority = "${context.packageName}.fileprovider"
        val uri = FileProvider.getUriForFile(context, authority, file)
        val viewIntent = Intent(Intent.ACTION_VIEW).apply {
            setDataAndType(uri, mimeType.ifBlank { "*/*" })
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        return try {
            context.startActivity(viewIntent)
            true
        } catch (_: ActivityNotFoundException) {
            try {
                val chooser = Intent.createChooser(viewIntent, file.name).apply {
                    addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                }
                context.startActivity(chooser)
                true
            } catch (_: Exception) {
                false
            }
        } catch (_: Exception) {
            false
        }
    }
}
