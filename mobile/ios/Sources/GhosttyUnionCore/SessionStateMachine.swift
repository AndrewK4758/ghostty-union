import Foundation
import Network

public struct FileTransferUiState: Equatable, Sendable {
    public let filename: String
    public let receivedBytes: UInt64
    public let totalBytes: UInt64
    public let error: String?

    public init(filename: String, receivedBytes: UInt64, totalBytes: UInt64, error: String? = nil) {
        self.filename = filename
        self.receivedBytes = receivedBytes
        self.totalBytes = totalBytes
        self.error = error
    }
}

public struct SessionSnapshot: Equatable, Sendable {
    public var status: SessionConnectionState = .disconnected
    public var activeTransportMode: ActiveTransportMode = .none
    public var activeHostId: String?
    public var hostName: String = ""
    public var panes: [PaneSummary] = []
    public var activePaneId: String?
    public var renderFrame: RenderFrame = .empty
    public var lastError: String?
    public var fileTransferStatus: FileTransferUiState?

    public init() {}
}

public protocol SessionStateDelegate: AnyObject {
    func sessionDidUpdate(_ snapshot: SessionSnapshot)
    func sessionDidPair(_ host: PairedHostRecord)
    func sessionDidReceiveFile(url: URL, filename: String, mimeType: String)
    func sessionDidClearSharedFiles()
}

public extension SessionStateDelegate {
    func sessionDidReceiveFile(url: URL, filename: String, mimeType: String) {}
    func sessionDidClearSharedFiles() {}
}

public final class SessionStateMachine: RelayTransportListener {
    private let lock = NSLock()
    private let transportFactory: RelayTransportFactory
    private let nativeBridge: GhosttyUnionNativeBridge?
    private let clockUtcSec: () -> Int64
    private let reconnectQueue: DispatchQueue
    private let clientInstanceId = UUID().uuidString.lowercased()
    private let pathMonitor = NWPathMonitor()
    private var monitorStarted = false

    private var socket: RelaySocket?
    private var noiseSession: NoiseBridgeSession?
    private var terminal: TerminalBridgeHandle?
    private var fileReceiver: FileReceiverBridgeHandle?
    private var activeHost: PairedHostRecord?
    private var snapshot = SessionSnapshot()
    private var isPairingMode = false
    private var pendingMsg1: Data?
    private var nextInputSeq: UInt64 = 1
    private var nextFileRequestId: UInt64 = 1
    private var activeFileName: String?
    private var activeFileTotalBytes: UInt64 = 0
    private var lastSeenSeqByPane: [String: UInt64] = [:]
    private var desiredCols: UInt16 = 80
    private var desiredRows: UInt16 = 24
    private var reconnectAttempt = 0
    private var reconnectWorkItem: DispatchWorkItem?
    private let reconnectDelaysSec: [TimeInterval]

    public weak var delegate: SessionStateDelegate?
    public let keyEncoder = TerminalKeyEncoder()

    public init(
        transportFactory: RelayTransportFactory,
        nativeBridge: GhosttyUnionNativeBridge? = nil,
        clockUtcSec: @escaping () -> Int64 = { Int64(Date().timeIntervalSince1970) },
        reconnectDelaysSec: [TimeInterval] = [1, 2, 4, 8, 15],
        reconnectQueue: DispatchQueue = DispatchQueue(label: "io.github.ghosttyunion.reconnect")
    ) {
        self.transportFactory = transportFactory
        self.nativeBridge = nativeBridge
        self.clockUtcSec = clockUtcSec
        self.reconnectDelaysSec = reconnectDelaysSec.isEmpty ? [1] : reconnectDelaysSec
        self.reconnectQueue = reconnectQueue
    }

    deinit {
        stopNetworkMonitor()
        disconnect()
    }

    public func currentSnapshot() -> SessionSnapshot {
        lock.lock()
        defer { lock.unlock() }
        return snapshot
    }

    public func startNetworkMonitor() {
        lock.lock()
        guard !monitorStarted else { lock.unlock(); return }
        monitorStarted = true
        lock.unlock()
        pathMonitor.pathUpdateHandler = { [weak self] path in
            guard let self else { return }
            let shouldReconnect: Bool
            self.lock.lock()
            if path.status == .satisfied, self.activeHost != nil {
                switch self.snapshot.status {
                case .connected, .reconnecting:
                    shouldReconnect = true
                default:
                    shouldReconnect = false
                }
            } else {
                shouldReconnect = false
            }
            self.lock.unlock()
            if shouldReconnect {
                self.reconnect()
            }
        }
        pathMonitor.start(queue: DispatchQueue(label: "io.github.ghosttyunion.path-monitor"))
    }

    public func stopNetworkMonitor() {
        lock.lock()
        guard monitorStarted else { lock.unlock(); return }
        monitorStarted = false
        lock.unlock()
        pathMonitor.cancel()
    }

    public func startPairing(parsed: ParsedPairingUri) -> Bool {
        guard let bridge = nativeBridge, let kp = bridge.generateKeypair() else {
            let snap: SessionSnapshot
            lock.lock()
            snapshot.status = .authError("Native crypto bridge unavailable")
            snapshot.lastError = "Native crypto bridge unavailable"
            snap = snapshot
            lock.unlock()
            publish(snap)
            return false
        }
        let host = PairedHostRecord(
            hostId: UUID().uuidString.lowercased(),
            hostName: parsed.hostName,
            relayUrl: parsed.relayUrl,
            admitHex64: parsed.admitHex64,
            hostStaticPubB64Url: parsed.hostStaticPubB64Url,
            roomSecretB64Url: parsed.roomSecretB64Url,
            clientPrivateKeyB64Url: kp.privateKeyB64Url,
            clientPublicKeyB64Url: kp.publicKeyB64Url,
            pairedAtUtcSec: clockUtcSec(),
            directEndpoint: parsed.directEndpoint
        )
        let oldSocket: RelaySocket?
        lock.lock()
        cancelReconnectLocked()
        reconnectAttempt = 0
        oldSocket = detachSocketLocked()
        activeHost = host
        isPairingMode = true
        snapshot.activeHostId = host.hostId
        snapshot.hostName = host.hostName
        snapshot.status = .pairing
        snapshot.lastError = nil
        let (req, pendingSnap) = prepareOpenLocked(for: host)
        lock.unlock()

        oldSocket?.close(code: 1000, reason: "closing")
        let opened = transportFactory.open(request: req, listener: self)
        var deferredMsg1: Data?
        lock.lock()
        if activeHost?.hostId == host.hostId && socket == nil {
            socket = opened
            deferredMsg1 = pendingMsg1
            pendingMsg1 = nil
        }
        lock.unlock()
        if let deferredMsg1 { _ = opened.sendBinary(deferredMsg1) }
        publish(pendingSnap)
        return true
    }

    public func connect(host: PairedHostRecord) {
        let oldSocket: RelaySocket?
        let req: RelayConnectRequest
        let pendingSnap: SessionSnapshot
        lock.lock()
        cancelReconnectLocked()
        reconnectAttempt = 0
        oldSocket = detachSocketLocked()
        activeHost = host
        isPairingMode = false
        snapshot.activeHostId = host.hostId
        snapshot.hostName = host.hostName
        snapshot.status = .connecting
        snapshot.lastError = nil
        (req, pendingSnap) = prepareOpenLocked(for: host)
        lock.unlock()

        oldSocket?.close(code: 1000, reason: "closing")
        let opened = transportFactory.open(request: req, listener: self)
        var deferredMsg1: Data?
        lock.lock()
        if activeHost?.hostId == host.hostId && socket == nil {
            socket = opened
            deferredMsg1 = pendingMsg1
            pendingMsg1 = nil
        }
        lock.unlock()
        if let deferredMsg1 { _ = opened.sendBinary(deferredMsg1) }
        publish(pendingSnap)
    }

    public func reconnect() {
        let oldSocket: RelaySocket?
        let req: RelayConnectRequest
        let pendingSnap: SessionSnapshot
        let hostId: String
        lock.lock()
        guard let host = activeHost else { lock.unlock(); return }
        hostId = host.hostId
        cancelReconnectLocked()
        isPairingMode = false
        oldSocket = detachSocketLocked()
        snapshot.status = .reconnecting
        (req, pendingSnap) = prepareOpenLocked(for: host)
        lock.unlock()

        oldSocket?.close(code: 1000, reason: "closing")
        let opened = transportFactory.open(request: req, listener: self)
        var deferredMsg1: Data?
        lock.lock()
        if activeHost?.hostId == hostId && socket == nil {
            socket = opened
            deferredMsg1 = pendingMsg1
            pendingMsg1 = nil
        }
        lock.unlock()
        if let deferredMsg1 { _ = opened.sendBinary(deferredMsg1) }
        publish(pendingSnap)
    }

    public static var sharedFilesDirectory: URL {
        FileManager.default.temporaryDirectory.appendingPathComponent("shared_files", isDirectory: true)
    }

    public static func sanitizeSharedFilename(_ raw: String) -> String {
        let afterSlash = raw.split(separator: "/").last.map(String.init) ?? raw
        let afterBackslash = afterSlash.split(separator: "\\").last.map(String.init) ?? afterSlash
        let cleanedScalars = afterBackslash.unicodeScalars.filter { $0.value >= 0x20 && $0.value != 0x7F }
        let trimmed = String(String.UnicodeScalarView(cleanedScalars)).trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty || trimmed == "." || trimmed == ".." {
            return "file.bin"
        }
        return String(trimmed.prefix(255))
    }

    public static func writeSharedFile(filename: String, data: Data) -> URL? {
        let dir = sharedFilesDirectory
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let url = dir.appendingPathComponent(sanitizeSharedFilename(filename))
            try data.write(to: url, options: .atomic)
            return url
        } catch {
            return nil
        }
    }

    public static func wipeSharedFiles() {
        let dir = sharedFilesDirectory
        if FileManager.default.fileExists(atPath: dir.path) {
            try? FileManager.default.removeItem(at: dir)
        }
    }

    public func disconnect() {
        let oldSocket: RelaySocket?
        let snap: SessionSnapshot
        lock.lock()
        cancelReconnectLocked()
        reconnectAttempt = 0
        oldSocket = detachSocketLocked()
        fileReceiver?.reset()
        activeFileName = nil
        activeFileTotalBytes = 0
        activeHost = nil
        isPairingMode = false
        snapshot = SessionSnapshot()
        snap = snapshot
        lock.unlock()
        oldSocket?.close(code: 1000, reason: "closing")
        Self.wipeSharedFiles()
        delegate?.sessionDidClearSharedFiles()
        publish(snap)
    }

    public func onTransportModeSelected(_ mode: ActiveTransportMode) {
        lock.lock()
        snapshot.activeTransportMode = mode
        let snap = snapshot
        lock.unlock()
        publish(snap)
    }

    public func selectPane(_ paneId: String) {
        var attachToSend: Data?
        let snap: SessionSnapshot?
        lock.lock()
        if snapshot.panes.contains(where: { $0.paneId == paneId }) {
            snapshot.activePaneId = paneId
            attachToSend = buildAttachOuterLocked(paneId: paneId)
            snap = snapshot
        } else {
            snap = nil
        }
        lock.unlock()
        if let attachToSend { sendRawOuter(attachToSend) }
        if let snap { publish(snap) }
    }

    public func sendUserInput(_ bytes: Data) {
        guard !bytes.isEmpty else { return }
        var outer: Data?
        lock.lock()
        if let paneId = snapshot.activePaneId {
            let seq = nextInputSeq
            nextInputSeq += 1
            if case .success(let inner) = WireFrameCodec.encode(
                .paneInput(paneId: paneId, clientInstanceId: clientInstanceId, clientInputSeq: seq, data: bytes)
            ) {
                outer = encryptLocked(inner)
            }
        }
        lock.unlock()
        if let outer { sendRawOuter(outer) }
    }

    @discardableResult
    public func sendClipboardPaste(_ text: String, allowUnsafe: Bool = false) -> Bool {
        lock.lock()
        let encoded = terminal?.encodePaste(text, allowUnsafe: allowUnsafe)
        lock.unlock()
        guard let encoded, !encoded.isEmpty else { return false }
        sendUserInput(encoded)
        return true
    }

    public func requestCreateTab() {
        sendPaneManage(op: .createTab, targetPaneId: "", splitVertical: false)
    }

    public func requestSplitPane(targetPaneId: String, vertical: Bool = false) {
        sendPaneManage(op: .splitPane, targetPaneId: targetPaneId, splitVertical: vertical)
    }

    public func requestCloseExitedPane(targetPaneId: String) {
        sendPaneManage(op: .closeExitedPane, targetPaneId: targetPaneId, splitVertical: false)
    }

    @discardableResult
    public func requestOpenFile(path: String) -> Bool {
        let trimmed = path.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return false }
        var outer: Data?
        let snap: SessionSnapshot?
        lock.lock()
        if snapshot.status == .connected {
            let reqId = nextFileRequestId
            nextFileRequestId += 1
            let paneId = snapshot.activePaneId ?? ""
            if case .success(let inner) = WireFrameCodec.encode(
                .fileOpenRequest(paneId: paneId, path: trimmed, requestId: reqId)
            ) {
                outer = encryptLocked(inner)
                let name = TerminalFileLinkDetector.displayBasename(trimmed)
                snapshot.fileTransferStatus = FileTransferUiState(
                    filename: name,
                    receivedBytes: 0,
                    totalBytes: 0,
                    error: nil
                )
                snap = snapshot
            } else {
                snap = nil
            }
        } else {
            snap = nil
        }
        lock.unlock()
        if let outer { sendRawOuter(outer) }
        if let snap { publish(snap) }
        return outer != nil
    }

    public func dismissFileTransferStatus() {
        lock.lock()
        snapshot.fileTransferStatus = nil
        let snap = snapshot
        lock.unlock()
        publish(snap)
    }

    public func updateViewport(cols: UInt16, rows: UInt16) {
        var outer: Data?
        lock.lock()
        desiredCols = max(20, min(240, cols))
        desiredRows = max(8, min(120, rows))
        _ = terminal?.resize(cols: desiredCols, rows: desiredRows)
        if let pane = snapshot.panes.first(where: { $0.paneId == snapshot.activePaneId }), pane.leaseHolder == .mobile {
            outer = buildLeaseAcquireOuterLocked(paneId: pane.paneId, expectedEpoch: pane.leaseEpoch, force: true)
        }
        lock.unlock()
        if let outer { sendRawOuter(outer) }
    }

    public func takeControl() {
        var outer: Data?
        lock.lock()
        if let pane = snapshot.panes.first(where: { $0.paneId == snapshot.activePaneId }) {
            outer = buildLeaseAcquireOuterLocked(paneId: pane.paneId, expectedEpoch: pane.leaseEpoch, force: true)
        }
        lock.unlock()
        if let outer { sendRawOuter(outer) }
    }

    // MARK: RelayTransportListener

    public func onOpen() {
        var msg1: Data?
        var sock: RelaySocket?
        lock.lock()
        if let noise = noiseSession {
            let built = isPairingMode ? noise.startXX() : noise.startIK()
            if let s = socket {
                sock = s
                msg1 = built
            } else {
                pendingMsg1 = built
            }
        }
        lock.unlock()
        if let msg1 { _ = sock?.sendBinary(msg1) }
    }

    public func onBinaryMessage(_ data: Data) {
        var outboundFrames: [Data] = []
        var pairedHost: PairedHostRecord?
        var snapToPublish: SessionSnapshot?
        var receivedFile: (url: URL, filename: String, mimeType: String)?

        lock.lock()
        guard let noise = noiseSession, let step = noise.handleOuter(data) else {
            lock.unlock()
            return
        }
        if let outbound = step.outboundOuter {
            outboundFrames.append(outbound)
        }
        if step.handshakeCompleted || step.promotedPending {
            cancelReconnectLocked()
            reconnectAttempt = 0
            snapshot.status = .connected
            snapshot.lastError = nil
            if isPairingMode, let host = activeHost {
                isPairingMode = false
                pairedHost = host
            }
            if let paneId = snapshot.activePaneId, let attach = buildAttachOuterLocked(paneId: paneId) {
                outboundFrames.append(attach)
            }
            snapToPublish = snapshot
        }
        if let inner = step.innerFrame {
            let (replies, updatedSnap, completedFile) = handleInnerFrameLocked(inner)
            outboundFrames.append(contentsOf: replies)
            if let updatedSnap { snapToPublish = updatedSnap }
            if let completedFile { receivedFile = completedFile }
        }
        let sock = socket
        lock.unlock()

        for frame in outboundFrames {
            _ = sock?.sendBinary(frame)
        }
        if let pairedHost {
            delegate?.sessionDidPair(pairedHost)
        }
        if let snapToPublish {
            publish(snapToPublish)
        }
        if let receivedFile {
            delegate?.sessionDidReceiveFile(
                url: receivedFile.url,
                filename: receivedFile.filename,
                mimeType: receivedFile.mimeType
            )
        }
    }

    public func onClosed(code: Int, reason: String) {
        let snap: SessionSnapshot
        lock.lock()
        if code == 4001 {
            cancelReconnectLocked()
            snapshot.status = .roleReplaced
            snapshot.lastError = reason
        } else if activeHost != nil {
            snapshot.status = .reconnecting
            scheduleReconnectLocked()
        }
        snap = snapshot
        lock.unlock()
        publish(snap)
    }

    public func onFailure(error: String) {
        let snap: SessionSnapshot
        lock.lock()
        snapshot.lastError = error
        if activeHost == nil {
            cancelReconnectLocked()
            snapshot.status = .disconnected
        } else {
            snapshot.status = .reconnecting
            scheduleReconnectLocked()
        }
        snap = snapshot
        lock.unlock()
        publish(snap)
    }

    // MARK: Private

    private func prepareOpenLocked(for host: PairedHostRecord) -> (RelayConnectRequest, SessionSnapshot) {
        let epoch = RoomEpoch.epoch(forUtcSeconds: clockUtcSec())
        let derived = nativeBridge?.deriveRoom(roomSecretB64Url: host.roomSecretB64Url, epoch: epoch)
        noiseSession = nativeBridge?.createNoiseSession(
            clientPrivateKeyB64Url: host.clientPrivateKeyB64Url,
            expectedHostPubB64Url: host.hostStaticPubB64Url
        )
        if terminal == nil {
            terminal = nativeBridge?.createTerminal(cols: desiredCols, rows: desiredRows)
        }
        if fileReceiver == nil {
            fileReceiver = nativeBridge?.createFileReceiver()
        }
        let req = RelayConnectRequest(
            relayUrl: host.relayUrl,
            roomId: derived?.roomId ?? "",
            roomToken: derived?.roomToken ?? "",
            admitHex64: host.admitHex64,
            directEndpoint: isPairingMode ? "" : host.directEndpoint
        )
        return (req, snapshot)
    }

    private func detachSocketLocked() -> RelaySocket? {
        let old = socket
        socket = nil
        noiseSession = nil
        pendingMsg1 = nil
        return old
    }

    private func cancelReconnectLocked() {
        reconnectWorkItem?.cancel()
        reconnectWorkItem = nil
    }

    private func scheduleReconnectLocked() {
        guard reconnectWorkItem == nil, activeHost != nil else { return }
        let idx = min(reconnectAttempt, reconnectDelaysSec.count - 1)
        let delay = reconnectDelaysSec[idx]
        reconnectAttempt += 1
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.lock.lock()
            self.reconnectWorkItem = nil
            let shouldRun = self.activeHost != nil && self.snapshot.status == .reconnecting
            self.lock.unlock()
            if shouldRun {
                self.reconnect()
            }
        }
        reconnectWorkItem = work
        reconnectQueue.asyncAfter(deadline: .now() + delay, execute: work)
    }

    private func sendRawOuter(_ outer: Data) {
        lock.lock()
        let sock = socket
        lock.unlock()
        _ = sock?.sendBinary(outer)
    }

    private func encryptLocked(_ inner: Data) -> Data? {
        guard let noise = noiseSession, noise.hasActiveTransport else { return nil }
        return noise.encryptInner(inner)
    }

    private func buildAttachOuterLocked(paneId: String) -> Data? {
        let seen = lastSeenSeqByPane[paneId] ?? 0
        guard case .success(let inner) = WireFrameCodec.encode(
            .paneAttach(paneId: paneId, lastSeenSeq: seen, clientInstanceId: clientInstanceId)
        ) else { return nil }
        return encryptLocked(inner)
    }

    private func buildLeaseAcquireOuterLocked(paneId: String, expectedEpoch: UInt64, force: Bool) -> Data? {
        guard case .success(let inner) = WireFrameCodec.encode(
            .leaseAcquire(paneId: paneId, expectedEpoch: expectedEpoch, cols: desiredCols, rows: desiredRows, force: force)
        ) else { return nil }
        return encryptLocked(inner)
    }

    private func sendPaneManage(op: PaneManageOp, targetPaneId: String, splitVertical: Bool) {
        var outer: Data?
        lock.lock()
        if case .success(let inner) = WireFrameCodec.encode(
            .paneManage(op: op, targetPaneId: targetPaneId, cols: desiredCols, rows: desiredRows, splitVertical: splitVertical)
        ) {
            outer = encryptLocked(inner)
        }
        lock.unlock()
        if let outer { sendRawOuter(outer) }
    }

    private func handleInnerFrameLocked(_ raw: Data) -> ([Data], SessionSnapshot?, (URL, String, String)?) {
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

    private func publish(_ snap: SessionSnapshot) {
        delegate?.sessionDidUpdate(snap)
    }
}
