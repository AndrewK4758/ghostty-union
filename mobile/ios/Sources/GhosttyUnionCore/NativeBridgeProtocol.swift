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

public protocol SnapshotAssemblerBridgeHandle: AnyObject {
    func begin(paneId: String, snapshotSeq: UInt64, format: UInt8, codec: UInt8, vtVersion: String) -> Bool
    func feed(paneId: String, snapshotSeq: UInt64, chunkIndex: UInt32, data: Data) -> Bool
    func finish(paneId: String, snapshotSeq: UInt64, sha256: Data, uncompressedSize: UInt64) -> Data?
    func reset()
}

public struct CompletedRemoteFileInfo: Equatable, Sendable {
    public let transferId: String
    public let requestId: UInt64
    public let filename: String
    public let mimeType: String
    public let payload: Data

    public init(transferId: String, requestId: UInt64, filename: String, mimeType: String, payload: Data) {
        self.transferId = transferId
        self.requestId = requestId
        self.filename = filename
        self.mimeType = mimeType
        self.payload = payload
    }
}

public struct FileReceiverStepOutput: Equatable, Sendable {
    public let ackFrame: Data
    public let completedFile: CompletedRemoteFileInfo?

    public init(ackFrame: Data, completedFile: CompletedRemoteFileInfo?) {
        self.ackFrame = ackFrame
        self.completedFile = completedFile
    }
}

public protocol FileReceiverBridgeHandle: AnyObject {
    func onOffer(
        transferId: String,
        requestId: UInt64,
        filename: String,
        mimeType: String,
        uncompressedSize: UInt64,
        codec: UInt8,
        sha256: Data
    ) -> Data?
    func onChunk(
        transferId: String,
        chunkIndex: UInt32,
        isLast: Bool,
        data: Data
    ) -> FileReceiverStepOutput?
    func reset()
}

public protocol TerminalBridgeHandle: AnyObject {
    func feedVt(_ bytes: Data) -> Bool
    func resize(cols: UInt16, rows: UInt16) -> Bool
    func scrollDelta(_ lines: Int32) -> Bool
    func scrollToBottom() -> Bool
    func encodePaste(_ text: String, allowUnsafe: Bool) -> Data?
    func currentRenderFrame() -> RenderFrame
    func applyBinarySnapshot(_ bytes: Data) -> Bool
    func applyFormatterSnapshot(_ bytes: Data, cols: UInt16, rows: UInt16) -> Bool
    func encodeMouseEvent(action: UInt8, button: UInt8, col: UInt16, row: UInt16, mods: UInt16) -> Data?
    func isCompressHistorySupported() -> Bool
}

public extension TerminalBridgeHandle {
    func applyBinarySnapshot(_ bytes: Data) -> Bool { false }
    func applyFormatterSnapshot(_ bytes: Data, cols: UInt16, rows: UInt16) -> Bool { false }
    func encodeMouseEvent(action: UInt8, button: UInt8, col: UInt16, row: UInt16, mods: UInt16) -> Data? { nil }
    func isCompressHistorySupported() -> Bool { false }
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
    func parsePairingUri(_ uri: String, allowLoopbackWs: Bool) -> ParsedPairingUri?
    func validateDirectEndpoint(_ endpoint: String) -> Bool
    func verifyRotatePrepare(
        roomSecretB64Url: String,
        currentEpoch: UInt64,
        nextEpoch: UInt64,
        nextRoomId: String,
        nextRoomToken: String
    ) -> Bool
    func createSnapshotAssembler() -> SnapshotAssemblerBridgeHandle?
    func createFileReceiver() -> FileReceiverBridgeHandle?
}

public extension GhosttyUnionNativeBridge {
    func parsePairingUri(_ uri: String, allowLoopbackWs: Bool) -> ParsedPairingUri? { nil }
    func validateDirectEndpoint(_ endpoint: String) -> Bool { false }
    func verifyRotatePrepare(
        roomSecretB64Url: String,
        currentEpoch: UInt64,
        nextEpoch: UInt64,
        nextRoomId: String,
        nextRoomToken: String
    ) -> Bool { false }
    func createSnapshotAssembler() -> SnapshotAssemblerBridgeHandle? { nil }
    func createFileReceiver() -> FileReceiverBridgeHandle? { nil }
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

    public func parsePairingUri(_ uri: String, allowLoopbackWs: Bool) -> ParsedPairingUri? {
        var info = GuMobilePairingInfo()
        var err = GuMobileString()
        defer {
            gu_mobile_free_pairing_info(&info)
            gu_mobile_free_string(&err)
        }
        guard gu_mobile_parse_pairing_uri(uri, allowLoopbackWs, &info, &err),
              let relayPtr = info.relay_url,
              let admitPtr = info.admit_hex64,
              let pubPtr = info.host_pub_b64url,
              let secretPtr = info.room_secret_b64url,
              let namePtr = info.host_name else {
            return nil
        }
        let direct = info.direct_endpoint.map { String(cString: $0) } ?? ""
        return ParsedPairingUri(
            relayUrl: String(cString: relayPtr),
            admitHex64: String(cString: admitPtr),
            hostStaticPubB64Url: String(cString: pubPtr),
            roomSecretB64Url: String(cString: secretPtr),
            hostName: String(cString: namePtr),
            directEndpoint: direct
        )
    }

    public func validateDirectEndpoint(_ endpoint: String) -> Bool {
        gu_mobile_validate_direct_endpoint(endpoint)
    }

    public func generateKeypair() -> (privateKeyB64Url: String, publicKeyB64Url: String)? {
        var kp = GuMobileKeypair()
        var err = GuMobileString()
        defer {
            gu_mobile_free_keypair(&kp)
            gu_mobile_free_string(&err)
        }
        guard gu_mobile_generate_keypair(&kp, &err),
              let privPtr = kp.private_key_b64url,
              let pubPtr = kp.public_key_b64url else { return nil }
        return (String(cString: privPtr), String(cString: pubPtr))
    }

    public func deriveRoom(roomSecretB64Url: String, epoch: UInt64) -> DerivedRoomInfo? {
        var room = GuMobileDerivedRoom()
        var err = GuMobileString()
        defer {
            gu_mobile_free_derived_room(&room)
            gu_mobile_free_string(&err)
        }
        guard gu_mobile_derive_room(roomSecretB64Url, epoch, &room, &err),
              let idPtr = room.room_id,
              let tokPtr = room.room_token else { return nil }
        return DerivedRoomInfo(epoch: room.epoch, roomId: String(cString: idPtr), roomToken: String(cString: tokPtr))
    }

    public func verifyRotatePrepare(
        roomSecretB64Url: String,
        currentEpoch: UInt64,
        nextEpoch: UInt64,
        nextRoomId: String,
        nextRoomToken: String
    ) -> Bool {
        var err = GuMobileString()
        defer { gu_mobile_free_string(&err) }
        return gu_mobile_verify_rotate_prepare(
            roomSecretB64Url,
            currentEpoch,
            nextEpoch,
            nextRoomId,
            nextRoomToken,
            &err
        )
    }

    public func decompressDelta(_ payload: Data, codec: UInt8) -> Data? {
        if codec == WireFrameCodec.codecRaw { return payload }
        guard codec == WireFrameCodec.codecZlib else { return nil }
        var out = GuMobileBytes()
        var err = GuMobileString()
        defer {
            gu_mobile_free_bytes(&out)
            gu_mobile_free_string(&err)
        }
        let ok = payload.withUnsafeBytes { raw in
            gu_mobile_decompress_delta(raw.bindMemory(to: UInt8.self).baseAddress, raw.count, codec, &out, &err)
        }
        guard ok, let p = out.data else { return nil }
        return Data(bytes: p, count: out.len)
    }

    public func createNoiseSession(clientPrivateKeyB64Url: String, expectedHostPubB64Url: String) -> NoiseBridgeSession? {
        var err = GuMobileString()
        defer { gu_mobile_free_string(&err) }
        guard let ptr = gu_mobile_noise_create(clientPrivateKeyB64Url, expectedHostPubB64Url, &err) else { return nil }
        return CNoiseSession(handle: ptr)
    }

    public func createSnapshotAssembler() -> SnapshotAssemblerBridgeHandle? {
        guard let ptr = gu_mobile_snapshot_create() else { return nil }
        return CSnapshotAssemblerHandle(handle: ptr)
    }

    public func createFileReceiver() -> FileReceiverBridgeHandle? {
        guard let ptr = gu_mobile_file_receiver_create() else { return nil }
        return CFileReceiverHandle(handle: ptr)
    }

    public func createTerminal(cols: UInt16, rows: UInt16) -> TerminalBridgeHandle? {
        var err = GuMobileString()
        defer { gu_mobile_free_string(&err) }
        guard let ptr = gu_mobile_term_create(cols, rows, &err) else { return nil }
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
            if let h { gu_mobile_noise_destroy(h) }
        }

        func startXX() -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            guard gu_mobile_noise_start_xx(h, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func startIK() -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            guard gu_mobile_noise_start_ik(h, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func handleOuter(_ outer: Data) -> HandshakeStepOutput? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var step = GuMobileHandshakeStep()
            var err = GuMobileString()
            defer { gu_mobile_free_handshake_step(&step); gu_mobile_free_string(&err) }
            let ok = outer.withUnsafeBytes { raw in
                gu_mobile_noise_handle_outer(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &step, &err)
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
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            let ok = inner.withUnsafeBytes { raw in
                gu_mobile_noise_encrypt_inner(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &out, &err)
            }
            guard ok, let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        var hasActiveTransport: Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            return gu_mobile_noise_has_transport(h)
        }
    }

    private final class CSnapshotAssemblerHandle: SnapshotAssemblerBridgeHandle {
        private let lock = NSLock()
        private var handle: OpaquePointer?
        init(handle: OpaquePointer) { self.handle = handle }
        deinit {
            lock.lock()
            let h = handle
            handle = nil
            lock.unlock()
            if let h { gu_mobile_snapshot_destroy(h) }
        }

        func begin(paneId: String, snapshotSeq: UInt64, format: UInt8, codec: UInt8, vtVersion: String) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return gu_mobile_snapshot_begin(h, paneId, snapshotSeq, format, codec, vtVersion, &err)
        }

        func feed(paneId: String, snapshotSeq: UInt64, chunkIndex: UInt32, data: Data) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return data.withUnsafeBytes { raw in
                gu_mobile_snapshot_feed(
                    h,
                    paneId,
                    snapshotSeq,
                    chunkIndex,
                    raw.bindMemory(to: UInt8.self).baseAddress,
                    raw.count,
                    &err
                )
            }
        }

        func finish(paneId: String, snapshotSeq: UInt64, sha256: Data, uncompressedSize: UInt64) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            let ok = sha256.withUnsafeBytes { raw in
                gu_mobile_snapshot_finish(
                    h,
                    paneId,
                    snapshotSeq,
                    raw.bindMemory(to: UInt8.self).baseAddress,
                    raw.count,
                    uncompressedSize,
                    &out,
                    &err
                )
            }
            guard ok else { return nil }
            if let p = out.data, out.len > 0 {
                return Data(bytes: p, count: out.len)
            }
            return Data()
        }

        func reset() {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return }
            gu_mobile_snapshot_reset(h)
        }
    }

    private final class CFileReceiverHandle: FileReceiverBridgeHandle {
        private let lock = NSLock()
        private var handle: OpaquePointer?
        init(handle: OpaquePointer) { self.handle = handle }
        deinit {
            lock.lock()
            let h = handle
            handle = nil
            lock.unlock()
            if let h { gu_mobile_file_receiver_destroy(h) }
        }

        func onOffer(
            transferId: String,
            requestId: UInt64,
            filename: String,
            mimeType: String,
            uncompressedSize: UInt64,
            codec: UInt8,
            sha256: Data
        ) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var outAck = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&outAck); gu_mobile_free_string(&err) }
            let ok = sha256.withUnsafeBytes { raw in
                gu_mobile_file_receiver_on_offer(
                    h,
                    transferId,
                    requestId,
                    filename,
                    mimeType,
                    uncompressedSize,
                    codec,
                    raw.bindMemory(to: UInt8.self).baseAddress,
                    raw.count,
                    &outAck,
                    &err
                )
            }
            guard ok, let p = outAck.data else { return nil }
            return Data(bytes: p, count: outAck.len)
        }

        func onChunk(
            transferId: String,
            chunkIndex: UInt32,
            isLast: Bool,
            data: Data
        ) -> FileReceiverStepOutput? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var outAck = GuMobileBytes()
            var completed = false
            var outFile = GuMobileCompletedFile()
            var err = GuMobileString()
            defer {
                gu_mobile_free_bytes(&outAck)
                gu_mobile_free_completed_file(&outFile)
                gu_mobile_free_string(&err)
            }
            let ok = data.withUnsafeBytes { raw in
                gu_mobile_file_receiver_on_chunk(
                    h,
                    transferId,
                    chunkIndex,
                    isLast,
                    raw.bindMemory(to: UInt8.self).baseAddress,
                    raw.count,
                    &outAck,
                    &completed,
                    &outFile,
                    &err
                )
            }
            guard ok, let ackPtr = outAck.data else { return nil }
            let ackData = Data(bytes: ackPtr, count: outAck.len)
            guard completed,
                  let idPtr = outFile.transfer_id,
                  let namePtr = outFile.filename,
                  let mimePtr = outFile.mime_type else {
                return FileReceiverStepOutput(ackFrame: ackData, completedFile: nil)
            }
            let payload: Data
            if let p = outFile.payload.data, outFile.payload.len > 0 {
                payload = Data(bytes: p, count: outFile.payload.len)
            } else {
                payload = Data()
            }
            return FileReceiverStepOutput(
                ackFrame: ackData,
                completedFile: CompletedRemoteFileInfo(
                    transferId: String(cString: idPtr),
                    requestId: outFile.request_id,
                    filename: String(cString: namePtr),
                    mimeType: String(cString: mimePtr),
                    payload: payload
                )
            )
        }

        func reset() {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return }
            gu_mobile_file_receiver_reset(h)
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
            if let h { gu_mobile_term_destroy(h) }
        }

        func feedVt(_ bytes: Data) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return bytes.withUnsafeBytes { raw in
                gu_mobile_term_feed(h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &err)
            }
        }

        func applyBinarySnapshot(_ bytes: Data) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return bytes.withUnsafeBytes { raw in
                gu_mobile_term_apply_binary_snapshot(
                    h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, &err
                )
            }
        }

        func applyFormatterSnapshot(_ bytes: Data, cols: UInt16, rows: UInt16) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return bytes.withUnsafeBytes { raw in
                gu_mobile_term_apply_formatter_snapshot(
                    h, raw.bindMemory(to: UInt8.self).baseAddress, raw.count, cols, rows, &err
                )
            }
        }

        func resize(cols: UInt16, rows: UInt16) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return gu_mobile_term_resize(h, cols, rows, &err)
        }

        func scrollDelta(_ lines: Int32) -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return gu_mobile_term_scroll_delta(h, lines, &err)
        }

        func scrollToBottom() -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            var err = GuMobileString()
            defer { gu_mobile_free_string(&err) }
            return gu_mobile_term_scroll_bottom(h, &err)
        }

        func encodePaste(_ text: String, allowUnsafe: Bool) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            guard gu_mobile_term_encode_paste(h, text, allowUnsafe, &out, &err), let p = out.data else { return nil }
            return Data(bytes: p, count: out.len)
        }

        func encodeMouseEvent(action: UInt8, button: UInt8, col: UInt16, row: UInt16, mods: UInt16) -> Data? {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return nil }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            guard gu_mobile_term_encode_mouse_event(h, action, button, col, row, mods, &out, &err) else {
                return nil
            }
            if let p = out.data, out.len > 0 {
                return Data(bytes: p, count: out.len)
            }
            return Data()
        }

        func isCompressHistorySupported() -> Bool {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return false }
            return gu_mobile_term_compress_supported(h)
        }

        func currentRenderFrame() -> RenderFrame {
            lock.lock()
            defer { lock.unlock() }
            guard let h = handle else { return .empty }
            var out = GuMobileBytes()
            var err = GuMobileString()
            defer { gu_mobile_free_bytes(&out); gu_mobile_free_string(&err) }
            guard gu_mobile_term_pack_render_frame(h, &out, &err), let p = out.data else { return .empty }
            return RenderFrame.decode(Data(bytes: p, count: out.len))
        }
    }
}
#endif
