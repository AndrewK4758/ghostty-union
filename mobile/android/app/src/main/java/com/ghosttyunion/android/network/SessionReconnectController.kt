package com.ghosttyunion.android.network

import com.ghosttyunion.android.crypto.RoomDerivation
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
        val prevHandle = lastNetworkHandle
        lastNetworkHandle = networkHandle
        isOffline = false
        val profile = sm.activeProfile ?: return
        if (sm.pausedForScreenOff) return
        val primary = sm.primary
        if (primary != null) {
            if (primary.didOpen || primary.isPairing) return
            val elapsedSec = sm.currentUtcSec() - primary.openedAtUtcSec
            if (prevHandle == networkHandle && elapsedSec < HUNG_PRE_OPEN_SEC) return
            cancelAndReset()
            sm.status = ConnectionStatus.ROAMING
            sm.statusDetail = "Reconnecting..."
            sm.reconnectNow(profile)
            return
        }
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
        val stalledOpen = sm.primary?.let { !it.handshakeDone && !it.isPairing } ?: false
        if (sm.activeProfile != null && !sm.pausedForScreenOff && !isOffline &&
            ((sm.primary == null &&
                (sm.status == ConnectionStatus.RECONNECTING || sm.status == ConnectionStatus.ROAMING)) ||
                stalledOpen)
        ) {
            reconnect()
        }
    }

    fun scheduleHandshakeProbe(slot: SessionSlot) {
        slot.cancelHandshakeRetry()
        if (slot.isPairing || slot.handshakeDone) return
        val probeGen = ++slot.handshakeProbeGen
        val handle = scheduler.schedule(HANDSHAKE_PROBE_INTERVAL_MS) {
            synchronized(sm) {
                if (slot.handshakeProbeGen != probeGen || slot.handshakeDone) return@synchronized
                if (slot !== sm.primary && slot !== sm.overlap) return@synchronized
                if (sm.pausedForScreenOff || isOffline) return@synchronized
                slot.handshakeRetry = null
                if (slot === sm.primary && !slot.isOverlap) {
                    val currentEpoch = RoomDerivation.roomEpochForUtc(sm.currentUtcSec())
                    if (currentEpoch != slot.openedAtEpoch) {
                        val profile = sm.activeProfile ?: return@synchronized
                        sm.statusDetail = "Updating relay room..."
                        sm.reconnectNow(profile)
                        return@synchronized
                    }
                }
                val msg1 = slot.noise.startIK() ?: return@synchronized
                if (!slot.socket.sendBinary(msg1)) return@synchronized
                if (slot === sm.primary && sm.status != ConnectionStatus.CONNECTED) {
                    sm.statusDetail = "Waiting for host..."
                    sm.publishUi()
                }
                scheduleHandshakeProbe(slot)
            }
        }
        if (slot.handshakeProbeGen == probeGen && !slot.handshakeDone &&
            (slot === sm.primary || slot === sm.overlap)
        ) {
            slot.handshakeRetry = handle
        } else {
            handle.cancel()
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

    companion object {
        const val HANDSHAKE_PROBE_INTERVAL_MS: Long = 3_000L
        const val HUNG_PRE_OPEN_SEC: Long = 5L
    }
}
