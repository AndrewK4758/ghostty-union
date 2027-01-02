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

interface UiPrefStore : BooleanPrefStore {
    fun getInt(key: String, defaultValue: Int): Int
    fun putInt(key: String, value: Int)
    fun getFloat(key: String, defaultValue: Float): Float
    fun putFloat(key: String, value: Float)
    fun getString(key: String, defaultValue: String): String = defaultValue
    fun putString(key: String, value: String) {}
}

class SharedPreferencesBooleanStore(
    private val prefs: SharedPreferences
) : UiPrefStore {
    override fun getBoolean(key: String, defaultValue: Boolean): Boolean =
        prefs.getBoolean(key, defaultValue)

    override fun putBoolean(key: String, value: Boolean) {
        prefs.edit().putBoolean(key, value).apply()
    }

    override fun getInt(key: String, defaultValue: Int): Int =
        prefs.getInt(key, defaultValue)

    override fun putInt(key: String, value: Int) {
        prefs.edit().putInt(key, value).apply()
    }

    override fun getFloat(key: String, defaultValue: Float): Float =
        prefs.getFloat(key, defaultValue)

    override fun putFloat(key: String, value: Float) {
        prefs.edit().putFloat(key, value).apply()
    }

    override fun getString(key: String, defaultValue: String): String =
        prefs.getString(key, defaultValue) ?: defaultValue

    override fun putString(key: String, value: String) {
        prefs.edit().putString(key, value).apply()
    }
}

enum class AccessoryBarMode(val prefValue: String) {
    KEYS("keys"),
    ARROWS("arrows");

    companion object {
        fun fromPref(raw: String): AccessoryBarMode =
            if (raw.equals(ARROWS.prefValue, ignoreCase = true)) ARROWS else KEYS
    }
}

data class TerminalDisplaySettings(
    val fitWidth: Boolean = MobileUiPreferences.DEFAULT_FIT_WIDTH,
    val minColumns: Int = MobileUiPreferences.DEFAULT_MIN_COLUMNS,
    val fontSizeDp: Float = MobileUiPreferences.DEFAULT_FONT_SIZE_DP
)

data class NotificationSettings(
    val notificationsEnabled: Boolean = MobileUiPreferences.DEFAULT_NOTIFICATIONS_ENABLED,
    val notifyActionFinished: Boolean = MobileUiPreferences.DEFAULT_NOTIFY_ACTION_FINISHED,
    val notifyNeedsAttention: Boolean = MobileUiPreferences.DEFAULT_NOTIFY_NEEDS_ATTENTION,
    val keepAlertsOnScreenOff: Boolean = MobileUiPreferences.DEFAULT_KEEP_ALERTS_ON_SCREEN_OFF
)

/**
 * Dedicated non-sensitive SharedPreferences wrapper for mobile UI toggles and display layout.
 * Never stores pairing secrets, Noise keys, relay tokens, or paired host profiles.
 */
class MobileUiPreferences(
    private val store: UiPrefStore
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

    fun fitWidth(): Boolean =
        store.getBoolean(KEY_FIT_WIDTH, DEFAULT_FIT_WIDTH)

    fun setFitWidth(fitWidth: Boolean) {
        store.putBoolean(KEY_FIT_WIDTH, fitWidth)
    }

    fun minColumns(): Int =
        sanitizeMinColumns(store.getInt(KEY_MIN_COLUMNS, DEFAULT_MIN_COLUMNS))

    fun setMinColumns(cols: Int) {
        store.putInt(KEY_MIN_COLUMNS, sanitizeMinColumns(cols))
    }

    fun fontSizeDp(): Float =
        clampFontSizeDp(store.getFloat(KEY_FONT_SIZE_DP, DEFAULT_FONT_SIZE_DP))

    fun setFontSizeDp(sizeDp: Float) {
        store.putFloat(KEY_FONT_SIZE_DP, clampFontSizeDp(sizeDp))
    }

    fun bufferedPromptMode(): Boolean =
        store.getBoolean(KEY_BUFFERED_PROMPT_MODE, DEFAULT_BUFFERED_PROMPT_MODE)

    fun setBufferedPromptMode(enabled: Boolean) {
        store.putBoolean(KEY_BUFFERED_PROMPT_MODE, enabled)
    }

    fun quickKeyStripRaw(): String =
        store.getString(KEY_QUICK_KEY_STRIP, "")

    fun setQuickKeyStripRaw(serialized: String) {
        store.putString(KEY_QUICK_KEY_STRIP, serialized)
    }

    fun commandHistoryRaw(): String =
        store.getString(KEY_COMMAND_HISTORY, "")

    fun setCommandHistoryRaw(serialized: String) {
        store.putString(KEY_COMMAND_HISTORY, serialized)
    }

    fun recordCommandHistory(): Boolean =
        store.getBoolean(KEY_RECORD_COMMAND_HISTORY, DEFAULT_RECORD_COMMAND_HISTORY)

    fun setRecordCommandHistory(enabled: Boolean) {
        store.putBoolean(KEY_RECORD_COMMAND_HISTORY, enabled)
    }

    fun pinnedArrows(): Boolean =
        store.getBoolean(KEY_PINNED_ARROWS, DEFAULT_PINNED_ARROWS)

    fun setPinnedArrows(enabled: Boolean) {
        store.putBoolean(KEY_PINNED_ARROWS, enabled)
    }

    fun accessoryBarMode(): AccessoryBarMode =
        AccessoryBarMode.fromPref(store.getString(KEY_ACCESSORY_BAR_MODE, AccessoryBarMode.KEYS.prefValue))

    fun setAccessoryBarMode(mode: AccessoryBarMode) {
        store.putString(KEY_ACCESSORY_BAR_MODE, mode.prefValue)
    }

    fun displaySettings(): TerminalDisplaySettings = TerminalDisplaySettings(
        fitWidth = fitWidth(),
        minColumns = minColumns(),
        fontSizeDp = fontSizeDp()
    )

    fun notificationsEnabled(): Boolean =
        store.getBoolean(KEY_NOTIFICATIONS_ENABLED, DEFAULT_NOTIFICATIONS_ENABLED)

    fun setNotificationsEnabled(enabled: Boolean) {
        store.putBoolean(KEY_NOTIFICATIONS_ENABLED, enabled)
    }

    fun notifyActionFinished(): Boolean =
        store.getBoolean(KEY_NOTIFY_ACTION_FINISHED, DEFAULT_NOTIFY_ACTION_FINISHED)

    fun setNotifyActionFinished(enabled: Boolean) {
        store.putBoolean(KEY_NOTIFY_ACTION_FINISHED, enabled)
    }

    fun notifyNeedsAttention(): Boolean =
        store.getBoolean(KEY_NOTIFY_NEEDS_ATTENTION, DEFAULT_NOTIFY_NEEDS_ATTENTION)

    fun setNotifyNeedsAttention(enabled: Boolean) {
        store.putBoolean(KEY_NOTIFY_NEEDS_ATTENTION, enabled)
    }

    fun keepAlertsOnScreenOff(): Boolean =
        store.getBoolean(KEY_KEEP_ALERTS_ON_SCREEN_OFF, DEFAULT_KEEP_ALERTS_ON_SCREEN_OFF)

    fun setKeepAlertsOnScreenOff(enabled: Boolean) {
        store.putBoolean(KEY_KEEP_ALERTS_ON_SCREEN_OFF, enabled)
    }

    fun notificationSettings(): NotificationSettings = NotificationSettings(
        notificationsEnabled = notificationsEnabled(),
        notifyActionFinished = notifyActionFinished(),
        notifyNeedsAttention = notifyNeedsAttention(),
        keepAlertsOnScreenOff = keepAlertsOnScreenOff()
    )

    companion object {
        const val PREFS_NAME = "ghostty_union_ui_prefs"
        const val KEY_ALLOW_SCREENSHOTS = "allow_screenshots"
        const val DEFAULT_ALLOW_SCREENSHOTS = false

        const val KEY_FIT_WIDTH = "terminal_fit_width"
        const val DEFAULT_FIT_WIDTH = true

        const val KEY_MIN_COLUMNS = "terminal_min_columns"
        const val DEFAULT_MIN_COLUMNS = 80
        val MIN_COLUMN_OPTIONS: List<Int> = listOf(0, 80, 100, 120)

        const val KEY_FONT_SIZE_DP = "terminal_font_size_dp"
        const val DEFAULT_FONT_SIZE_DP = 11f
        const val MIN_FONT_SIZE_DP = 6f
        const val MAX_FONT_SIZE_DP = 20f

        const val KEY_BUFFERED_PROMPT_MODE = "input_buffered_prompt_mode"
        const val DEFAULT_BUFFERED_PROMPT_MODE = true

        const val KEY_QUICK_KEY_STRIP = "input_quick_key_strip_v1"

        const val KEY_COMMAND_HISTORY = "input_command_history_v1"
        const val KEY_RECORD_COMMAND_HISTORY = "input_record_command_history"
        const val DEFAULT_RECORD_COMMAND_HISTORY = true

        const val KEY_PINNED_ARROWS = "input_pinned_arrows"
        const val DEFAULT_PINNED_ARROWS = true
        const val KEY_ACCESSORY_BAR_MODE = "input_accessory_bar_mode_v1"

        const val KEY_NOTIFICATIONS_ENABLED = "notify_enabled_v1"
        const val DEFAULT_NOTIFICATIONS_ENABLED = true
        const val KEY_NOTIFY_ACTION_FINISHED = "notify_action_finished_v1"
        const val DEFAULT_NOTIFY_ACTION_FINISHED = true
        const val KEY_NOTIFY_NEEDS_ATTENTION = "notify_needs_attention_v1"
        const val DEFAULT_NOTIFY_NEEDS_ATTENTION = true
        const val KEY_KEEP_ALERTS_ON_SCREEN_OFF = "notify_keep_alerts_screen_off_v1"
        const val DEFAULT_KEEP_ALERTS_ON_SCREEN_OFF = false

        fun sanitizeMinColumns(cols: Int): Int =
            if (cols in MIN_COLUMN_OPTIONS) cols else DEFAULT_MIN_COLUMNS

        fun clampFontSizeDp(sizeDp: Float): Float =
            if (!sizeDp.isFinite()) DEFAULT_FONT_SIZE_DP
            else sizeDp.coerceIn(MIN_FONT_SIZE_DP, MAX_FONT_SIZE_DP)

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
