package com.ghosttyunion.android

import android.content.SharedPreferences
import android.view.WindowManager
import com.ghosttyunion.android.storage.MobileUiPreferences
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class MobileSettingsTest {

    private class InMemorySharedPreferences : SharedPreferences {
        val values = LinkedHashMap<String, Any?>()
        var applyCount = 0

        override fun getAll(): MutableMap<String, *> = HashMap(values)
        override fun getString(key: String?, defValue: String?): String? = values[key] as? String ?: defValue
        override fun getStringSet(key: String?, defValues: MutableSet<String>?): MutableSet<String>? = defValues
        override fun getInt(key: String?, defValue: Int): Int = values[key] as? Int ?: defValue
        override fun getLong(key: String?, defValue: Long): Long = values[key] as? Long ?: defValue
        override fun getFloat(key: String?, defValue: Float): Float = values[key] as? Float ?: defValue
        override fun getBoolean(key: String?, defValue: Boolean): Boolean = values[key] as? Boolean ?: defValue
        override fun contains(key: String?): Boolean = values.containsKey(key)
        override fun registerOnSharedPreferenceChangeListener(listener: SharedPreferences.OnSharedPreferenceChangeListener?) {}
        override fun unregisterOnSharedPreferenceChangeListener(listener: SharedPreferences.OnSharedPreferenceChangeListener?) {}

        override fun edit(): SharedPreferences.Editor = object : SharedPreferences.Editor {
            private val staged = LinkedHashMap<String, Any?>()
            private var clearAll = false

            override fun putString(key: String?, value: String?): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = value
            }
            override fun putStringSet(key: String?, values: MutableSet<String>?): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = values
            }
            override fun putInt(key: String?, value: Int): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = value
            }
            override fun putLong(key: String?, value: Long): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = value
            }
            override fun putFloat(key: String?, value: Float): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = value
            }
            override fun putBoolean(key: String?, value: Boolean): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = value
            }
            override fun remove(key: String?): SharedPreferences.Editor = apply {
                if (key != null) staged[key] = null
            }
            override fun clear(): SharedPreferences.Editor = apply { clearAll = true }
            override fun commit(): Boolean {
                apply()
                return true
            }
            override fun apply() {
                applyCount++
                if (clearAll) values.clear()
                for ((k, v) in staged) {
                    if (v == null) values.remove(k) else values[k] = v
                }
            }
        }
    }

    @Test
    fun freshPreferencesFailClosedWithAllowScreenshotsFalse() {
        val rawPrefs = InMemorySharedPreferences()
        val uiPrefs = MobileUiPreferences(rawPrefs)

        assertEquals("ghostty_union_ui_prefs", MobileUiPreferences.PREFS_NAME)
        assertEquals("allow_screenshots", MobileUiPreferences.KEY_ALLOW_SCREENSHOTS)
        assertFalse(MobileUiPreferences.DEFAULT_ALLOW_SCREENSHOTS)
        assertFalse(uiPrefs.allowScreenshots())
    }

    @Test
    fun togglingAllowScreenshotsPersistsAcrossRestarts() {
        val rawPrefs = InMemorySharedPreferences()
        val firstSession = MobileUiPreferences(rawPrefs)
        assertFalse(firstSession.allowScreenshots())

        firstSession.setAllowScreenshots(true)
        assertEquals(true, rawPrefs.values["allow_screenshots"])
        assertEquals(1, rawPrefs.applyCount)

        // Simulate fresh app restart reading the same SharedPreferences store.
        val restartedSession = MobileUiPreferences(rawPrefs)
        assertTrue(restartedSession.allowScreenshots())

        restartedSession.setAllowScreenshots(false)
        assertFalse(MobileUiPreferences(rawPrefs).allowScreenshots())
        assertEquals(2, rawPrefs.applyCount)
    }

    @Test
    fun screenshotPolicyAddsFlagSecureWhenFalseAndClearsWhenTrue() {
        val added = ArrayList<Int>()
        val cleared = ArrayList<Int>()

        MobileUiPreferences.applyScreenshotPolicy(
            allowScreenshots = false,
            addFlag = { added.add(it) },
            clearFlag = { cleared.add(it) }
        )
        assertEquals(listOf(WindowManager.LayoutParams.FLAG_SECURE), added)
        assertTrue(cleared.isEmpty())

        added.clear()
        cleared.clear()
        MobileUiPreferences.applyScreenshotPolicy(
            allowScreenshots = true,
            addFlag = { added.add(it) },
            clearFlag = { cleared.add(it) }
        )
        assertTrue(added.isEmpty())
        assertEquals(listOf(WindowManager.LayoutParams.FLAG_SECURE), cleared)
    }

    @Test
    fun quickKeyStripPersistsRoundTrip() {
        val rawPrefs = InMemorySharedPreferences()
        val uiPrefs = MobileUiPreferences(rawPrefs)
        assertEquals("", uiPrefs.quickKeyStripRaw())
        val payload = "qks1\nB|3:esc\n"
        uiPrefs.setQuickKeyStripRaw(payload)
        assertEquals(payload, MobileUiPreferences(rawPrefs).quickKeyStripRaw())
    }

    @Test
    fun displaySettingsDefaultToPortraitFitWidth80ColsAnd11DpAndPersist() {
        val rawPrefs = InMemorySharedPreferences()
        val uiPrefs = MobileUiPreferences(rawPrefs)

        assertTrue(uiPrefs.fitWidth())
        assertEquals(80, uiPrefs.minColumns())
        assertEquals(11f, uiPrefs.fontSizeDp(), 0.001f)
        assertFalse(uiPrefs.allowScreenshots())

        uiPrefs.setFitWidth(false)
        uiPrefs.setMinColumns(100)
        uiPrefs.setFontSizeDp(14.5f)

        val restarted = MobileUiPreferences(rawPrefs)
        val settings = restarted.displaySettings()
        assertFalse(settings.fitWidth)
        assertEquals(100, settings.minColumns)
        assertEquals(14.5f, settings.fontSizeDp, 0.001f)
        assertFalse(restarted.allowScreenshots())
    }

    @Test
    fun displaySettingsSanitizeInvalidMinColumnsAndClampFontSizeDp() {
        val rawPrefs = InMemorySharedPreferences()
        val uiPrefs = MobileUiPreferences(rawPrefs)

        uiPrefs.setMinColumns(42)
        assertEquals(80, uiPrefs.minColumns())
        uiPrefs.setMinColumns(0)
        assertEquals(0, uiPrefs.minColumns())
        uiPrefs.setMinColumns(120)
        assertEquals(120, uiPrefs.minColumns())

        uiPrefs.setFontSizeDp(2f)
        assertEquals(6f, uiPrefs.fontSizeDp(), 0.001f)
        uiPrefs.setFontSizeDp(40f)
        assertEquals(20f, uiPrefs.fontSizeDp(), 0.001f)
        uiPrefs.setFontSizeDp(Float.NaN)
        assertEquals(11f, uiPrefs.fontSizeDp(), 0.001f)
    }

    @Test
    fun bufferedPromptModeDefaultsTrueAndPersistsAcrossRestarts() {
        val rawPrefs = InMemorySharedPreferences()
        val uiPrefs = MobileUiPreferences(rawPrefs)

        assertEquals("input_buffered_prompt_mode", MobileUiPreferences.KEY_BUFFERED_PROMPT_MODE)
        assertTrue(MobileUiPreferences.DEFAULT_BUFFERED_PROMPT_MODE)
        assertTrue(uiPrefs.bufferedPromptMode())

        uiPrefs.setBufferedPromptMode(false)
        assertEquals(false, rawPrefs.values["input_buffered_prompt_mode"])
        assertFalse(MobileUiPreferences(rawPrefs).bufferedPromptMode())

        MobileUiPreferences(rawPrefs).setBufferedPromptMode(true)
        assertTrue(MobileUiPreferences(rawPrefs).bufferedPromptMode())
    }
}
