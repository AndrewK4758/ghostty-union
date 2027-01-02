package com.ghosttyunion.android.notifications

import com.ghosttyunion.android.model.PaneSummary
import com.ghosttyunion.android.model.PromptState
import com.ghosttyunion.android.model.paneDisplayLabel
import com.ghosttyunion.android.network.RemoteWireFrame
import com.ghosttyunion.android.storage.NotificationSettings

enum class AlertChannel(val channelId: String) {
    ACTION_FINISHED("gu_action_finished"),
    NEEDS_ATTENTION("gu_needs_attention")
}

data class PaneAlert(
    val notificationId: Int,
    val channel: AlertChannel,
    val paneId: String,
    val title: String,
    val body: String
)

/**
 * Pure JVM policy engine deciding when daemon 0x11 PaneNotification frames and
 * legacy WorkspaceState transitions should surface an Android notification.
 */
class PaneNotificationPolicy {
    private val lastDaemonNotifyAtMs = HashMap<String, Long>()
    private val seenEventIds = LinkedHashSet<Pair<String, Long>>()

    @Synchronized
    fun reset() {
        lastDaemonNotifyAtMs.clear()
        seenEventIds.clear()
    }

    @Synchronized
    fun evaluateDaemonNotification(
        frame: RemoteWireFrame.PaneNotification,
        hostName: String,
        panes: List<PaneSummary>,
        activePaneId: String?,
        isAppInForeground: Boolean,
        settings: NotificationSettings,
        nowMs: Long
    ): PaneAlert? {
        if (!settings.notificationsEnabled) return null
        val channel = when (frame.kind) {
            RemoteWireFrame.PaneNotificationKind.COMMAND_FINISHED -> {
                if (!settings.notifyActionFinished) return null
                AlertChannel.ACTION_FINISHED
            }
            RemoteWireFrame.PaneNotificationKind.NEEDS_ATTENTION,
            RemoteWireFrame.PaneNotificationKind.TERMINAL_NOTIFICATION -> {
                if (!settings.notifyNeedsAttention) return null
                AlertChannel.NEEDS_ATTENTION
            }
        }

        if (frame.eventId != 0L) {
            val dedupKey = frame.paneId to frame.eventId
            if (!seenEventIds.add(dedupKey)) return null
            while (seenEventIds.size > MAX_SEEN_EVENT_IDS) {
                val it = seenEventIds.iterator()
                if (it.hasNext()) {
                    it.next()
                    it.remove()
                }
            }
        }
        lastDaemonNotifyAtMs[frame.paneId] = nowMs

        if (isAppInForeground && frame.paneId == activePaneId) return null

        val pane = panes.firstOrNull { it.paneId == frame.paneId }
        val paneLabel = pane?.let { paneDisplayLabel(it) } ?: "Terminal"
        val hostPrefix = hostName.trim().takeIf { it.isNotEmpty() }?.let { "$it · " }.orEmpty()
        val baseTitle = frame.title.trim().ifEmpty {
            if (channel == AlertChannel.ACTION_FINISHED) "Action finished" else "Pane needs attention"
        }
        val title = if (frame.hasExitCode && frame.exitCode != 0 &&
            !baseTitle.contains(frame.exitCode.toString())
        ) {
            "$baseTitle (exit ${frame.exitCode})"
        } else {
            baseTitle
        }
        val detail = frame.body.trim()
        val body = if (detail.isNotEmpty()) {
            "$hostPrefix$paneLabel: $detail"
        } else {
            "$hostPrefix$paneLabel"
        }

        return PaneAlert(
            notificationId = notificationId(frame.paneId, channel),
            channel = channel,
            paneId = frame.paneId,
            title = title,
            body = body
        )
    }

    @Synchronized
    fun evaluateWorkspaceTransitions(
        prevPanes: List<PaneSummary>,
        nextPanes: List<PaneSummary>,
        hostName: String,
        activePaneId: String?,
        isAppInForeground: Boolean,
        settings: NotificationSettings,
        nowMs: Long
    ): List<PaneAlert> {
        if (!settings.notificationsEnabled || prevPanes.isEmpty()) return emptyList()
        val prevById = prevPanes.associateBy { it.paneId }
        val hostPrefix = hostName.trim().takeIf { it.isNotEmpty() }?.let { "$it · " }.orEmpty()
        val alerts = ArrayList<PaneAlert>()

        for (next in nextPanes) {
            val prev = prevById[next.paneId] ?: continue
            if (isAppInForeground && next.paneId == activePaneId) continue
            val lastDaemon = lastDaemonNotifyAtMs[next.paneId]
            if (lastDaemon != null && (nowMs - lastDaemon) in 0L..DAEMON_SUPPRESS_FALLBACK_MS) {
                continue
            }

            val paneLabel = paneDisplayLabel(next)
            if (prev.alive && !next.alive && settings.notifyActionFinished) {
                alerts.add(
                    PaneAlert(
                        notificationId = notificationId(next.paneId, AlertChannel.ACTION_FINISHED),
                        channel = AlertChannel.ACTION_FINISHED,
                        paneId = next.paneId,
                        title = "Pane exited",
                        body = "$hostPrefix$paneLabel"
                    )
                )
            } else if (prev.promptState == PromptState.RUNNING &&
                next.promptState == PromptState.WAITING_FOR_INPUT &&
                settings.notifyActionFinished
            ) {
                alerts.add(
                    PaneAlert(
                        notificationId = notificationId(next.paneId, AlertChannel.ACTION_FINISHED),
                        channel = AlertChannel.ACTION_FINISHED,
                        paneId = next.paneId,
                        title = "Action finished",
                        body = "$hostPrefix$paneLabel is ready for input"
                    )
                )
            }
        }
        return alerts
    }

    companion object {
        const val DAEMON_SUPPRESS_FALLBACK_MS = 3_000L
        private const val MAX_SEEN_EVENT_IDS = 256

        fun notificationId(paneId: String, channel: AlertChannel): Int {
            val base = (paneId.hashCode() and 0x3FFFFFFF)
            val offset = if (channel == AlertChannel.NEEDS_ATTENTION) 1 else 0
            return (base shl 1) or offset
        }
    }
}
