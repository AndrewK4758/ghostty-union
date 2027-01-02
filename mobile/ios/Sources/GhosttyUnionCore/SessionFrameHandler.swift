import Foundation

internal extension SessionStateMachine {
    func handleInnerFrameLocked(_ raw: Data) -> ([Data], SessionSnapshot?, (URL, String, String)?) {
        guard case .success(let frame) = WireFrameCodec.decode(raw) else { return ([], nil, nil) }
        switch frame {
        case .workspaceState(let panes):
            var replies: [Data] = []
            snapshot.panes = panes
            if snapshot.activePaneId == nil || !panes.contains(where: { $0.paneId == snapshot.activePaneId }) {
                snapshot.activePaneId = panes.first?.paneId
                if let first = snapshot.activePaneId, let attach = buildAttachOuterLocked(paneId: first) {
                    replies.append(attach)
                }
            }
            return (replies, snapshot, nil)
        case .paneDelta(let paneId, let seq, let codec, let data):
            let plain: Data?
            if codec == WireFrameCodec.codecRaw {
                plain = data
            } else if codec == WireFrameCodec.codecZlib {
                plain = nativeBridge?.decompressDelta(data, codec: codec)
            } else {
                plain = nil
            }
            guard let plain else { return ([], nil, nil) }
            lastSeenSeqByPane[paneId] = seq
            if paneId == snapshot.activePaneId, let term = terminal {
                _ = term.feedVt(plain)
                snapshot.renderFrame = term.currentRenderFrame()
                return ([], snapshot, nil)
            }
            return ([], nil, nil)
        case .ping(let nonce):
            if case .success(let pong) = WireFrameCodec.encode(.pong(nonce)),
               let outer = encryptLocked(pong) {
                return ([outer], nil, nil)
            }
            return ([], nil, nil)
        case .error(_, let reason):
            snapshot.lastError = reason
            let fileErrors: Set<String> = [
                "remote_file_open_disabled",
                "file_denied_by_policy",
                "file_exceeds_16mib_limit",
                "file_not_found",
                "not_a_regular_file",
                "symlink_rejected",
            ]
            if fileErrors.contains(reason) {
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: activeFileName ?? "file",
                    receivedBytes: 0,
                    totalBytes: 0,
                    error: reason
                )
            }
            return ([], snapshot, nil)
        case .fileOffer(let transferId, let requestId, let filename, let mimeType, let uncompressedSize, let codec, let sha256):
            guard let receiver = fileReceiver,
                  let ackBytes = receiver.onOffer(
                      transferId: transferId,
                      requestId: requestId,
                      filename: filename,
                      mimeType: mimeType,
                      uncompressedSize: uncompressedSize,
                      codec: codec,
                      sha256: sha256
                  ) else {
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: filename,
                    receivedBytes: 0,
                    totalBytes: uncompressedSize,
                    error: "file_receiver_unavailable"
                )
                return ([], snapshot, nil)
            }
            var replies: [Data] = []
            if let outer = encryptLocked(ackBytes) {
                replies.append(outer)
            }
            activeFileName = filename
            activeFileTotalBytes = uncompressedSize
            if case .success(.fileAck(_, let status, _, let reason)) = WireFrameCodec.decode(ackBytes),
               status == .rejected {
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: filename,
                    receivedBytes: 0,
                    totalBytes: uncompressedSize,
                    error: reason.isEmpty ? "rejected_offer" : reason
                )
            } else {
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: filename,
                    receivedBytes: 0,
                    totalBytes: uncompressedSize,
                    error: nil
                )
            }
            return (replies, snapshot, nil)
        case .fileChunk(let transferId, let chunkIndex, let isLast, let data):
            guard let receiver = fileReceiver,
                  let step = receiver.onChunk(
                      transferId: transferId,
                      chunkIndex: chunkIndex,
                      isLast: isLast,
                      data: data
                  ) else {
                return ([], nil, nil)
            }
            var replies: [Data] = []
            if let outer = encryptLocked(step.ackFrame) {
                replies.append(outer)
            }
            if let completed = step.completedFile {
                activeFileName = nil
                activeFileTotalBytes = 0
                if let url = Self.writeSharedFile(filename: completed.filename, data: completed.payload) {
                    snapshot.fileTransferStatus = nil
                    return (replies, snapshot, (url, completed.filename, completed.mimeType))
                }
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: completed.filename,
                    receivedBytes: 0,
                    totalBytes: 0,
                    error: "write_failed"
                )
                return (replies, snapshot, nil)
            }
            if case .success(.fileAck(_, let status, _, let reason)) = WireFrameCodec.decode(step.ackFrame),
               status == .rejected {
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: activeFileName ?? "file",
                    receivedBytes: 0,
                    totalBytes: activeFileTotalBytes,
                    error: reason.isEmpty ? "transfer_failed" : reason
                )
                activeFileName = nil
                activeFileTotalBytes = 0
                return (replies, snapshot, nil)
            }
            let prev = snapshot.fileTransferStatus?.receivedBytes ?? 0
            snapshot.fileTransferStatus = FileTransferUiState(
                filename: activeFileName ?? "file",
                receivedBytes: prev + UInt64(data.count),
                totalBytes: activeFileTotalBytes,
                error: nil
            )
            return (replies, snapshot, nil)
        default:
            return ([], nil, nil)
        }
    }
}
