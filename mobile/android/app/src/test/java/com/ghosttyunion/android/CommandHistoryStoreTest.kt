package com.ghosttyunion.android

import com.ghosttyunion.android.input.CommandHistoryState
import com.ghosttyunion.android.storage.AccessoryBarMode
import com.ghosttyunion.android.storage.MobileUiPreferences
import com.ghosttyunion.android.storage.UiPrefStore
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class CommandHistoryStoreTest {

    private class InMemoryUiPrefStore : UiPrefStore {
        private val bools = HashMap<String, Boolean>()
        private val ints = HashMap<String, Int>()
        private val floats = HashMap<String, Float>()
        private val strings = HashMap<String, String>()

        override fun getBoolean(key: String, defaultValue: Boolean): Boolean = bools[key] ?: defaultValue
        override fun putBoolean(key: String, value: Boolean) { bools[key] = value }
        override fun getInt(key: String, defaultValue: Int): Int = ints[key] ?: defaultValue
        override fun putInt(key: String, value: Int) { ints[key] = value }
        override fun getFloat(key: String, defaultValue: Float): Float = floats[key] ?: defaultValue
        override fun putFloat(key: String, value: Float) { floats[key] = value }
        override fun getString(key: String, defaultValue: String): String = strings[key] ?: defaultValue
        override fun putString(key: String, value: String) { strings[key] = value }
    }

    @Test
    fun recordDedupsPromotesCountsAndCapsAtMaxEntries() {
        var state = CommandHistoryState()
        state = state.record("ls -la", nowUtcSec = 10)
        state = state.record("git status", nowUtcSec = 20)
        state = state.record("ls -la", nowUtcSec = 30)

        assertEquals(2, state.entries.size)
        assertEquals("ls -la", state.entries[0].command)
        assertEquals(30L, state.entries[0].lastUsedUtcSec)
        assertEquals(2, state.entries[0].useCount)
        assertEquals("git status", state.entries[1].command)

        // Blank and single-char entries are skipped.
        assertEquals(state, state.record("   "))
        assertEquals(state, state.record("y"))

        // LRU cap at 100 entries.
        var big = CommandHistoryState()
        for (i in 1..120) {
            big = big.record("command-$i", nowUtcSec = i.toLong())
        }
        assertEquals(CommandHistoryState.MAX_ENTRIES, big.entries.size)
        assertEquals("command-120", big.entries.first().command)
        assertEquals("command-21", big.entries.last().command)
    }

    @Test
    fun filtersObviousSecretsFailClosed() {
        val secrets = listOf(
            "curl -H 'Authorization: Bearer abc123' https://api.example.com",
            "mysql -u root --password=hunter2",
            "export API_TOKEN=xyz987",
            "export MY_SECRET=abc",
            "GH_TOKEN=abc gh pr list",
            "PRIVATE_KEY=deadbeef ./app",
            "MY_API_SECRET=xyz curl https://example.com",
            "echo ghp_1234567890abcdef",
            "echo github_pat_abcdef12345",
            "echo sk-test123456",
            "cat <<EOF\n-----BEGIN PRIVATE KEY-----\nabc\nEOF"
        )
        var state = CommandHistoryState()
        for (s in secrets) {
            assertTrue("Expected secret filter to catch: $s", CommandHistoryState.containsSensitiveSecret(s))
            state = state.record(s)
        }
        assertTrue(state.entries.isEmpty())

        assertFalse(CommandHistoryState.containsSensitiveSecret("docker compose up -d"))
        state = state.record("docker compose up -d")
        assertEquals(1, state.entries.size)
    }

    @Test
    fun prefixFilteringInlineSuggestionsAndMultilineCodecRoundTrip() {
        var state = CommandHistoryState()
        state = state.record("echo docker ps", nowUtcSec = 10)
        state = state.record("docker compose logs -f", nowUtcSec = 20)
        state = state.record("docker build .\n--no-cache", nowUtcSec = 30)

        // Prefix match comes before substring match.
        val filtered = state.filter("docker")
        assertEquals(
            listOf("docker build .\n--no-cache", "docker compose logs -f", "echo docker ps"),
            filtered.map { it.command }
        )

        // Inline suggestions require >= 2 chars and exclude exact draft match.
        assertTrue(state.inlineSuggestions("d").isEmpty())
        assertEquals(
            listOf("docker build .\n--no-cache", "docker compose logs -f", "echo docker ps"),
            state.inlineSuggestions("docker").map { it.command }
        )
        assertFalse(
            state.inlineSuggestions("docker compose logs -f").any { it.command == "docker compose logs -f" }
        )

        val encoded = state.encode()
        val decoded = CommandHistoryState.decode(encoded)
        assertEquals(state, decoded)

        // Corrupt input fails closed to empty history.
        assertTrue(CommandHistoryState.decode("not-valid").entries.isEmpty())
        assertTrue(CommandHistoryState.decode("ch1\n99999:short|1|1\n").entries.isEmpty())

        // Snippet label truncation.
        assertEquals("git status", CommandHistoryState.deriveSnippetLabel("git status"))
        assertTrue(CommandHistoryState.deriveSnippetLabel("docker compose up --build --detach").length <= 16)

        // Remove and clear.
        assertEquals(2, state.remove("echo docker ps").entries.size)
        assertTrue(state.clear().entries.isEmpty())
    }

    @Test
    fun uiPreferencesPersistHistoryAndArrowSettings() {
        val prefs = MobileUiPreferences(InMemoryUiPrefStore())
        assertTrue(prefs.pinnedArrows())
        assertTrue(prefs.recordCommandHistory())
        assertEquals("", prefs.commandHistoryRaw())

        prefs.setPinnedArrows(false)
        prefs.setRecordCommandHistory(false)
        val encoded = CommandHistoryState().record("pytest -q").encode()
        prefs.setCommandHistoryRaw(encoded)

        assertFalse(prefs.pinnedArrows())
        assertFalse(prefs.recordCommandHistory())
        assertEquals(encoded, prefs.commandHistoryRaw())

        assertEquals(AccessoryBarMode.KEYS, prefs.accessoryBarMode())
        prefs.setAccessoryBarMode(AccessoryBarMode.ARROWS)
        assertEquals(AccessoryBarMode.ARROWS, prefs.accessoryBarMode())
        assertEquals(AccessoryBarMode.KEYS, AccessoryBarMode.fromPref("bogus"))
    }
}
