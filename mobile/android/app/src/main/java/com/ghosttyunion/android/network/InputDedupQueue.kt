package com.ghosttyunion.android.network

import java.util.UUID

data class PendingPaneInput(
    val paneId: String,
    val clientInstanceId: String,
    val clientInputSeq: Long,
    val data: ByteArray
)

class InputDedupQueue(
    val clientInstanceId: String = UUID.randomUUID().toString().lowercase(),
    private val maxEntries: Int = 256,
    private val maxTotalBytes: Int = 1_048_576
) {
    private val nextSeqByPane = HashMap<String, Long>()
    private val lastAckByPane = HashMap<String, Long>()
    private val pendingByPane = HashMap<String, ArrayDeque<PendingPaneInput>>()
    private var totalBufferedBytes = 0

    @Synchronized
    fun enqueue(paneId: String, data: ByteArray): PendingPaneInput? {
        if (data.isEmpty() || data.size > maxTotalBytes) return null
        val queue = pendingByPane.getOrPut(paneId) { ArrayDeque() }
        if (queue.size >= maxEntries || totalBufferedBytes + data.size > maxTotalBytes) {
            return null
        }
        val nextSeq = (nextSeqByPane[paneId] ?: 0L) + 1L
        nextSeqByPane[paneId] = nextSeq
        val item = PendingPaneInput(
            paneId = paneId,
            clientInstanceId = clientInstanceId,
            clientInputSeq = nextSeq,
            data = data.copyOf()
        )
        queue.addLast(item)
        totalBufferedBytes += item.data.size
        return item
    }

    @Synchronized
    fun acknowledge(paneId: String, instanceId: String, lastAppliedInputSeq: Long) {
        if (instanceId != clientInstanceId) return
        val prev = lastAckByPane[paneId] ?: 0L
        if (lastAppliedInputSeq > prev) {
            lastAckByPane[paneId] = lastAppliedInputSeq
        }
        val watermark = lastAckByPane[paneId] ?: 0L
        val queue = pendingByPane[paneId] ?: return
        while (queue.isNotEmpty() && queue.first().clientInputSeq <= watermark) {
            totalBufferedBytes -= queue.removeFirst().data.size
        }
    }

    @Synchronized
    fun pendingForPane(paneId: String): List<PendingPaneInput> {
        val watermark = lastAckByPane[paneId] ?: 0L
        val queue = pendingByPane[paneId] ?: return emptyList()
        return queue.filter { it.clientInputSeq > watermark }
    }

    @Synchronized
    fun lastAckedSeq(paneId: String): Long = lastAckByPane[paneId] ?: 0L

    @Synchronized
    fun pendingCount(paneId: String): Int = pendingByPane[paneId]?.size ?: 0

    @Synchronized
    fun clearPane(paneId: String) {
        val q = pendingByPane.remove(paneId) ?: return
        for (item in q) totalBufferedBytes -= item.data.size
    }
}
