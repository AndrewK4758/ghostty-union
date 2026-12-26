package com.ghosttyunion.android.model

data class TabGroup(
    val tabId: String,
    val tabTitle: String,
    val tabIndex: UInt,
    val panes: List<PaneSummary>,
    val hasActivePane: Boolean,
    val hasWaitingNotification: Boolean
) {
    val paneCount: Int get() = panes.size
}

/**
 * Strips C0 (0x00..0x1F), DEL (0x7F), and C1 (0x80..0x9F) control characters
 * and trims surrounding whitespace for safe single-line UI display.
 */
fun sanitizeDisplayText(raw: String): String {
    if (raw.isEmpty()) return ""
    val sb = StringBuilder(raw.length)
    for (ch in raw) {
        val code = ch.code
        if (code >= 0x20 && code != 0x7F && code !in 0x80..0x9F) {
            sb.append(ch)
        }
    }
    return sb.toString().trim()
}

/**
 * Returns the primary pane label for display in the pane picker:
 * foregroundProcess -> title -> short paneId (first 8 chars) -> "pane".
 */
fun paneDisplayLabel(pane: PaneSummary): String {
    val fg = sanitizeDisplayText(pane.foregroundProcess)
    if (fg.isNotEmpty()) return fg
    val title = sanitizeDisplayText(pane.title)
    if (title.isNotEmpty()) return title
    val shortId = sanitizeDisplayText(pane.paneId).take(8)
    return shortId.ifEmpty { "pane" }
}

/**
 * Extracts the final path component from POSIX ('/') or Windows ('\') paths,
 * stripping trailing separators and control characters while preserving roots.
 */
fun cwdBasename(cwd: String): String {
    val clean = sanitizeDisplayText(cwd)
    if (clean.isEmpty()) return ""
    val trimmed = clean.trimEnd('/', '\\')
    if (trimmed.isEmpty()) {
        return clean.first().toString()
    }
    if (trimmed.length == 2 && trimmed[0].isLetter() && trimmed[1] == ':' &&
        clean.length > 2 && (clean[2] == '\\' || clean[2] == '/')
    ) {
        return clean.substring(0, 3)
    }
    val lastSep = maxOf(trimmed.lastIndexOf('/'), trimmed.lastIndexOf('\\'))
    return if (lastSep >= 0) trimmed.substring(lastSep + 1) else trimmed
}

/**
 * Builds deduplicated secondary pane context: cwd basename plus title when
 * title is non-empty and distinct from both the primary label and cwd basename.
 */
fun paneSecondaryContext(pane: PaneSummary): String {
    val primary = paneDisplayLabel(pane)
    val cwdBase = cwdBasename(pane.cwd)
    val title = sanitizeDisplayText(pane.title)
    val includeTitle = title.isNotEmpty() &&
        !title.equals(primary, ignoreCase = true) &&
        !title.equals(cwdBase, ignoreCase = true)

    return when {
        cwdBase.isNotEmpty() && includeTitle -> "$cwdBase · $title"
        cwdBase.isNotEmpty() -> cwdBase
        includeTitle -> title
        else -> ""
    }
}

fun paneLeaseBadgeLabel(pane: PaneSummary): String = when {
    !pane.alive -> "Exited"
    pane.leaseHolder == LeaseHolder.MOBILE -> "Mobile"
    pane.leaseHolder == LeaseHolder.DESKTOP -> "Desktop"
    else -> "Read-only"
}

/**
 * Computes which tab sections start expanded in the workspace bottom sheet:
 * - Opening from a specific tab chip expands that tab.
 * - Opening from the active top-bar pill expands all tabs when total panes <= [autoExpandAllMaxPanes],
 *   otherwise expands only the active tab (falling back to the first tab).
 */
fun initialExpandedTabIds(
    tabs: List<TabGroup>,
    focusedTabId: String?,
    autoExpandAllMaxPanes: Int = 16
): Set<String> {
    if (tabs.isEmpty()) return emptySet()
    if (focusedTabId != null && tabs.any { it.tabId == focusedTabId }) {
        return setOf(focusedTabId)
    }
    val totalPanes = tabs.sumOf { it.paneCount }
    if (totalPanes <= autoExpandAllMaxPanes) {
        return tabs.map { it.tabId }.toSet()
    }
    val activeTabId = tabs.firstOrNull { it.hasActivePane }?.tabId
    return setOf(activeTabId ?: tabs.first().tabId)
}

fun workspaceSheetSummary(tabs: List<TabGroup>): String {
    val tabCount = tabs.size
    val paneCount = tabs.sumOf { it.paneCount }
    val tabWord = if (tabCount == 1) "tab" else "tabs"
    val paneWord = if (paneCount == 1) "pane" else "panes"
    return "$tabCount $tabWord · $paneCount $paneWord"
}

fun activeTopBarLabel(tabs: List<TabGroup>, activePane: PaneSummary?): String {
    if (activePane == null) return ""
    val tabTitle = tabs.firstOrNull { it.hasActivePane }?.tabTitle
        ?: sanitizeDisplayText(activePane.tabTitle).ifEmpty { PaneSummary.DEFAULT_TAB_TITLE }
    return "$tabTitle · ${paneDisplayLabel(activePane)}"
}

private class TabGroupAccumulator(
    val tabId: String,
    val firstSeenOrder: Int,
    var tabIndex: UInt,
    var tabTitle: String,
    val panes: ArrayList<PaneSummary> = ArrayList()
)

/**
 * Groups panes into ordered tabs sorted ascending by unsigned tabIndex,
 * tie-breaking deterministically by first-seen order while preserving
 * intra-tab pane ordering.
 */
fun groupPanesByTab(panes: List<PaneSummary>, activePaneId: String?): List<TabGroup> {
    if (panes.isEmpty()) return emptyList()

    val byTabId = LinkedHashMap<String, TabGroupAccumulator>()
    var order = 0
    for (pane in panes) {
        val normalizedId = sanitizeDisplayText(pane.tabId).ifEmpty { PaneSummary.DEFAULT_TAB_ID }
        val normalizedTitle = sanitizeDisplayText(pane.tabTitle)
        val existing = byTabId[normalizedId]
        if (existing == null) {
            val acc = TabGroupAccumulator(
                tabId = normalizedId,
                firstSeenOrder = order++,
                tabIndex = pane.tabIndex,
                tabTitle = normalizedTitle
            )
            acc.panes.add(pane)
            byTabId[normalizedId] = acc
        } else {
            if (pane.tabIndex < existing.tabIndex) {
                existing.tabIndex = pane.tabIndex
            }
            if (existing.tabTitle.isEmpty() && normalizedTitle.isNotEmpty()) {
                existing.tabTitle = normalizedTitle
            }
            existing.panes.add(pane)
        }
    }

    return byTabId.values
        .sortedWith(compareBy<TabGroupAccumulator>({ it.tabIndex }, { it.firstSeenOrder }))
        .map { acc ->
            TabGroup(
                tabId = acc.tabId,
                tabTitle = acc.tabTitle.ifEmpty { PaneSummary.DEFAULT_TAB_TITLE },
                tabIndex = acc.tabIndex,
                panes = acc.panes.toList(),
                hasActivePane = activePaneId != null && acc.panes.any { it.paneId == activePaneId },
                hasWaitingNotification = acc.panes.any { it.promptState == PromptState.WAITING_FOR_INPUT }
            )
        }
}
