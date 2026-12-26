package com.ghosttyunion.android

import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.activeTopBarLabel
import com.ghosttyunion.android.model.cwdBasename
import com.ghosttyunion.android.model.groupPanesByTab
import com.ghosttyunion.android.model.initialExpandedTabIds
import com.ghosttyunion.android.model.paneDisplayLabel
import com.ghosttyunion.android.model.paneLeaseBadgeLabel
import com.ghosttyunion.android.model.paneSecondaryContext
import com.ghosttyunion.android.model.sanitizeDisplayText
import com.ghosttyunion.android.model.workspaceSheetSummary
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TabGroupingTest {

    private fun pane(
        id: String,
        title: String = "",
        cwd: String = "",
        promptState: PromptState = PromptState.UNKNOWN,
        leaseHolder: LeaseHolder = LeaseHolder.DESKTOP,
        alive: Boolean = true,
        tabId: String = PaneSummary.DEFAULT_TAB_ID,
        tabTitle: String = PaneSummary.DEFAULT_TAB_TITLE,
        tabIndex: UInt = 0u,
        foregroundProcess: String = ""
    ): PaneSummary = PaneSummary(
        paneId = id,
        title = title,
        cwd = cwd,
        cols = 80,
        rows = 24,
        promptState = promptState,
        leaseHolder = leaseHolder,
        leaseEpoch = 1L,
        alive = alive,
        tabId = tabId,
        tabTitle = tabTitle,
        tabIndex = tabIndex,
        foregroundProcess = foregroundProcess
    )

    @Test
    fun emptyPaneListReturnsEmptyTabGroups() {
        assertEquals(emptyList<Any>(), groupPanesByTab(emptyList(), activePaneId = null))
        assertEquals(emptyList<Any>(), groupPanesByTab(emptyList(), activePaneId = "11111111-2222-4333-8444-555555555555"))
    }

    @Test
    fun sortsTabsByUnsignedTabIndexAndTieBreaksByFirstSeenOrder() {
        val panes = listOf(
            pane("11111111-0000-4000-8000-000000000001", tabId = "tab-max", tabTitle = "Max", tabIndex = UInt.MAX_VALUE),
            pane("11111111-0000-4000-8000-000000000002", tabId = "tab-high", tabTitle = "HighBit", tabIndex = 0x8000_0000u),
            pane("11111111-0000-4000-8000-000000000003", tabId = "tab-tie-b", tabTitle = "Tie First", tabIndex = 2u),
            pane("11111111-0000-4000-8000-000000000004", tabId = "tab-tie-a", tabTitle = "Tie Second", tabIndex = 2u),
            pane("11111111-0000-4000-8000-000000000005", tabId = "tab-mid", tabTitle = "Mid", tabIndex = 0x7FFF_FFFFu),
            pane("11111111-0000-4000-8000-000000000006", tabId = "tab-zero", tabTitle = "Zero", tabIndex = 0u),
            pane("11111111-0000-4000-8000-000000000007", tabId = "tab-tie-b", tabTitle = "Tie First", tabIndex = 2u)
        )

        val tabs = groupPanesByTab(panes, activePaneId = "11111111-0000-4000-8000-000000000007")
        assertEquals(
            listOf("tab-zero", "tab-tie-b", "tab-tie-a", "tab-mid", "tab-high", "tab-max"),
            tabs.map { it.tabId }
        )
        assertEquals(
            listOf(0u, 2u, 2u, 0x7FFF_FFFFu, 0x8000_0000u, UInt.MAX_VALUE),
            tabs.map { it.tabIndex }
        )

        val tieFirst = tabs[1]
        assertEquals(2, tieFirst.paneCount)
        assertEquals(
            listOf("11111111-0000-4000-8000-000000000003", "11111111-0000-4000-8000-000000000007"),
            tieFirst.panes.map { it.paneId }
        )
        assertTrue(tieFirst.hasActivePane)
        assertFalse(tabs[0].hasActivePane)
    }

    @Test
    fun aggregatesOsc133WaitingDotPerTabAndNormalizesUnassignedDefaults() {
        val panes = listOf(
            pane(
                id = "11111111-0000-4000-8000-000000000001",
                promptState = PromptState.RUNNING,
                tabId = "tab-work",
                tabTitle = "Work",
                tabIndex = 1u
            ),
            pane(
                id = "11111111-0000-4000-8000-000000000002",
                promptState = PromptState.WAITING_FOR_INPUT,
                tabId = "tab-work",
                tabTitle = "Work",
                tabIndex = 1u
            ),
            pane(
                id = "11111111-0000-4000-8000-000000000003",
                promptState = PromptState.RUNNING,
                tabId = "  \u0007\n  ",
                tabTitle = "\u001B\u0000  ",
                tabIndex = 0u
            ),
            pane(
                id = "11111111-0000-4000-8000-000000000004",
                promptState = PromptState.UNKNOWN,
                tabId = "default",
                tabTitle = "",
                tabIndex = 0u
            )
        )

        val tabs = groupPanesByTab(panes, activePaneId = "11111111-0000-4000-8000-000000000003")
        assertEquals(2, tabs.size)

        val unassigned = tabs[0]
        assertEquals("default", unassigned.tabId)
        assertEquals("Terminal", unassigned.tabTitle)
        assertEquals(2, unassigned.paneCount)
        assertTrue(unassigned.hasActivePane)
        assertFalse(unassigned.hasWaitingNotification)

        val work = tabs[1]
        assertEquals("tab-work", work.tabId)
        assertEquals("Work", work.tabTitle)
        assertEquals(2, work.paneCount)
        assertFalse(work.hasActivePane)
        assertTrue(work.hasWaitingNotification)
    }

    @Test
    fun paneDisplayLabelFollowsForegroundProcessThenTitleThenShortIdWithSanitization() {
        val withFg = pane(
            id = "abcdef12-0000-4000-8000-000000000001",
            title = "shell-title",
            foregroundProcess = "  \u0007agy\r\n\u007F "
        )
        assertEquals("agy", paneDisplayLabel(withFg))

        val fgBlankUsesTitle = pane(
            id = "abcdef12-0000-4000-8000-000000000002",
            title = "  \u0000nvim\u0085  ",
            foregroundProcess = "  \u0001\t  "
        )
        assertEquals("nvim", paneDisplayLabel(fgBlankUsesTitle))

        val bothBlankUsesShortId = pane(
            id = "abcdef12-3456-4789-8abc-def012345678",
            title = "   ",
            foregroundProcess = ""
        )
        assertEquals("abcdef12", paneDisplayLabel(bothBlankUsesShortId))

        val allBlankFallsBackToPane = pane(
            id = "\u0000\u001F",
            title = "",
            foregroundProcess = ""
        )
        assertEquals("pane", paneDisplayLabel(allBlankFallsBackToPane))
        assertEquals("🚀 nvim", sanitizeDisplayText("\u0007🚀 nvim\n"))
    }

    @Test
    fun cwdBasenameHandlesPosixWindowsRootsTrailingSlashesAndControls() {
        assertEquals("", cwdBasename(""))
        assertEquals("", cwdBasename("   \u0007\n  "))
        assertEquals("ghostty-union", cwdBasename("/home/ak/projects/ghostty-union"))
        assertEquals("ghostty-union", cwdBasename("/home/ak/projects/ghostty-union///"))
        assertEquals("/", cwdBasename("/"))
        assertEquals("/", cwdBasename("///"))
        assertEquals("~", cwdBasename("~"))
        assertEquals("~", cwdBasename("~/"))
        assertEquals("app", cwdBasename("C:\\Users\\ak\\Projects\\app"))
        assertEquals("app", cwdBasename("C:\\Users\\ak\\Projects\\app\\\\"))
        assertEquals("C:\\", cwdBasename("C:\\"))
        assertEquals("C:/", cwdBasename("C:/"))
        assertEquals("dir", cwdBasename("C:/Users/ak/mixed\\dir/"))
        assertEquals("evil", cwdBasename("/tmp/\u0007evil\n"))
    }

    @Test
    fun secondaryContextDeduplicatesPrimaryAndCwdAndLeaseBadgesMatchState() {
        val distinct = pane(
            id = "11111111-0000-4000-8000-000000000001",
            title = "SessionScreen.kt",
            cwd = "/home/ak/projects/ghostty-union",
            foregroundProcess = "nvim",
            leaseHolder = LeaseHolder.MOBILE
        )
        assertEquals("ghostty-union · SessionScreen.kt", paneSecondaryContext(distinct))
        assertEquals("Mobile", paneLeaseBadgeLabel(distinct))

        val titleMatchesCwd = pane(
            id = "11111111-0000-4000-8000-000000000002",
            title = "ghostty-union",
            cwd = "/home/ak/projects/ghostty-union/",
            foregroundProcess = "agy",
            leaseHolder = LeaseHolder.DESKTOP
        )
        assertEquals("ghostty-union", paneSecondaryContext(titleMatchesCwd))
        assertEquals("Desktop", paneLeaseBadgeLabel(titleMatchesCwd))

        val titleIsPrimary = pane(
            id = "11111111-0000-4000-8000-000000000003",
            title = "zsh",
            cwd = "/tmp/work",
            foregroundProcess = "",
            leaseHolder = LeaseHolder.NONE
        )
        assertEquals("work", paneSecondaryContext(titleIsPrimary))
        assertEquals("Read-only", paneLeaseBadgeLabel(titleIsPrimary))

        val exited = pane(
            id = "11111111-0000-4000-8000-000000000004",
            title = "cargo",
            cwd = "",
            foregroundProcess = "cargo",
            leaseHolder = LeaseHolder.MOBILE,
            alive = false
        )
        assertEquals("", paneSecondaryContext(exited))
        assertEquals("Exited", paneLeaseBadgeLabel(exited))
    }

    @Test
    fun bottomSheetInitialExpansionAndHeaderSummaryFollowTabRules() {
        val smallWorkspace = listOf(
            pane("11111111-0000-4000-8000-000000000001", tabId = "t1", tabTitle = "C&J", tabIndex = 0u, foregroundProcess = "zsh"),
            pane("11111111-0000-4000-8000-000000000002", tabId = "t2", tabTitle = "IDEUS", tabIndex = 1u, foregroundProcess = "agy")
        )
        val smallTabs = groupPanesByTab(smallWorkspace, activePaneId = smallWorkspace[1].paneId)
        assertEquals("2 tabs · 2 panes", workspaceSheetSummary(smallTabs))
        assertEquals("IDEUS · agy", activeTopBarLabel(smallTabs, smallWorkspace[1]))
        assertEquals(setOf("t1"), initialExpandedTabIds(smallTabs, focusedTabId = "t1"))
        assertEquals(setOf("t1", "t2"), initialExpandedTabIds(smallTabs, focusedTabId = null))

        // Over 16 total panes opened from top-bar pill expands only the active tab.
        val largePanes = (0 until 17).map { i ->
            pane(
                id = "11111111-0000-4000-8000-${i.toString().padStart(12, '0')}",
                tabId = "tab-${i % 4}",
                tabTitle = "Tab ${i % 4}",
                tabIndex = (i % 4).toUInt()
            )
        }
        val largeTabs = groupPanesByTab(largePanes, activePaneId = largePanes[2].paneId)
        assertEquals(setOf("tab-2"), initialExpandedTabIds(largeTabs, focusedTabId = null))
        assertEquals(setOf("tab-0"), initialExpandedTabIds(largeTabs, focusedTabId = "tab-0"))
        assertEquals(emptySet<String>(), initialExpandedTabIds(emptyList(), focusedTabId = null))
        assertEquals("1 tab · 1 pane", workspaceSheetSummary(smallTabs.take(1)))
    }
}
