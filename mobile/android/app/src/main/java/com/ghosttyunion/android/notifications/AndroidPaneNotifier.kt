package com.ghosttyunion.android.notifications

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import com.ghosttyunion.android.MainActivity
import com.ghosttyunion.android.R

class AndroidPaneNotifier(
    private val context: Context
) : PaneNotifier {
    private val appContext = context.applicationContext
    private val manager =
        appContext.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager

    init {
        ensureChannels()
    }

    private fun ensureChannels() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) return
        val finishedChannel = NotificationChannel(
            AlertChannel.ACTION_FINISHED.channelId,
            "Action finished",
            NotificationManager.IMPORTANCE_DEFAULT
        ).apply {
            description = "Alerts when a long-running command finishes, fails, or a pane exits."
            lockscreenVisibility = Notification.VISIBILITY_PRIVATE
        }
        val attentionChannel = NotificationChannel(
            AlertChannel.NEEDS_ATTENTION.channelId,
            "Needs human action",
            NotificationManager.IMPORTANCE_HIGH
        ).apply {
            description = "Alerts when a terminal pane rings the bell, prompts for input, or sends a notification."
            enableVibration(true)
            lockscreenVisibility = Notification.VISIBILITY_PRIVATE
        }
        manager.createNotificationChannel(finishedChannel)
        manager.createNotificationChannel(attentionChannel)
    }

    override fun hasPermission(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return true
        return ContextCompat.checkSelfPermission(
            appContext,
            Manifest.permission.POST_NOTIFICATIONS
        ) == PackageManager.PERMISSION_GRANTED
    }

    override fun post(alert: PaneAlert) {
        if (!hasPermission()) return
        val intent = Intent(appContext, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP
            putExtra(EXTRA_FOCUS_PANE_ID, alert.paneId)
        }
        val pendingIntent = PendingIntent.getActivity(
            appContext,
            alert.notificationId,
            intent,
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )

        val publicNotification = NotificationCompat.Builder(appContext, alert.channel.channelId)
            .setSmallIcon(R.drawable.ic_stat_ghostty)
            .setContentTitle("Ghostty Union")
            .setContentText("Terminal update")
            .build()

        val priority = if (alert.channel == AlertChannel.NEEDS_ATTENTION) {
            NotificationCompat.PRIORITY_HIGH
        } else {
            NotificationCompat.PRIORITY_DEFAULT
        }

        val notification = NotificationCompat.Builder(appContext, alert.channel.channelId)
            .setSmallIcon(R.drawable.ic_stat_ghostty)
            .setContentTitle(alert.title)
            .setContentText(alert.body)
            .setStyle(NotificationCompat.BigTextStyle().bigText(alert.body))
            .setPriority(priority)
            .setAutoCancel(true)
            .setOnlyAlertOnce(false)
            .setContentIntent(pendingIntent)
            .setVisibility(NotificationCompat.VISIBILITY_PRIVATE)
            .setPublicVersion(publicNotification)
            .build()

        try {
            NotificationManagerCompat.from(appContext).notify(alert.notificationId, notification)
        } catch (_: SecurityException) {
            // Permission may be revoked concurrently on API 33+.
        }
    }

    override fun cancelForPane(paneId: String) {
        val compat = NotificationManagerCompat.from(appContext)
        compat.cancel(PaneNotificationPolicy.notificationId(paneId, AlertChannel.ACTION_FINISHED))
        compat.cancel(PaneNotificationPolicy.notificationId(paneId, AlertChannel.NEEDS_ATTENTION))
    }

    companion object {
        const val EXTRA_FOCUS_PANE_ID = "io.github.andrewk4758.ghosttyunion.FOCUS_PANE_ID"
    }
}
