package com.ghosttyunion.android.network

import com.ghosttyunion.android.crypto.PairingUriValidator
import com.ghosttyunion.android.crypto.RoomDerivation
import com.ghosttyunion.android.model.ConnectionStatus
import com.ghosttyunion.android.model.LeaseHolder
import com.ghosttyunion.android.model.ObservabilitySeamType

internal class SessionFrameHandler(private val sm: SessionStateMachine) {

    fun handleOpen(slot: SessionSlot) {
        if (slot !== sm.primary && slot !== sm.overlap) return
        slot.didOpen = true
        val msg1 = if (slot.isPairing) slot.noise.startXX() else slot.noise.startIK()
        if (msg1 == null) {
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "handshake_start_failed")
            sm.closeSlot(slot)
            return
        }
        slot.socket.sendBinary(msg1)
        if (!slot.isPairing) sm.reconnect.scheduleHandshakeProbe(slot)
    }

    fun handleBinary(slot: SessionSlot, outerBytes: ByteArray) {
        if (slot !== sm.primary && slot !== sm.overlap) return
        if (outerBytes.isNotEmpty() && (outerBytes[0].toInt() and 0xFF) == 0x03 &&
            outerBytes.size > SessionStateMachine.MAX_VALID_TRANSPORT_OUTER_BYTES
        ) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "outer_transport_frame_too_large")
            sm.lastErrorReason = "Oversized transport frame rejected"
            sm.publishUi()
            return
        }
        val step = slot.noise.handleOuterMessage(outerBytes)
        if (step == null) {
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "noise_verify_failed")
            if (slot.isPairing) {
                sm.status = ConnectionStatus.AUTH_ERROR
                sm.lastErrorReason = "Host key verification failed"
                sm.closeAllSockets()
                sm.publishUi()
            } else if (slot === sm.overlap) {
                sm.closeSlot(slot)
                sm.overlap = null
            }
            return
        }
        step.outboundOuter?.let { slot.socket.sendBinary(it) }

        if (step.handshakeCompleted) {
            slot.handshakeDone = true
            slot.cancelHandshakeRetry()
            if (slot.isPairing) {
                sm.reconnect.cancelAndReset()
                sm.activeProfile?.let { sm.callbacks.onPaired(it) }
                sm.status = ConnectionStatus.CONNECTED
                sm.statusDetail = "Connected"
                sm.sendConfirmingPing(slot)
                sm.publishUi()
            } else if (slot.isOverlap) {
                sm.sendConfirmingPing(slot)
            } else {
                sm.reconnect.cancelAndReset()
                sm.status = ConnectionStatus.CONNECTED
                sm.statusDetail = "Connected"
                sm.skewEpochsRemaining.clear()
                val active = sm.activePaneId
                if (active != null) {
                    sm.pendingReconnectFlushPane = active
                    sm.sendPaneAttach(slot, active, forceFormatter = false)
                } else {
                    sm.sendConfirmingPing(slot)
                }
                sm.publishUi()
            }
        }
        step.innerFrame?.let { dispatchInnerFrame(slot, it) }
    }

    fun dispatchInnerFrame(slot: SessionSlot, rawInner: ByteArray) {
        if (rawInner.isEmpty() || !WireFrameCodec.isRemoteWireFrameType(rawInner[0].toInt() and 0xFF)) {
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "wan_local_ipc_rejected")
            return
        }
        val frame = WireFrameCodec.decode(rawInner).getOrElse {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "inner_decode_failed")
            return
        }
        when (frame) {
            is RemoteWireFrame.Ping -> sm.sendEncrypted(slot, RemoteWireFrame.Pong(frame.nonce))
            is RemoteWireFrame.Pong -> handlePong(slot, frame)
            is RemoteWireFrame.WorkspaceState -> handleWorkspaceState(slot, frame)
            is RemoteWireFrame.PaneDelta -> handlePaneDelta(slot, frame)
            is RemoteWireFrame.PaneSnapshotBegin -> handleSnapshotBegin(frame)
            is RemoteWireFrame.PaneSnapshotChunk -> handleSnapshotChunk(frame)
            is RemoteWireFrame.PaneSnapshotEnd -> handleSnapshotEnd(slot, frame)
            is RemoteWireFrame.InputAck -> handleInputAck(slot, frame)
            is RemoteWireFrame.LeaseState -> handleLeaseState(slot, frame)
            is RemoteWireFrame.Error -> handleWireError(slot, frame)
            is RemoteWireFrame.RotatePrepare -> handleRotatePrepare(slot, frame)
            is RemoteWireFrame.PaneNotification -> sm.callbacks.onPaneNotification(frame)
            is RemoteWireFrame.FileOffer -> handleFileOffer(slot, frame)
            is RemoteWireFrame.FileChunk -> handleFileChunk(slot, frame)
            else -> Unit
        }
    }

    fun handleClosed(slot: SessionSlot, code: Int, reason: String) {
        if (slot === sm.overlap) {
            sm.closeSlot(slot)
            sm.overlap = null
            return
        }
        if (slot !== sm.primary) return
        sm.closeSlot(slot)
        sm.primary = null
        sm.leaseAcquireInFlightPane = null
        sm.idleRedraw.clear()
        if (sm.pausedForScreenOff) return

        when (code) {
            4001 -> {
                sm.reconnect.cancel()
                sm.status = ConnectionStatus.ROLE_REPLACED
                sm.statusDetail = "Replaced by another connection"
                sm.publishUi()
            }
            4002 -> {
                sm.reconnect.cancelAndReset()
                sm.status = ConnectionStatus.RECONNECTING
                sm.statusDetail = "Reconnecting after slow-reader reset"
                sm.activeProfile?.let { sm.reconnectNow(it) }
            }
            1009 -> {
                sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "ws_1009")
                sm.lastErrorReason = "Frame size limit exceeded"
                sm.reconnect.scheduleRetry("Frame limit — retrying")
                sm.publishUi()
            }
            else -> {
                val profile = sm.activeProfile ?: return
                if (!slot.isPairing && slot.didOpen && sm.skewEpochsRemaining.isNotEmpty()) {
                    sm.openSlot(profile, sm.skewEpochsRemaining.removeFirst(), isPairing = false, isOverlap = false)
                } else {
                    sm.reconnect.scheduleRetry(if (reason.isNotBlank()) "Disconnected ($reason)" else "Reconnecting...")
                }
                sm.publishUi()
            }
        }
    }

    fun handleFailure(slot: SessionSlot, httpStatus: Int?, message: String) {
        if (slot === sm.overlap) {
            sm.closeSlot(slot)
            sm.overlap = null
            return
        }
        if (slot !== sm.primary) return
        sm.closeSlot(slot)
        sm.primary = null
        sm.leaseAcquireInFlightPane = null
        sm.idleRedraw.clear()
        if (httpStatus == 401 || httpStatus == 403) {
            sm.reconnect.cancel()
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "relay_http_$httpStatus")
            sm.status = ConnectionStatus.AUTH_ERROR
            sm.lastErrorReason = "Authentication rejected (HTTP $httpStatus) — re-pair device"
            sm.statusDetail = "Re-pair required"
            sm.publishUi()
            return
        }
        val profile = sm.activeProfile ?: return
        sm.lastErrorReason = message.take(128)
        if (!sm.pausedForScreenOff && !slot.isPairing && slot.didOpen && sm.skewEpochsRemaining.isNotEmpty()) {
            sm.openSlot(profile, sm.skewEpochsRemaining.removeFirst(), isPairing = false, isOverlap = false)
        } else {
            sm.reconnect.scheduleRetry("Connection interrupted")
        }
        sm.publishUi()
    }

    private fun handlePong(slot: SessionSlot, pong: RemoteWireFrame.Pong) {
        if (slot === sm.overlap && pong.nonce == slot.pingNonce) {
            // Mutate in place to preserve slot reference identity for listener callbacks.
            val old = sm.primary
            slot.isOverlap = false
            sm.primary = slot
            sm.overlap = null
            old?.let { sm.closeSlot(it) }
            sm.publishUi()
        }
    }

    private fun handleWorkspaceState(slot: SessionSlot, ws: RemoteWireFrame.WorkspaceState) {
        sm.panes = ws.panes
        val prevActive = sm.activePaneId
        if (prevActive == null || sm.panes.none { it.paneId == prevActive }) {
            val first = sm.panes.firstOrNull()
            sm.activePaneId = first?.paneId
            sm.idleRedraw.clear()
            if (first != null) {
                sm.terminalSink.applyFormatterSnapshot(ByteArray(0), first.cols.coerceAtLeast(8), first.rows.coerceAtLeast(3))
                sm.formatterRetriedPanes.remove(first.paneId)
                sm.lastSeenSeqByPane.remove(first.paneId)
                if (slot === sm.primary) {
                    sm.sendPaneAttach(slot, first.paneId, forceFormatter = false)
                }
            } else if (prevActive != null) {
                sm.terminalSink.applyFormatterSnapshot(ByteArray(0), sm.desiredCols.coerceAtLeast(8), sm.desiredRows.coerceAtLeast(3))
            }
        }
        sm.publishUi()
    }

    private fun handlePaneDelta(slot: SessionSlot, delta: RemoteWireFrame.PaneDelta) {
        if (delta.paneId != sm.activePaneId) return
        val last = sm.lastSeenSeqByPane[delta.paneId] ?: 0L
        if (delta.seq <= last) return
        if (delta.codec != WireFrameCodec.CODEC_RAW && delta.codec != WireFrameCodec.CODEC_ZLIB) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "unsupported_delta_codec")
            return
        }
        val plain = sm.terminalSink.decompressDelta(delta.data, delta.codec)
        if (plain == null) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "delta_inflate_failed")
            return
        }
        if (sm.terminalSink.applyDelta(plain)) {
            sm.lastSeenSeqByPane[delta.paneId] = delta.seq
            val resyncCompleted = sm.awaitingResyncTelemetryPane == delta.paneId
            if (resyncCompleted) {
                sm.awaitingResyncTelemetryPane = null
                sm.emitEvent(ObservabilitySeamType.RULE_DIVERGENCE, "handoff.resync.path", "delta_replay")
            }
            sm.publishUi()
            if (resyncCompleted) {
                maybeSendIdlePromptRedraw(slot, delta.paneId)
            }
        }
    }

    private fun handleSnapshotBegin(begin: RemoteWireFrame.PaneSnapshotBegin) {
        if (begin.paneId != sm.activePaneId) return
        val last = sm.lastSeenSeqByPane[begin.paneId] ?: 0L
        if (begin.snapshotSeq < last) return
        sm.snapshotInFlightFormat = begin.format
        if (!sm.terminalSink.beginSnapshot(begin.paneId, begin.snapshotSeq, begin.format, begin.codec, begin.ghosttyVtVersion)) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "snapshot_begin_failed")
        }
    }

    private fun handleSnapshotChunk(chunk: RemoteWireFrame.PaneSnapshotChunk) {
        if (chunk.paneId != sm.activePaneId) return
        if (!sm.terminalSink.feedSnapshotChunk(chunk.paneId, chunk.snapshotSeq, chunk.chunkIndex, chunk.data)) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "snapshot_chunk_failed")
        }
    }

    private fun handleSnapshotEnd(slot: SessionSlot, end: RemoteWireFrame.PaneSnapshotEnd) {
        if (end.paneId != sm.activePaneId) return
        val last = sm.lastSeenSeqByPane[end.paneId] ?: 0L
        if (end.snapshotSeq < last) return
        val inflated = sm.terminalSink.finishSnapshot(end.paneId, end.snapshotSeq, end.uncompressedSha256, end.uncompressedSize)
        if (inflated == null) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", "snapshot_finish_failed")
            return
        }
        val ok = if (sm.snapshotInFlightFormat == WireFrameCodec.SNAPSHOT_FORMAT_BINARY) {
            val applied = sm.terminalSink.applyBinarySnapshot(inflated)
            if (applied) {
                if (sm.awaitingResyncTelemetryPane == end.paneId) sm.awaitingResyncTelemetryPane = null
                sm.emitEvent(ObservabilitySeamType.RULE_DIVERGENCE, "handoff.resync.path", "snapshot_binary")
                true
            } else {
                if (sm.formatterRetriedPanes.add(end.paneId)) {
                    sm.sendPaneAttach(slot, end.paneId, forceFormatter = true)
                }
                false
            }
        } else {
            val pane = sm.panes.find { it.paneId == end.paneId }
            val applied = sm.terminalSink.applyFormatterSnapshot(
                inflated, pane?.cols ?: sm.desiredCols, pane?.rows ?: sm.desiredRows
            )
            if (applied) {
                if (sm.awaitingResyncTelemetryPane == end.paneId) sm.awaitingResyncTelemetryPane = null
                sm.emitEvent(ObservabilitySeamType.RULE_DIVERGENCE, "handoff.resync.path", "formatter_fallback")
            }
            applied
        }
        if (ok) {
            sm.lastSeenSeqByPane[end.paneId] = end.snapshotSeq
            sm.publishUi()
            maybeSendIdlePromptRedraw(slot, end.paneId)
        }
    }

    private fun handleInputAck(slot: SessionSlot, ack: RemoteWireFrame.InputAck) {
        sm.inputQueue.acknowledge(ack.paneId, ack.clientInstanceId, ack.lastAppliedInputSeq)
        if (sm.pendingReconnectFlushPane == ack.paneId) {
            sm.pendingReconnectFlushPane = null
            val pane = sm.panes.find { it.paneId == ack.paneId }
            if (pane?.leaseHolder == LeaseHolder.MOBILE) {
                flushPendingInputs(slot, ack.paneId)
            }
        }
    }

    private fun handleLeaseState(slot: SessionSlot, ls: RemoteWireFrame.LeaseState) {
        val prevHolder = sm.panes.find { it.paneId == ls.paneId }?.leaseHolder
        sm.panes = sm.panes.map {
            if (it.paneId == ls.paneId) {
                it.copy(leaseHolder = ls.holder, leaseEpoch = ls.leaseEpoch, cols = ls.cols, rows = ls.rows)
            } else {
                it
            }
        }
        if (sm.leaseAcquireInFlightPane == ls.paneId) sm.leaseAcquireInFlightPane = null
        // On fresh takeover (non-Mobile -> Mobile), flush queued input immediately.
        // On reconnect attach when already Mobile, wait for the paired InputAck watermark right behind LeaseState.
        if (ls.paneId == sm.activePaneId && ls.holder == LeaseHolder.MOBILE &&
            (prevHolder != LeaseHolder.MOBILE || sm.pendingReconnectFlushPane != ls.paneId)
        ) {
            flushPendingInputs(slot, ls.paneId)
        }
        sm.publishUi()
        if (sm.awaitingResyncTelemetryPane != ls.paneId) {
            maybeSendIdlePromptRedraw(slot, ls.paneId)
        }
    }

    private fun maybeSendIdlePromptRedraw(slot: SessionSlot, paneId: String) {
        if (sm.idleRedraw.pendingPaneId != paneId || slot !== sm.primary ||
            sm.status != ConnectionStatus.CONNECTED
        ) return
        val pane = sm.panes.find { it.paneId == paneId }
        val ready = sm.idleRedraw.consumeIfReadyAndSafe(
            paneId, sm.activePaneId, sm.awaitingResyncTelemetryPane,
            pane, sm.inputQueue.pendingCount(paneId)
        ) { sm.terminalSink.currentRenderFrame() }
        if (ready) sm.sendUserInput(byteArrayOf(IdlePromptRedrawTracker.CTRL_L))
    }

    private fun flushPendingInputs(slot: SessionSlot, paneId: String) {
        for (item in sm.inputQueue.pendingForPane(paneId)) {
            sm.sendEncrypted(
                slot,
                RemoteWireFrame.PaneInput(item.paneId, item.clientInstanceId, item.clientInputSeq, item.data)
            )
        }
    }

    private fun handleWireError(slot: SessionSlot, err: RemoteWireFrame.Error) {
        sm.lastErrorReason = err.reason
        if (err.reason == "remote_file_open_disabled" ||
            err.reason == "file_denied_by_policy" ||
            err.reason == "file_exceeds_16mib_limit" ||
            err.reason == "file_not_found" ||
            err.reason == "not_a_regular_file" ||
            err.reason == "symlink_rejected"
        ) {
            sm.fileTransferStatus = FileTransferUiState("file", 0L, 0L, err.reason)
        }
        if (err.code != 15) {
            sm.leaseAcquireInFlightPane?.let { sm.idleRedraw.clearIfPane(it) }
        }
        sm.leaseAcquireInFlightPane = null
        if (err.code == 4 || err.code == 5 || err.code == 2) {
            sm.emitEvent(ObservabilitySeamType.BOUNDARY_FAULT, "handoff.codec.limit_exceeded", err.reason)
        } else if (err.code == 7 || err.code == 8) {
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", err.reason)
        }
        if (err.code == 15) {
            sm.activePaneId?.let { pid ->
                if (sm.formatterRetriedPanes.add(pid)) sm.sendPaneAttach(slot, pid, forceFormatter = true)
            }
        }
        sm.publishUi()
    }

    private fun handleRotatePrepare(slot: SessionSlot, rot: RemoteWireFrame.RotatePrepare) {
        if (slot !== sm.primary) return
        val profile = sm.activeProfile ?: return
        val secret = PairingUriValidator.decodeBase64UrlNoPad32(profile.roomSecretB64Url).getOrElse { return }
        val valid = try {
            RoomDerivation.verifyRotatePrepare(secret, slot.epoch, rot.nextEpoch, rot.nextRoomId, rot.nextRoomToken)
        } finally {
            secret.fill(0)
        }
        if (!valid) {
            sm.emitEvent(ObservabilitySeamType.UNSOUND_CONDITION, "handoff.auth.rejected", "forged_rotate_prepare")
            return
        }
        sm.openSlot(profile, rot.nextEpoch, isPairing = false, isOverlap = true)
    }

    private fun handleFileOffer(slot: SessionSlot, offer: RemoteWireFrame.FileOffer) {
        val ackBytes = sm.fileReceiver.onOffer(
            transferId = offer.transferId,
            requestId = offer.requestId,
            filename = offer.filename,
            mimeType = offer.mimeType,
            uncompressedSize = offer.uncompressedSize,
            codec = offer.codec,
            sha256 = offer.uncompressedSha256
        ) ?: return
        val ackFrame = WireFrameCodec.decode(ackBytes).getOrNull() as? RemoteWireFrame.FileAck
        if (ackFrame != null) {
            sm.sendEncrypted(slot, ackFrame)
            sm.fileTransferStatus = if (ackFrame.status == RemoteWireFrame.FileAckStatus.REJECTED) {
                FileTransferUiState(offer.filename, 0L, offer.uncompressedSize, ackFrame.reason)
            } else {
                FileTransferUiState(offer.filename, 0L, offer.uncompressedSize, null)
            }
            sm.activeFileName = offer.filename
            sm.activeFileTotalBytes = offer.uncompressedSize
            sm.publishUi()
        }
    }

    private fun handleFileChunk(slot: SessionSlot, chunk: RemoteWireFrame.FileChunk) {
        val step = sm.fileReceiver.onChunk(
            transferId = chunk.transferId,
            chunkIndex = chunk.chunkIndex,
            isLast = chunk.isLast,
            data = chunk.data
        ) ?: return
        val ackFrame = WireFrameCodec.decode(step.ackFrameBytes).getOrNull() as? RemoteWireFrame.FileAck
        if (ackFrame != null) {
            sm.sendEncrypted(slot, ackFrame)
        }
        val completed = step.completedFile
        if (completed != null) {
            sm.fileTransferStatus = null
            sm.activeFileName = null
            sm.activeFileTotalBytes = 0L
            sm.publishUi()
            sm.callbacks.onFileReceived(completed.filename, completed.mimeType, completed.bytes)
        } else if (ackFrame?.status == RemoteWireFrame.FileAckStatus.REJECTED) {
            sm.fileTransferStatus = FileTransferUiState(
                sm.activeFileName ?: "file",
                0L,
                sm.activeFileTotalBytes,
                ackFrame.reason.ifBlank { "transfer_failed" }
            )
            sm.publishUi()
        } else {
            val prev = sm.fileTransferStatus?.receivedBytes ?: 0L
            sm.fileTransferStatus = FileTransferUiState(
                sm.activeFileName ?: "file",
                prev + chunk.data.size,
                sm.activeFileTotalBytes,
                null
            )
            sm.publishUi()
        }
    }
}
