package com.ghosttyunion.android.network

import java.util.concurrent.Executors
import java.util.concurrent.ScheduledThreadPoolExecutor
import java.util.concurrent.TimeUnit

fun interface Cancellable {
    fun cancel()
}

fun interface ReconnectScheduler {
    fun schedule(delayMs: Long, task: () -> Unit): Cancellable
    fun shutdown() {}
}

class ExecutorReconnectScheduler : ReconnectScheduler {
    private val lock = Any()
    private var executor: ScheduledThreadPoolExecutor? = null

    private fun getOrCreateExecutor(): ScheduledThreadPoolExecutor = synchronized(lock) {
        executor ?: (Executors.newSingleThreadScheduledExecutor { runnable ->
            Thread(runnable, "gu-reconnect").apply { isDaemon = true }
        } as ScheduledThreadPoolExecutor).apply {
            removeOnCancelPolicy = true
            executor = this
        }
    }

    override fun schedule(delayMs: Long, task: () -> Unit): Cancellable {
        val future = getOrCreateExecutor()
            .schedule(task, delayMs.coerceAtLeast(0L), TimeUnit.MILLISECONDS)
        return Cancellable { future.cancel(false) }
    }

    override fun shutdown() {
        val pool = synchronized(lock) {
            val current = executor
            executor = null
            current
        }
        pool?.shutdownNow()
    }
}

/**
 * Pure-Kotlin exponential backoff and single-slot retry timer for relay reconnects.
 */
internal class ReconnectBackoff(
    private val scheduler: ReconnectScheduler,
    private val initialDelayMs: Long = INITIAL_BACKOFF_MS,
    private val maxDelayMs: Long = MAX_BACKOFF_MS
) {
    private val lock = Any()
    private var currentDelayMs: Long = initialDelayMs
    private var pendingTask: Cancellable? = null
    private var generation: Long = 0L

    fun reset() = synchronized(lock) {
        currentDelayMs = initialDelayMs
    }

    fun cancel() {
        val task = synchronized(lock) {
            generation++
            val current = pendingTask
            pendingTask = null
            current
        }
        task?.cancel()
    }

    fun scheduleNext(task: () -> Unit): Long {
        val previous: Cancellable?
        val delay: Long
        val token: Long
        var completed = false
        synchronized(lock) {
            previous = pendingTask
            pendingTask = null
            token = ++generation
            delay = currentDelayMs
            currentDelayMs = (currentDelayMs * 2L).coerceAtMost(maxDelayMs)
        }
        previous?.cancel()
        val handle = scheduler.schedule(delay) {
            val run = synchronized(lock) {
                if (generation != token) return@synchronized false
                completed = true
                pendingTask = null
                true
            }
            if (run) task()
        }
        val cancelStale = synchronized(lock) {
            if (generation == token) {
                if (!completed) pendingTask = handle
                false
            } else {
                true
            }
        }
        if (cancelStale) handle.cancel()
        return delay
    }

    fun hasPendingRetry(): Boolean = synchronized(lock) { pendingTask != null }

    companion object {
        const val INITIAL_BACKOFF_MS: Long = 1_000L
        const val MAX_BACKOFF_MS: Long = 15_000L
    }
}
