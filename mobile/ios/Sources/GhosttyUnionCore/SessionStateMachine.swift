import Foundation
import Network

public struct SessionSnapshot: Equatable, Sendable {
    public var status: SessionConnectionState = .disconnected
    public var activeTransportMode: ActiveTransportMode = .none
    public var activeHostId: String?
    public var hostName: String = ""
    public var panes: [PaneSummary] = []
    public var activePaneId: String?
    public var renderFrame: RenderFrame = .empty
    public var lastError: String?

    public init() {}
}

public protocol SessionStateDelegate: AnyObject {
    func sessionDidUpdate(_ snapshot: SessionSnapshot)
    func sessionDidPair(_ host: PairedHostRecord)
}

public final class SessionStateMachine: RelayTransportListener {
    private let transportFactory: RelayTransportFactory
    private let nativeBridge: GhosttyUnionNativeBridge?
    private let clockUtcSec: () -> Int64
    private let clientInstanceId = UUID().uuidString.lowercased()
    private let pathMonitor = NWPathMonitor()
    private var monitorStarted = false

    private var socket: RelaySocket?
    private var noiseSession: NoiseBridgeSession?
    private var terminal: TerminalBridgeHandle?
    private var activeHost: PairedHostRecord?
    private var snapshot = SessionSnapshot()
    private var isPairingMode = false
    private var nextInputSeq: UInt64 = 1
    private var lastSeenSeqByPane: [String: UInt64] = [:]
    private var desiredCols: UInt16 = 80
    private var desiredRows: UInt16 = 24

    public weak var delegate: SessionStateDelegate?
    public let keyEncoder = TerminalKeyEncoder()

    public init(
        transportFactory: RelayTransportFactory,
        nativeBridge: GhosttyUnionNativeBridge? = nil,
        clockUtcSec: @escaping () -> Int64 = { Int64(Date().timeIntervalSince1970) }
    ) {
        self.transportFactory = transportFactory
        self.nativeBridge = nativeBridge
        self.clockUtcSec = clockUtcSec
    }

    deinit {
        stopNetworkMonitor()
        disconnect()
    }

    public func currentSnapshot() -> SessionSnapshot { snapshot }

    public func startNetworkMonitor() {
        guard !monitorStarted else { return }
        monitorStarted = true
        pathMonitor.pathUpdateHandler = { [weak self] path in
            guard let self else { return }
            if path.status == .satisfied, self.activeHost != nil {
                if case .connected = self.snapshot.status {
                    self.reconnect()
                }
            }
        }
        pathMonitor.start(queue: DispatchQueue(label: "io.github.ghosttyunion.path-monitor"))
    }

    public func stopNetworkMonitor() {
        guard monitorStarted else { return }
        monitorStarted = false
        pathMonitor.cancel()
    }

    public func startPairing(parsed: ParsedPairingUri) -> Bool {
        guard let bridge = nativeBridge, let kp = bridge.generateKeypair() else {
            snapshot.status = .authError("Native crypto bridge unavailable")
            snapshot.lastError = "Native crypto bridge unavailable"
            publish()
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
        disconnectSocketOnly()
        activeHost = host
        isPairingMode = true
        snapshot.activeHostId = host.hostId
        snapshot.hostName = host.hostName
        snapshot.status = .pairing
        snapshot.lastError = nil
        openConnection(for: host)
        publish()
        return socket != nil
    }

    public func connect(host: PairedHostRecord) {
        disconnectSocketOnly()
        activeHost = host
        isPairingMode = false
        snapshot.activeHostId = host.hostId
        snapshot.hostName = host.hostName
        snapshot.status = .connecting
        snapshot.lastError = nil
        openConnection(for: host)
        publish()
    }

    public func reconnect() {
        guard let host = activeHost else { return }
        isPairingMode = false
        disconnectSocketOnly()
        snapshot.status = .reconnecting
        openConnection(for: host)
        publish()
    }

    public func disconnect() {
        disconnectSocketOnly()
        activeHost = nil
        isPairingMode = false
        snapshot = SessionSnapshot()
        publish()
    }

    public func onTransportModeSelected(_ mode: ActiveTransportMode) {
        snapshot.activeTransportMode = mode
        publish()
    }

    public func selectPane(_ paneId: String) {
        guard snapshot.panes.contains(where: { $0.paneId == paneId }) else { return }
        snapshot.activePaneId = paneId
        sendAttach(paneId: paneId)
        publish()
    }

    public func sendUserInput(_ bytes: Data) {
        guard let paneId = snapshot.activePaneId, !bytes.isEmpty else { return }
        let seq = nextInputSeq
        nextInputSeq += 1
        if case .success(let inner) = WireFrameCodec.encode(
            .paneInput(paneId: paneId, clientInstanceId: clientInstanceId, clientInputSeq: seq, data: bytes)
        ) {
            sendEncrypted(inner)
        }
    }

    public func requestCreateTab() {
        sendPaneManage(op: .createTab, targetPaneId: "", cols: desiredCols, rows: desiredRows, splitVertical: false)
    }

    public func requestSplitPane(targetPaneId: String, vertical: Bool = false) {
        sendPaneManage(op: .splitPane, targetPaneId: targetPaneId, cols: desiredCols, rows: desiredRows, splitVertical: vertical)
    }

    public func requestCloseExitedPane(targetPaneId: String) {
        sendPaneManage(op: .closeExitedPane, targetPaneId: targetPaneId, cols: desiredCols, rows: desiredRows, splitVertical: false)
    }

    public func updateViewport(cols: UInt16, rows: UInt16) {
        desiredCols = max(20, min(240, cols))
        desiredRows = max(8, min(120, rows))
        _ = terminal?.resize(cols: desiredCols, rows: desiredRows)
        if let pane = snapshot.panes.first(where: { $0.paneId == snapshot.activePaneId }), pane.leaseHolder == .mobile {
            sendLeaseAcquire(paneId: pane.paneId, expectedEpoch: pane.leaseEpoch, force: true)
        }
    }

    public func takeControl() {
        guard let pane = snapshot.panes.first(where: { $0.paneId == snapshot.activePaneId }) else { return }
        sendLeaseAcquire(paneId: pane.paneId, expectedEpoch: pane.leaseEpoch, force: true)
    }

    // MARK: RelayTransportListener

    public func onOpen() {
        guard let noise = noiseSession else { return }
        let msg1 = isPairingMode ? noise.startXX() : noise.startIK()
        if let msg1 { _ = socket?.sendBinary(msg1) }
    }

    public func onBinaryMessage(_ data: Data) {
        guard let noise = noiseSession, let step = noise.handleOuter(data) else { return }
        if let outbound = step.outboundOuter {
            _ = socket?.sendBinary(outbound)
        }
        if step.handshakeCompleted || step.promotedPending {
            snapshot.status = .connected
            if isPairingMode, let host = activeHost {
                isPairingMode = false
                delegate?.sessionDidPair(host)
            }
            if let paneId = snapshot.activePaneId {
                sendAttach(paneId: paneId)
            }
            publish()
        }
        if let inner = step.innerFrame {
            handleInnerFrame(inner)
        }
    }

    public func onClosed(code: Int, reason: String) {
        if code == 4001 {
            snapshot.status = .roleReplaced
            snapshot.lastError = reason
        } else if activeHost != nil {
            snapshot.status = .reconnecting
        }
        publish()
    }

    public func onFailure(error: String) {
        snapshot.lastError = error
        snapshot.status = (activeHost == nil) ? .disconnected : .reconnecting
        publish()
    }

    // MARK: Private

    private func openConnection(for host: PairedHostRecord) {
        let epoch = RoomEpoch.epoch(forUtcSeconds: clockUtcSec())
        let derived = nativeBridge?.deriveRoom(roomSecretB64Url: host.roomSecretB64Url, epoch: epoch)
        noiseSession = nativeBridge?.createNoiseSession(
            clientPrivateKeyB64Url: host.clientPrivateKeyB64Url,
            expectedHostPubB64Url: host.hostStaticPubB64Url
        )
        if terminal == nil {
            terminal = nativeBridge?.createTerminal(cols: desiredCols, rows: desiredRows)
        }
        let req = RelayConnectRequest(
            relayUrl: host.relayUrl,
            roomId: derived?.roomId ?? "",
            roomToken: derived?.roomToken ?? "",
            admitHex64: host.admitHex64,
            directEndpoint: isPairingMode ? "" : host.directEndpoint
        )
        socket = transportFactory.open(request: req, listener: self)
    }

    private func disconnectSocketOnly() {
        socket?.close(code: 1000, reason: "closing")
        socket = nil
        noiseSession = nil
    }

    private func sendEncrypted(_ inner: Data) {
        guard let noise = noiseSession, noise.hasActiveTransport,
              let outer = noise.encryptInner(inner) else { return }
        _ = socket?.sendBinary(outer)
    }

    private func sendAttach(paneId: String) {
        let seen = lastSeenSeqByPane[paneId] ?? 0
        if case .success(let inner) = WireFrameCodec.encode(
            .paneAttach(paneId: paneId, lastSeenSeq: seen, clientInstanceId: clientInstanceId)
        ) {
            sendEncrypted(inner)
        }
    }

    private func sendLeaseAcquire(paneId: String, expectedEpoch: UInt64, force: Bool) {
        if case .success(let inner) = WireFrameCodec.encode(
            .leaseAcquire(paneId: paneId, expectedEpoch: expectedEpoch, cols: desiredCols, rows: desiredRows, force: force)
        ) {
            sendEncrypted(inner)
        }
    }

    private func sendPaneManage(op: PaneManageOp, targetPaneId: String, cols: UInt16, rows: UInt16, splitVertical: Bool) {
        if case .success(let inner) = WireFrameCodec.encode(
            .paneManage(op: op, targetPaneId: targetPaneId, cols: cols, rows: rows, splitVertical: splitVertical)
        ) {
            sendEncrypted(inner)
        }
    }

    private func handleInnerFrame(_ raw: Data) {
        guard case .success(let frame) = WireFrameCodec.decode(raw) else { return }
        switch frame {
        case .workspaceState(let panes):
            snapshot.panes = panes
            if snapshot.activePaneId == nil || !panes.contains(where: { $0.paneId == snapshot.activePaneId }) {
                snapshot.activePaneId = panes.first?.paneId
                if let first = snapshot.activePaneId { sendAttach(paneId: first) }
            }
            publish()
        case .paneDelta(let paneId, let seq, let codec, let data):
            guard codec == WireFrameCodec.codecRaw else { return }
            lastSeenSeqByPane[paneId] = seq
            if paneId == snapshot.activePaneId, let term = terminal {
                _ = term.feedVt(data)
                snapshot.renderFrame = term.currentRenderFrame()
                publish()
            }
        case .ping(let nonce):
            if case .success(let pong) = WireFrameCodec.encode(.pong(nonce)) { sendEncrypted(pong) }
        case .error(_, let reason):
            snapshot.lastError = reason
            publish()
        default:
            break
        }
    }

    private func publish() {
        delegate?.sessionDidUpdate(snapshot)
    }
}
