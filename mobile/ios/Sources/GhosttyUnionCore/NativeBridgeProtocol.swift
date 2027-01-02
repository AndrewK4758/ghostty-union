import Foundation

public struct HandshakeStepOutput: Sendable {
    public let outboundOuter: Data?
    public let innerFrame: Data?
    public let handshakeCompleted: Bool
    public let promotedPending: Bool
    public let hasActiveTransport: Bool

    public init(outboundOuter: Data?, innerFrame: Data?, handshakeCompleted: Bool, promotedPending: Bool, hasActiveTransport: Bool) {
        self.outboundOuter = outboundOuter
        self.innerFrame = innerFrame
        self.handshakeCompleted = handshakeCompleted
        self.promotedPending = promotedPending
        self.hasActiveTransport = hasActiveTransport
    }
}

public protocol NoiseBridgeSession: AnyObject {
    func startXX() -> Data?
    func startIK() -> Data?
    func handleOuter(_ outer: Data) -> HandshakeStepOutput?
    func encryptInner(_ inner: Data) -> Data?
    var hasActiveTransport: Bool { get }
}

public protocol TerminalBridgeHandle: AnyObject {
    func feedVt(_ bytes: Data) -> Bool
    func resize(cols: UInt16, rows: UInt16) -> Bool
    func scrollDelta(_ lines: Int32) -> Bool
    func scrollToBottom() -> Bool
    func encodePaste(_ text: String, allowUnsafe: Bool) -> Data?
    func currentRenderFrame() -> RenderFrame
}

public struct DerivedRoomInfo: Equatable, Sendable {
    public let epoch: UInt64
    public let roomId: String
    public let roomToken: String

    public init(epoch: UInt64, roomId: String, roomToken: String) {
        self.epoch = epoch
        self.roomId = roomId
        self.roomToken = roomToken
    }
}

public protocol GhosttyUnionNativeBridge: AnyObject {
    func generateKeypair() -> (privateKeyB64Url: String, publicKeyB64Url: String)?
    func deriveRoom(roomSecretB64Url: String, epoch: UInt64) -> DerivedRoomInfo?
    func decompressDelta(_ payload: Data, codec: UInt8) -> Data?
    func createNoiseSession(clientPrivateKeyB64Url: String, expectedHostPubB64Url: String) -> NoiseBridgeSession?
    func createTerminal(cols: UInt16, rows: UInt16) -> TerminalBridgeHandle?
}

public enum RoomEpoch {
    public static let epochSeconds: UInt64 = 3300

    public static func epoch(forUtcSeconds utc: Int64) -> UInt64 {
        UInt64(max(0, utc)) / epochSeconds
    }
}

public enum NativeBridgeFactory {
    public static var isAvailable: Bool {
        #if canImport(CGhosttyUnionBridge)
        return true
        #else
        return false
        #endif
    }

    public static func makeDefault() -> GhosttyUnionNativeBridge? {
        #if canImport(CGhosttyUnionBridge)
        return CBridgeAdapter()
        #else
        return nil
        #endif
    }
}

#if canImport(CGhosttyUnionBridge)
import CGhosttyUnionBridge

public final class CBridgeAdapter: GhosttyUnionNativeBridge {
    public init() {}

    public func generateKeypair() -> (privateKeyB64Url: String, publicKeyB64Url: String)? {
        var kp = GuIosKeypair()
        var err = GuIosString()
        defer {
            gu_ios_free_keypair(&kp)
            gu_ios_free_string(&err)
        }
        guard gu_ios_generate_keypair(&kp, &err),
              let privPtr = kp.private_key_b64url,
              let pubPtr = kp.public_key_b64url else { return nil }
        return (String(cString: privPtr), String(cString: pubPtr))
    }

    public func deriveRoom(roomSecretB64Url: String, epoch: UInt64) -> DerivedRoomInfo? {
        var room = GuIosDerivedRoom()
        var err = GuIosString()
        defer {
            gu_ios_free_derived_room(&room)
            gu_ios_free_string(&err)
        }
        guard gu_ios_derive_room(roomSecretB64Url, epoch, &room, &err),
              let idPtr = room.room_id,
              let tokPtr = room.room_token else { return nil }
        return DerivedRoomInfo(epoch: room.epoch, roomId: String(cString: idPtr), roomToken: String(cString: tokPtr))
    }

    public func decompressDelta(_ payload: Data, codec: UInt8) -> Data? {
        if codec == WireFrameCodec.codecRaw { return payload }
        guard codec == WireFrameCodec.codecZlib else { return nil }
        var out = GuIosBytes()
        var err = GuIosString()
        defer {
            gu_ios_free_bytes(&out)
            gu_ios_free_string(&err)
        }
        let ok = payload.withUnsafeBytes { raw in
            gu_ios_decompress_delta(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, codec, &out, &err)
        }
        guard ok, let p = out.data else { return nil }
        return Data(bytes: p, count: out.len)
    }

    public func createNoiseSession(clientPrivateKeyB64Url: String, expectedHostPubB64Url: String) -> NoiseBridgeSession? {
        var err = GuIosString()
        defer { gu_ios_free_string(&err) }
        guard let ptr = gu_ios_noise_create(clientPrivateKeyB64Url, expectedHostPubB64Url, &err) else { return nil }
        return CNoiseSession(handle: ptr)
    }

    public func createTerminal(cols: UInt16, rows: UInt16) -> TerminalBridgeHandle? {
        var err = GuIosString()
        defer { gu_ios_free_string(&err) }
        guard let ptr = gu_ios_term_create(cols, rows, &err) else { return nil }
        return CTerminalHandle(handle: ptr)
    }

    private final class CNoiseSession: NoiseBridgeSession {
        private let lock = NSLock()
        private var handle: OpaquePointer?
        init(handle: OpaquePointer) { self.handle = handle }
        deinit {
            lock.lock()
            let h = handle
            handle = nil
            lock.unlock()
            if let h { gu_ios_noise_destroy(h) }
        }

        func startXX() -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuIosBytes()
            var err = GuIosString()
            defer { gu_ios_free_bytes(&out); gu_ios_free_string(&err) }
            guard gu_ios_noise_start_xx(h, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func startIK() -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuIosBytes()
            var err = GuIosString()
            defer { gu_ios_free_bytes(&out); gu_ios_free_string(&err) }
            guard gu_ios_noise_start_ik(h, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func handleOuter(_ outer: Data) -> HandshakeStepOutput? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var step = GuIosHandshakeStep()
            var err = GuIosString()
            defer { gu_ios_free_handshake_step(&step); gu_ios_free_string(&err) }
            let ok = outer.withUnsafeBytes { raw in
                gu_ios_noise_handle_outer(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &step, &err)
            }
            guard ok else { return nil }
            let outData = step.outbound_outer.data.map { Data(bytes: $0, count: step.outbound_outer.len) }
            let inData = step.inner_frame.data.map { Data(bytes: $0, count: step.inner_frame.len) }
            return HandshakeStepOutput(
                outboundOuter: outData,
                innerFrame: inData,
                handshakeCompleted: step.handshake_completed,
                promotedPending: step.promoted_pending,
                hasActiveTransport: step.has_active_transport
            )
        }

        func encryptInner(_ inner: Data) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuIosBytes()
            var err = GuIosString()
            defer { gu_ios_free_bytes(&out); gu_ios_free_string(&err) }
            let ok = inner.withUnsafeBytes { raw in
                gu_ios_noise_encrypt_inner(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &out, &err)
            }
            guard ok, let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        var hasActiveTransport: Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            return gu_ios_noise_has_transport(h)
        }
    }

    private final class CTerminalHandle: TerminalBridgeHandle {
        private let lock = NSLock()
        private var handle: OpaquePointer?
        init(handle: OpaquePointer) { self.handle = handle }
        deinit {
            lock.lock()
            let h = handle
            handle = nil
            lock.unlock()
            if let h { gu_ios_term_destroy(h) }
        }

        func feedVt(_ bytes: Data) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuIosString()
            defer { gu_ios_free_string(&err) }
            return bytes.withUnsafeBytes { raw in
                gu_ios_term_feed(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &err)
            }
        }

        func resize(cols: UInt16, rows: UInt16) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuIosString()
            defer { gu_ios_free_string(&err) }
            return gu_ios_term_resize(h, cols, rows, &err)
        }

        func scrollDelta(_ lines: Int32) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuIosString()
            defer { gu_ios_free_string(&err) }
            return gu_ios_term_scroll_delta(h, lines, &err)
        }

        func scrollToBottom() -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuIosString()
            defer { gu_ios_free_string(&err) }
            return gu_ios_term_scroll_bottom(h, &err)
        }

        func encodePaste(_ text: String, allowUnsafe: Bool) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuIosBytes()
            var err = GuIosString()
            defer { gu_ios_free_bytes(&out); gu_ios_free_string(&err) }
            guard gu_ios_term_encode_paste(h, text, allowUnsafe, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func currentRenderFrame() -> RenderFrame {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return .empty }
            var out = GuIosBytes()
            var err = GuIosString()
            defer { gu_ios_free_bytes(&out); gu_ios_free_string(&err) }
            guard gu_ios_term_pack_render_frame(h, &out, &err), let p = out.data else { return .empty }
            return RenderFrame.decode(Data(bytes: p, count: out.len))
        }
    }
}
#endif
