package com.ghosttyunion.android.network

import com.ghosttyunion.android.model.ConnectionStatus

/**
 * Coordinates offline/online transitions, manual reconnect, resume recovery,
 * and exponential backoff retry scheduling for [SessionStateMachine].
 */
internal class SessionReconnectController(
    private val sm: SessionStateMachine,
    private val scheduler: ReconnectScheduler
) {
    private val backoff = ReconnectBackoff(scheduler)
    var isOffline: Boolean = false
        private set
    private var lastNetworkHandle: Long = -1L

    fun resetForNewSession() {
        backoff.cancel()
        backoff.reset()
        isOffline = false
    }

    fun cancelAndReset() {
        backoff.cancel()
        backoff.reset()
    }

    fun cancel() {
        backoff.cancel()
    }

    fun shutdown() {
        backoff.cancel()
        scheduler.shutdown()
    }

    fun onNetworkChanged(networkHandle: Long) {
        if (networkHandle == 0L) {
            lastNetworkHandle = 0L
            isOffline = true
            val profile = sm.activeProfile ?: return
            if (sm.pausedForScreenOff || sm.status == ConnectionStatus.AUTH_ERROR ||
                sm.status == ConnectionStatus.DISCONNECTED ||
                sm.status == ConnectionStatus.ROLE_REPLACED
            ) return
            backoff.cancel()
            sm.closeAllSockets()
            sm.status = ConnectionStatus.ROAMING
            sm.statusDetail = "Waiting for network..."
            sm.publishUi()
            return
        }
        val wasOffline = isOffline
        isOffline = false
        val prev = lastNetworkHandle
        lastNetworkHandle = networkHandle
        if (prev == -1L && !wasOffline) return
        val needsRetrySameHandle = prev == networkHandle && !wasOffline &&
            sm.primary == null &&
            (sm.status == ConnectionStatus.RECONNECTING || sm.status == ConnectionStatus.ROAMING)
        if (prev == networkHandle && !wasOffline && !needsRetrySameHandle) return
        val profile = sm.activeProfile ?: return
        if (sm.pausedForScreenOff || sm.status == ConnectionStatus.AUTH_ERROR ||
            sm.status == ConnectionStatus.DISCONNECTED ||
            sm.status == ConnectionStatus.ROLE_REPLACED
        ) return
        cancelAndReset()
        sm.status = ConnectionStatus.ROAMING
        sm.statusDetail = "Switching network..."
        sm.reconnectNow(profile)
    }

    fun onNetworkValidated(networkHandle: Long) {
        lastNetworkHandle = networkHandle
        isOffline = false
        val profile = sm.activeProfile ?: return
        if (sm.pausedForScreenOff || sm.primary != null) return
        if (sm.status == ConnectionStatus.RECONNECTING || sm.status == ConnectionStatus.ROAMING) {
            cancelAndReset()
            sm.status = ConnectionStatus.ROAMING
            sm.statusDetail = "Reconnecting..."
            sm.reconnectNow(profile)
        }
    }

    fun reconnect() {
        val profile = sm.activeProfile ?: return
        if (sm.pausedForScreenOff || sm.status == ConnectionStatus.AUTH_ERROR ||
            sm.status == ConnectionStatus.DISCONNECTED
        ) return
        resetForNewSession()
        sm.lastErrorReason = null
        sm.status = ConnectionStatus.RECONNECTING
        sm.statusDetail = "Reconnecting..."
        sm.reconnectNow(profile)
    }

    fun onAppResumed(isScreenInteractive: Boolean) {
        if (sm.pausedForScreenOff && isScreenInteractive) {
            sm.onScreenOn()
            return
        }
        if (sm.activeProfile != null && !sm.pausedForScreenOff && !isOffline &&
            sm.primary == null &&
            (sm.status == ConnectionStatus.RECONNECTING || sm.status == ConnectionStatus.ROAMING)
        ) {
            reconnect()
        }
    }

    fun scheduleRetry(detail: String) {
        sm.status = ConnectionStatus.RECONNECTING
        if (sm.activeProfile == null || sm.pausedForScreenOff || isOffline) {
            sm.statusDetail = if (isOffline) "Waiting for network..." else detail
            return
        }
        val delayMs = backoff.scheduleNext {
            synchronized(sm) {
                val p = sm.activeProfile ?: return@synchronized
                if (sm.primary != null || sm.pausedForScreenOff || isOffline ||
                    sm.status != ConnectionStatus.RECONNECTING
                ) return@synchronized
                sm.statusDetail = "Reconnecting..."
                sm.reconnectNow(p)
            }
        }
        sm.statusDetail = "$detail (${delayMs / 1000L}s)"
    }
}
