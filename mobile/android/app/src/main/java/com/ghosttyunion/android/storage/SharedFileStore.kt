package com.ghosttyunion.android.storage

import android.content.Context

interface SharedFileStore {
    fun saveAndOpen(filename: String, mimeType: String, bytes: ByteArray): Result<Boolean>
    fun wipeAll()
}

class AndroidSharedFileStore(
    context: Context,
    private val runOnMain: (Runnable) -> Unit,
    private val onOpenFailed: () -> Unit = {}
) : SharedFileStore {
    private val appContext = context.applicationContext

    override fun saveAndOpen(filename: String, mimeType: String, bytes: ByteArray): Result<Boolean> {
        val saved = try {
            SharedFileCache.writeFile(appContext, filename, bytes)
        } catch (e: Exception) {
            return Result.failure(e)
        }
        runOnMain(
            Runnable {
                if (!SharedFileCache.openInExternalApp(appContext, saved, mimeType)) {
                    onOpenFailed()
                }
            }
        )
        return Result.success(true)
    }

    override fun wipeAll() {
        SharedFileCache.wipeAll(appContext)
    }
}
