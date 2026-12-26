package com.ghosttyunion.android.storage

import android.content.Context
import android.content.SharedPreferences
import android.view.Window
import android.view.WindowManager

/**
 * Minimal persistence interface for non-sensitive mobile UI settings.
 */
interface BooleanPrefStore {
    fun getBoolean(key: String, defaultValue: Boolean): Boolean
    fun putBoolean(key: String, value: Boolean)
}

class SharedPreferencesBooleanStore(
    private val prefs: SharedPreferences
) : BooleanPrefStore {
    override fun getBoolean(key: String, defaultValue: Boolean): Boolean =
        prefs.getBoolean(key, defaultValue)

    override fun putBoolean(key: String, value: Boolean) {
        prefs.edit().putBoolean(key, value).apply()
    }
}

/**
 * Dedicated non-sensitive SharedPreferences wrapper for mobile UI toggles.
 * Never stores pairing secrets, Noise keys, relay tokens, or paired host profiles.
 */
class MobileUiPreferences(
    private val store: BooleanPrefStore
) {
    constructor(context: Context) : this(
        SharedPreferencesBooleanStore(
            context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        )
    )

    constructor(prefs: SharedPreferences) : this(SharedPreferencesBooleanStore(prefs))

    fun allowScreenshots(): Boolean =
        store.getBoolean(KEY_ALLOW_SCREENSHOTS, DEFAULT_ALLOW_SCREENSHOTS)

    fun setAllowScreenshots(allow: Boolean) {
        store.putBoolean(KEY_ALLOW_SCREENSHOTS, allow)
    }

    companion object {
        const val PREFS_NAME = "ghostty_union_ui_prefs"
        const val KEY_ALLOW_SCREENSHOTS = "allow_screenshots"
        const val DEFAULT_ALLOW_SCREENSHOTS = false

        fun applyScreenshotPolicy(
            allowScreenshots: Boolean,
            addFlag: (Int) -> Unit,
            clearFlag: (Int) -> Unit
        ) {
            if (allowScreenshots) {
                clearFlag(WindowManager.LayoutParams.FLAG_SECURE)
            } else {
                addFlag(WindowManager.LayoutParams.FLAG_SECURE)
            }
        }

        fun applyScreenshotPolicy(window: Window, allowScreenshots: Boolean) {
            applyScreenshotPolicy(
                allowScreenshots = allowScreenshots,
                addFlag = { flag -> window.addFlags(flag) },
                clearFlag = { flag -> window.clearFlags(flag) }
            )
        }
    }
}
