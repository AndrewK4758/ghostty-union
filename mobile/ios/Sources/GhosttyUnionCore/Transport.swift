import Foundation
import Network

public protocol RelayTransportListener: AnyObject {
    func onOpen()
    func onBinaryMessage(_ data: Data)
    func onClosed(code: Int, reason: String)
    func onFailure(error: String)
}

public protocol RelaySocket: AnyObject {
    func sendBinary(_ data: Data) -> Bool
    func close(code: Int, reason: String)
}

public struct RelayConnectRequest: Sendable {
    public let relayUrl: String
    public let roomId: String
    public let roomToken: String
    public let admitHex64: String
    public let directEndpoint: String

    public init(relayUrl: String, roomId: String, roomToken: String, admitHex64: String, directEndpoint: String = "") {
        self.relayUrl = relayUrl
        self.roomId = roomId
        self.roomToken = roomToken
        self.admitHex64 = admitHex64
        self.directEndpoint = directEndpoint
    }
}

public protocol RelayTransportFactory: AnyObject {
    func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket
}

/// Raw TCP length-prefixed Noise_IK transport ([u32be len][outer envelope]).
public final class DirectNoiseTcpTransport: RelayTransportFactory {
    public init() {}

    public func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
        DirectTcpSocket(endpoint: request.directEndpoint, listener: listener)
    }

    private final class DirectTcpSocket: RelaySocket {
        private let queue = DispatchQueue(label: "io.github.ghosttyunion.direct-tcp")
        private var connection: NWConnection?
        private var rxBuffer = Data()
        private var closed = false
        private weak var listener: RelayTransportListener?

        init(endpoint: String, listener: RelayTransportListener) {
            self.listener = listener
            guard let (hostStr, portNum) = Self.splitHostPort(endpoint),
                  let port = NWEndpoint.Port(rawValue: portNum) else {
                listener.onFailure(error: "invalid_direct_endpoint")
                return
            }
            let conn = NWConnection(host: NWEndpoint.Host(hostStr), port: port, using: .tcp)
            self.connection = conn
            conn.stateUpdateHandler = { [weak self] state in
                guard let self, !self.closed else { return }
                switch state {
                case .ready:
                    self.listener?.onOpen()
                    self.receiveLoop()
                case .failed(let err):
                    self.closed = true
                    self.listener?.onFailure(error: err.localizedDescription)
                case .cancelled:
                    if !self.closed {
                        self.closed = true
                        self.listener?.onClosed(code: 1000, reason: "cancelled")
                    }
                default:
                    break
                }
            }
            conn.start(queue: queue)
        }

        private func receiveLoop() {
            connection?.receive(minimumIncompleteLength: 1, maximumLength: 65536) { [weak self] content, _, isComplete, error in
                guard let self, !self.closed else { return }
                if let content, !content.isEmpty {
                    self.rxBuffer.append(content)
                    self.drainFrames()
                }
                if let error {
                    self.closed = true
                    self.listener?.onFailure(error: error.localizedDescription)
                    return
                }
                if isComplete {
                    self.closed = true
                    self.listener?.onClosed(code: 1000, reason: "eof")
                    return
                }
                self.receiveLoop()
            }
        }

        private func drainFrames() {
            while rxBuffer.count >= 4 {
                let b0 = UInt32(rxBuffer[rxBuffer.startIndex])
                let b1 = UInt32(rxBuffer[rxBuffer.startIndex + 1])
                let b2 = UInt32(rxBuffer[rxBuffer.startIndex + 2])
                let b3 = UInt32(rxBuffer[rxBuffer.startIndex + 3])
                let frameLen = Int((b0 << 24) | (b1 << 16) | (b2 << 8) | b3)
                if frameLen <= 0 || frameLen > 1_048_598 {
                    closed = true
                    connection?.cancel()
                    listener?.onFailure(error: "direct_frame_len_invalid")
                    return
                }
                if rxBuffer.count < 4 + frameLen { break }
                let start = rxBuffer.startIndex + 4
                let end = start + frameLen
                let payload = Data(rxBuffer[start..<end])
                rxBuffer.removeSubrange(rxBuffer.startIndex..<end)
                listener?.onBinaryMessage(payload)
            }
        }

        func sendBinary(_ data: Data) -> Bool {
            guard let conn = connection, !closed else { return false }
            let n = UInt32(data.count)
            var framed = Data(capacity: 4 + data.count)
            framed.append(UInt8((n >> 24) & 0xFF))
            framed.append(UInt8((n >> 16) & 0xFF))
            framed.append(UInt8((n >> 8) & 0xFF))
            framed.append(UInt8(n & 0xFF))
            framed.append(data)
            conn.send(content: framed, completion: .contentProcessed { _ in })
            return true
        }

        func close(code: Int, reason: String) {
            queue.async { [weak self] in
                guard let self, !self.closed else { return }
                self.closed = true
                self.connection?.cancel()
                self.listener?.onClosed(code: code, reason: reason)
            }
        }

        private static func splitHostPort(_ ep: String) -> (String, UInt16)? {
            guard PairingUriValidator.validateDirectEndpoint(ep) else { return nil }
            if ep.hasPrefix("[") {
                guard let close = ep.firstIndex(of: "]") else { return nil }
                let host = String(ep[ep.index(after: ep.startIndex)..<close])
                let portStr = String(ep[ep.index(ep.index(after: close), offsetBy: 1)...])
                guard let port = UInt16(portStr) else { return nil }
                return (host, port)
            }
            guard let colon = ep.lastIndex(of: ":") else { return nil }
            let host = String(ep[..<colon])
            guard let port = UInt16(String(ep[ep.index(after: colon)...])) else { return nil }
            return (host, port)
        }
    }
}

/// TLS WebSocket transport targeting the blind relay (strict wss://).
public final class RelayWebSocketTransport: RelayTransportFactory {
    private let allowLoopbackWs: Bool

    public init(allowLoopbackWs: Bool = false) {
        self.allowLoopbackWs = allowLoopbackWs
    }

    public func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
        guard PairingUriValidator.validateRelayUrl(request.relayUrl, allowLoopbackWs: allowLoopbackWs),
              var comps = URLComponents(string: request.relayUrl) else {
            listener.onFailure(error: "invalid_relay_url")
            return ClosedSocket()
        }
        var items = comps.queryItems ?? []
        items.append(URLQueryItem(name: "room", value: request.roomId))
        items.append(URLQueryItem(name: "role", value: "mobile"))
        comps.queryItems = items
        guard let url = comps.url else {
            listener.onFailure(error: "invalid_relay_url")
            return ClosedSocket()
        }
        var req = URLRequest(url: url)
        req.setValue("Bearer \(request.admitHex64)", forHTTPHeaderField: "Authorization")
        req.setValue(request.roomToken, forHTTPHeaderField: "X-Room-Token")

        let session = URLSession(configuration: .ephemeral)
        let task = session.webSocketTask(with: req)
        let sock = WsSocket(task: task, session: session, listener: listener)
        task.resume()
        listener.onOpen()
        sock.receiveLoop()
        return sock
    }

    private final class ClosedSocket: RelaySocket {
        func sendBinary(_ data: Data) -> Bool { false }
        func close(code: Int, reason: String) {}
    }

    private final class WsSocket: RelaySocket {
        private let task: URLSessionWebSocketTask
        private let session: URLSession
        private weak var listener: RelayTransportListener?
        private var closed = false

        init(task: URLSessionWebSocketTask, session: URLSession, listener: RelayTransportListener) {
            self.task = task
            self.session = session
            self.listener = listener
        }

        func receiveLoop() {
            task.receive { [weak self] result in
                guard let self, !self.closed else { return }
                switch result {
                case .success(let msg):
                    if case .data(let data) = msg {
                        self.listener?.onBinaryMessage(data)
                    }
                    self.receiveLoop()
                case .failure(let err):
                    self.closed = true
                    self.listener?.onFailure(error: err.localizedDescription)
                }
            }
        }

        func sendBinary(_ data: Data) -> Bool {
            guard !closed else { return false }
            task.send(.data(data)) { _ in }
            return true
        }

        func close(code: Int, reason: String) {
            guard !closed else { return }
            closed = true
            let closeCode = URLSessionWebSocketTask.CloseCode(rawValue: code) ?? .normalClosure
            task.cancel(with: closeCode, reason: reason.data(using: .utf8))
            session.finishTasksAndInvalidate()
        }
    }
}

/// Optional direct LAN/WireGuard TCP fast-path with automatic failover to the blind wss:// relay.
public final class FallbackRelayTransport: RelayTransportFactory {
    public let directTransport: RelayTransportFactory
    public let relayTransport: RelayTransportFactory
    public let failoverTimeoutSec: TimeInterval
    private let onTransportSelected: ((ActiveTransportMode) -> Void)?

    public init(
        directTransport: RelayTransportFactory = DirectNoiseTcpTransport(),
        relayTransport: RelayTransportFactory = RelayWebSocketTransport(),
        failoverTimeoutSec: TimeInterval = 2.5,
        onTransportSelected: ((ActiveTransportMode) -> Void)? = nil
    ) {
        self.directTransport = directTransport
        self.relayTransport = relayTransport
        self.failoverTimeoutSec = failoverTimeoutSec
        self.onTransportSelected = onTransportSelected
    }

    public func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
        if request.directEndpoint.isEmpty || !PairingUriValidator.validateDirectEndpoint(request.directEndpoint) {
            onTransportSelected?(.relay)
            return relayTransport.open(request: request, listener: listener)
        }
        return FallbackSocket(
            request: request,
            directTransport: directTransport,
            relayTransport: relayTransport,
            failoverTimeoutSec: failoverTimeoutSec,
            listener: listener,
            onSelected: onTransportSelected
        )
    }

    private final class FallbackSocket: RelaySocket, RelayTransportListener {
        private let lock = NSLock()
        private let request: RelayConnectRequest
        private let relayTransport: RelayTransportFactory
        private weak var upstream: RelayTransportListener?
        private let onSelected: ((ActiveTransportMode) -> Void)?
        private var directSocket: RelaySocket?
        private var relaySocket: RelaySocket?
        private var relayForwarder: RelayUpstreamForwarder?
        private var pendingOutbound: [Data] = []
        private var receivedDirectReply = false
        private var fellBackToRelay = false
        private var upstreamOpened = false
        private var closed = false
        private var timer: DispatchSourceTimer?

        init(
            request: RelayConnectRequest,
            directTransport: RelayTransportFactory,
            relayTransport: RelayTransportFactory,
            failoverTimeoutSec: TimeInterval,
            listener: RelayTransportListener,
            onSelected: ((ActiveTransportMode) -> Void)?
        ) {
            self.request = request
            self.relayTransport = relayTransport
            self.upstream = listener
            self.onSelected = onSelected
            self.onSelected?(.direct)
            self.directSocket = directTransport.open(request: request, listener: self)

            let t = DispatchSource.makeTimerSource(queue: .global())
            t.schedule(deadline: .now() + failoverTimeoutSec)
            t.setEventHandler { [weak self] in
                self?.triggerFallbackIfNeeded(reason: "direct_timeout")
            }
            self.timer = t
            t.resume()
        }

        func sendBinary(_ data: Data) -> Bool {
            lock.lock()
            if closed { lock.unlock(); return false }
            if fellBackToRelay, let r = relaySocket {
                lock.unlock()
                return r.sendBinary(data)
            }
            if !receivedDirectReply {
                pendingOutbound.append(data)
            }
            let d = directSocket
            lock.unlock()
            return d?.sendBinary(data) ?? false
        }

        func close(code: Int, reason: String) {
            lock.lock()
            if closed { lock.unlock(); return }
            closed = true
            timer?.cancel()
            timer = nil
            let d = directSocket
            let r = relaySocket
            directSocket = nil
            relaySocket = nil
            relayForwarder = nil
            lock.unlock()
            d?.close(code: code, reason: reason)
            r?.close(code: code, reason: reason)
        }

        private func markUpstreamOpenIfNeeded() -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard !closed, !upstreamOpened else { return false }
            upstreamOpened = true
            return true
        }

        func onOpen() {
            lock.lock()
            let canForward = !closed && !fellBackToRelay && !upstreamOpened
            if canForward { upstreamOpened = true }
            lock.unlock()
            if canForward { upstream?.onOpen() }
        }

        func onBinaryMessage(_ data: Data) {
            lock.lock()
            if closed || fellBackToRelay { lock.unlock(); return }
            if !receivedDirectReply {
                receivedDirectReply = true
                timer?.cancel()
                timer = nil
                pendingOutbound.removeAll()
                onSelected?(.direct)
            }
            lock.unlock()
            upstream?.onBinaryMessage(data)
        }

        func onClosed(code: Int, reason: String) {
            lock.lock()
            let shouldFallback = !closed && !fellBackToRelay && !receivedDirectReply
            lock.unlock()
            if shouldFallback {
                triggerFallbackIfNeeded(reason: reason)
                return
            }
            upstream?.onClosed(code: code, reason: reason)
        }

        func onFailure(error: String) {
            lock.lock()
            let shouldFallback = !closed && !fellBackToRelay && !receivedDirectReply
            lock.unlock()
            if shouldFallback {
                triggerFallbackIfNeeded(reason: error)
                return
            }
            upstream?.onFailure(error: error)
        }

        private func triggerFallbackIfNeeded(reason: String) {
            lock.lock()
            if closed || fellBackToRelay || receivedDirectReply {
                lock.unlock()
                return
            }
            fellBackToRelay = true
            timer?.cancel()
            timer = nil
            let d = directSocket
            directSocket = nil
            let buffered = pendingOutbound
            pendingOutbound.removeAll()
            let forwarder = RelayUpstreamForwarder(owner: self)
            relayForwarder = forwarder
            lock.unlock()

            onSelected?(.relay)
            let r = relayTransport.open(request: request, listener: forwarder)
            var closeRelayNow = false
            lock.lock()
            if closed {
                relayForwarder = nil
                closeRelayNow = true
            } else {
                relaySocket = r
            }
            lock.unlock()

            d?.close(code: 1000, reason: "fallback_\(reason)")
            if closeRelayNow {
                r.close(code: 1000, reason: "closed")
                return
            }
            for pkt in buffered {
                _ = r.sendBinary(pkt)
            }
        }

        private final class RelayUpstreamForwarder: RelayTransportListener {
            weak var owner: FallbackSocket?
            init(owner: FallbackSocket) { self.owner = owner }
            func onOpen() {
                if owner?.markUpstreamOpenIfNeeded() == true {
                    owner?.upstream?.onOpen()
                }
            }
            func onBinaryMessage(_ data: Data) { owner?.upstream?.onBinaryMessage(data) }
            func onClosed(code: Int, reason: String) { owner?.upstream?.onClosed(code: code, reason: reason) }
            func onFailure(error: String) { owner?.upstream?.onFailure(error: error) }
        }
    }
}
