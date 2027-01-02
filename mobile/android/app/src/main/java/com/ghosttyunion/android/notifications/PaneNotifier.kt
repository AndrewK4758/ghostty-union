package com.ghosttyunion.android.notifications

interface PaneNotifier {
    fun hasPermission(): Boolean
    fun post(alert: PaneAlert)
    fun cancelForPane(paneId: String)
}
