import Foundation

public enum PaneNotificationKind: UInt8, Codable, Equatable, Sendable {
    case commandFinished = 0
    case needsAttention = 1
    case terminalNotification = 2
}

public enum FileAckStatus: UInt8, Codable, Equatable, Sendable {
    case accept = 0
    case chunkAck = 1
    case completed = 2
    case rejected = 3
}

public enum RemoteWireFrame: Equatable, Sendable {
    case workspaceState([PaneSummary])
    case paneAttach(paneId: String, lastSeenSeq: UInt64, ghosttyVtVersion: String = WireFrameCodec.ghosttyVtVersion, supportedCodecs: UInt32 = WireFrameCodec.codecBitRaw | WireFrameCodec.codecBitZlib, clientInstanceId: String, forceFormatter: Bool = false, lastAppliedInputSeq: UInt64 = 0)
    case paneDelta(paneId: String, seq: UInt64, codec: UInt8, data: Data)
    case paneSnapshotBegin(paneId: String, snapshotSeq: UInt64, format: UInt8, codec: UInt8, ghosttyVtVersion: String)
    case paneSnapshotChunk(paneId: String, snapshotSeq: UInt64, chunkIndex: UInt32, data: Data)
    case paneSnapshotEnd(paneId: String, snapshotSeq: UInt64, uncompressedSha256: Data, uncompressedSize: UInt64)
    case paneInput(paneId: String, clientInstanceId: String, clientInputSeq: UInt64, data: Data)
    case inputAck(paneId: String, clientInstanceId: String, lastAppliedInputSeq: UInt64)
    case leaseAcquire(paneId: String, expectedEpoch: UInt64, cols: UInt16, rows: UInt16, force: Bool)
    case leaseState(paneId: String, leaseEpoch: UInt64, holder: LeaseHolder, holderDeviceId: String, cols: UInt16, rows: UInt16)
    case leaseRelease(paneId: String, leaseEpoch: UInt64)
    case ping(UInt64)
    case pong(UInt64)
    case error(code: UInt16, reason: String)
    case rotatePrepare(nextEpoch: UInt64, nextRoomId: String, nextRoomToken: String)
    case paneManage(op: PaneManageOp, targetPaneId: String, cols: UInt16, rows: UInt16, splitVertical: Bool)
    case paneNotification(paneId: String, kind: PaneNotificationKind, hasExitCode: Bool, exitCode: Int32, title: String, body: String, eventId: UInt64)
    case fileOpenRequest(paneId: String, path: String, requestId: UInt64)
    case fileOffer(transferId: String, requestId: UInt64, filename: String, mimeType: String, uncompressedSize: UInt64, codec: UInt8, uncompressedSha256: Data)
    case fileChunk(transferId: String, chunkIndex: UInt32, isLast: Bool, data: Data)
    case fileAck(transferId: String, status: FileAckStatus, nextChunkIndex: UInt32, reason: String)
}

public enum WireCodecError: Error, Equatable, CustomStringConvertible, Sendable {
    case truncated
    case disallowedFrameType(UInt8)
    case invalidLength
    case invalidUuid
    case invalidField(String)
    case payloadTooLarge
    case trailingBytes

    public var description: String {
        switch self {
        case .truncated: return "Truncated wire frame"
        case .disallowedFrameType(let t): return "Disallowed remote frame type: 0x\(String(t, radix: 16))"
        case .invalidLength: return "Invalid frame length"
        case .invalidUuid: return "Invalid canonical UUID"
        case .invalidField(let s): return "Invalid field: \(s)"
        case .payloadTooLarge: return "Frame payload exceeds 1 MiB"
        case .trailingBytes: return "Unexpected trailing bytes in wire frame"
        }
    }
}

/// Big-endian binary codec matching libs/proto and Android WireFrameCodec.kt (0x01..0x15).
public enum WireFrameCodec {
    public static let ghosttyVtVersion = "1.1.0"
    public static let maxInnerPayloadBytes = 1_048_576
    public static let maxPaneCount = 1024
    public static let codecRaw: UInt8 = 0
    public static let codecZlib: UInt8 = 1
    public static let codecBitRaw: UInt32 = 1 << 0
    public static let codecBitZlib: UInt32 = 1 << 1

    public static let typeWorkspaceState: UInt8 = 0x01
    public static let typePaneAttach: UInt8 = 0x02
    public static let typePaneDelta: UInt8 = 0x03
    public static let typePaneSnapshotBegin: UInt8 = 0x04
    public static let typePaneSnapshotChunk: UInt8 = 0x05
    public static let typePaneSnapshotEnd: UInt8 = 0x06
    public static let typePaneInput: UInt8 = 0x07
    public static let typeInputAck: UInt8 = 0x08
    public static let typeLeaseAcquire: UInt8 = 0x09
    public static let typeLeaseState: UInt8 = 0x0A
    public static let typeLeaseRelease: UInt8 = 0x0B
    public static let typePing: UInt8 = 0x0C
    public static let typePong: UInt8 = 0x0D
    public static let typeError: UInt8 = 0x0E
    public static let typeRotatePrepare: UInt8 = 0x0F
    public static let typePaneManage: UInt8 = 0x10
    public static let typePaneNotification: UInt8 = 0x11
    public static let typeFileOpenRequest: UInt8 = 0x12
    public static let typeFileOffer: UInt8 = 0x13
    public static let typeFileChunk: UInt8 = 0x14
    public static let typeFileAck: UInt8 = 0x15

    public static let maxNotificationTitleBytes = 128
    public static let maxNotificationBodyBytes = 256
    public static let maxRemoteFileBytes: UInt64 = 16 * 1024 * 1024
    public static let maxRemoteFileNameBytes = 255
    public static let maxRemoteFileMimeBytes = 128
    public static let maxRemoteFileReasonBytes = 256
    public static let maxRemoteFileChunkBytes = maxInnerPayloadBytes - 64

    public static func isRemoteWireFrameType(_ rawType: UInt8) -> Bool {
        rawType >= 0x01 && rawType <= 0x15
    }

    public static func isSafeRemoteFilename(_ name: String) -> Bool {
        let utf8 = name.utf8
        guard !utf8.isEmpty, utf8.count <= maxRemoteFileNameBytes else { return false }
        guard name != "." && name != ".." else { return false }
        return !name.unicodeScalars.contains { s in
            s.value < 0x20 || s.value == 0x7F || s == "/" || s == "\\"
        }
    }

    public static func isCanonicalUuid(_ value: String) -> Bool {
        let bytes = Array(value.utf8)
        guard bytes.count == 36 else { return false }
        for i in 0..<36 {
            let b = bytes[i]
            if i == 8 || i == 13 || i == 18 || i == 23 {
                if b != 0x2D { return false }
            } else if !((b >= 0x30 && b <= 0x39) || (b >= 0x61 && b <= 0x66)) {
                return false
            }
        }
        return true
    }

    public static func encode(_ frame: RemoteWireFrame) -> Result<Data, WireCodecError> {
        var body = Data()
        let type: UInt8

        switch frame {
        case .workspaceState(let panes):
            guard panes.count <= maxPaneCount else { return .failure(.invalidField("pane_count")) }
            appendU16(&body, UInt16(panes.count))
            for p in panes {
                guard isCanonicalUuid(p.paneId) else { return .failure(.invalidUuid) }
                guard appendString16(&body, p.paneId, maxBytes: 36),
                      appendString16(&body, p.title, maxBytes: 512),
                      appendString16(&body, p.cwd, maxBytes: 4096) else {
                    return .failure(.invalidField("pane_string"))
                }
                appendU16(&body, p.cols)
                appendU16(&body, p.rows)
                body.append(p.promptState.rawValue)
                body.append(p.leaseHolder.rawValue)
                appendU64(&body, p.leaseEpoch)
                body.append(p.alive ? 1 : 0)
                guard appendString16(&body, p.tabId, maxBytes: 64),
                      appendString16(&body, p.tabTitle, maxBytes: 512) else {
                    return .failure(.invalidField("tab_string"))
                }
                appendU32(&body, p.tabIndex)
                guard appendString16(&body, p.foregroundProcess, maxBytes: 128) else {
                    return .failure(.invalidField("foreground_process"))
                }
            }
            type = typeWorkspaceState
        case .paneAttach(let paneId, let lastSeenSeq, let vtVer, let codecs, let clientInst, let forceFmt, let lastApplied):
            guard appendString16(&body, paneId) else { return .failure(.invalidField("pane_id")) }
            appendU64(&body, lastSeenSeq)
            guard appendString16(&body, vtVer) else { return .failure(.invalidField("vt_version")) }
            appendU32(&body, codecs)
            guard appendString16(&body, clientInst) else { return .failure(.invalidField("client_instance_id")) }
            body.append(forceFmt ? 1 : 0)
            appendU64(&body, lastApplied)
            type = typePaneAttach
        case .paneInput(let paneId, let clientInst, let seq, let data):
            guard appendString16(&body, paneId),
                  appendString16(&body, clientInst) else { return .failure(.invalidField("pane_input")) }
            appendU64(&body, seq)
            appendBytes32(&body, data)
            type = typePaneInput
        case .leaseAcquire(let paneId, let expectedEpoch, let cols, let rows, let force):
            guard appendString16(&body, paneId) else { return .failure(.invalidField("pane_id")) }
            appendU64(&body, expectedEpoch)
            appendU16(&body, cols)
            appendU16(&body, rows)
            body.append(force ? 1 : 0)
            type = typeLeaseAcquire
        case .leaseRelease(let paneId, let epoch):
            guard appendString16(&body, paneId) else { return .failure(.invalidField("pane_id")) }
            appendU64(&body, epoch)
            type = typeLeaseRelease
        case .ping(let nonce):
            appendU64(&body, nonce)
            type = typePing
        case .pong(let nonce):
            appendU64(&body, nonce)
            type = typePong
        case .paneManage(let op, let targetPaneId, let cols, let rows, let splitVertical):
            if op == .createTab {
                guard targetPaneId.isEmpty else { return .failure(.invalidField("CreateTab target must be empty")) }
            } else {
                guard isCanonicalUuid(targetPaneId) else { return .failure(.invalidUuid) }
            }
            body.append(op.rawValue)
            guard appendString16(&body, targetPaneId) else { return .failure(.invalidField("target_pane_id")) }
            appendU16(&body, cols)
            appendU16(&body, rows)
            body.append(splitVertical ? 1 : 0)
            type = typePaneManage
        case .paneNotification(let paneId, let kind, let hasExitCode, let exitCode, let title, let textBody, let eventId):
            guard isCanonicalUuid(paneId) else { return .failure(.invalidUuid) }
            guard !hasAsciiControlChar(title), !hasAsciiControlChar(textBody),
                  appendString16(&body, paneId),
                  title.utf8.count <= maxNotificationTitleBytes,
                  textBody.utf8.count <= maxNotificationBodyBytes else {
                return .failure(.invalidField("pane_notification"))
            }
            body.append(kind.rawValue)
            body.append(hasExitCode ? 1 : 0)
            appendU32(&body, UInt32(bitPattern: exitCode))
            _ = appendString16(&body, title, maxBytes: maxNotificationTitleBytes)
            _ = appendString16(&body, textBody, maxBytes: maxNotificationBodyBytes)
            appendU64(&body, eventId)
            type = typePaneNotification
        case .fileOpenRequest(let paneId, let path, let requestId):
            if !paneId.isEmpty {
                guard isCanonicalUuid(paneId) else { return .failure(.invalidUuid) }
            }
            guard !path.isEmpty, !hasAsciiControlChar(path),
                  appendString16(&body, paneId, maxBytes: 36),
                  appendString16(&body, path, maxBytes: 4096) else {
                return .failure(.invalidField("file_open_request"))
            }
            appendU64(&body, requestId)
            type = typeFileOpenRequest
        case .fileAck(let transferId, let status, let nextChunkIndex, let reason):
            guard isCanonicalUuid(transferId) else { return .failure(.invalidUuid) }
            guard !hasAsciiControlChar(reason),
                  appendString16(&body, transferId, maxBytes: 36) else {
                return .failure(.invalidField("file_ack"))
            }
            body.append(status.rawValue)
            appendU32(&body, nextChunkIndex)
            guard appendString16(&body, reason, maxBytes: maxRemoteFileReasonBytes) else {
                return .failure(.invalidField("file_ack_reason"))
            }
            type = typeFileAck
        default:
            return .failure(.invalidField("unsupported_outbound_frame"))
        }

        guard body.count <= maxInnerPayloadBytes else { return .failure(.payloadTooLarge) }
        var out = Data(capacity: 5 + body.count)
        out.append(type)
        appendU32(&out, UInt32(body.count))
        out.append(body)
        return .success(out)
    }

    public static func decode(_ raw: Data) -> Result<RemoteWireFrame, WireCodecError> {
        guard raw.count >= 5 else { return .failure(.truncated) }
        var reader = BigEndianReader(bytes: [UInt8](raw))
        let rawType = try! reader.readU8()
        guard isRemoteWireFrameType(rawType) else { return .failure(.disallowedFrameType(rawType)) }
        let len = Int(try! reader.readU32())
        guard len >= 0, len <= maxInnerPayloadBytes, reader.remaining == len else {
            return .failure(.invalidLength)
        }

        do {
            let frame: RemoteWireFrame
            switch rawType {
            case typeWorkspaceState:
                let count = Int(try reader.readU16())
                guard count <= maxPaneCount else { return .failure(.invalidField("pane_count")) }
                var panes: [PaneSummary] = []
                panes.reserveCapacity(count)
                for _ in 0..<count {
                    let paneId = try reader.readString16(maxBytes: 36)
                    guard isCanonicalUuid(paneId) else { return .failure(.invalidUuid) }
                    let title = try reader.readString16(maxBytes: 512)
                    let cwd = try reader.readString16(maxBytes: 4096)
                    let cols = try reader.readU16()
                    let rows = try reader.readU16()
                    let pRaw = try reader.readU8()
                    guard pRaw <= PromptState.waitingForInput.rawValue else { return .failure(.invalidField("prompt_state")) }
                    let lRaw = try reader.readU8()
                    guard lRaw <= LeaseHolder.mobile.rawValue else { return .failure(.invalidField("lease_holder")) }
                    let epoch = try reader.readU64()
                    let aliveRaw = try reader.readU8()
                    guard aliveRaw <= 1 else { return .failure(.invalidField("alive")) }
                    let tabId = try reader.readString16(maxBytes: 64)
                    let tabTitle = try reader.readString16(maxBytes: 512)
                    let tabIndex = try reader.readU32()
                    let fgProc = try reader.readString16(maxBytes: 128)
                    panes.append(PaneSummary(
                        paneId: paneId, title: title, cwd: cwd, cols: cols, rows: rows,
                        promptState: PromptState.fromWire(pRaw),
                        leaseHolder: LeaseHolder.fromWire(lRaw),
                        leaseEpoch: epoch, alive: aliveRaw == 1,
                        tabId: tabId, tabTitle: tabTitle, tabIndex: tabIndex,
                        foregroundProcess: fgProc
                    ))
                }
                frame = .workspaceState(panes)
            case typePaneDelta:
                frame = .paneDelta(
                    paneId: try reader.readString16(maxBytes: 36),
                    seq: try reader.readU64(),
                    codec: try reader.readU8(),
                    data: try reader.readBytes32()
                )
            case typePaneSnapshotBegin:
                frame = .paneSnapshotBegin(
                    paneId: try reader.readString16(maxBytes: 36),
                    snapshotSeq: try reader.readU64(),
                    format: try reader.readU8(),
                    codec: try reader.readU8(),
                    ghosttyVtVersion: try reader.readString16(maxBytes: 64)
                )
            case typePaneSnapshotChunk:
                frame = .paneSnapshotChunk(
                    paneId: try reader.readString16(maxBytes: 36),
                    snapshotSeq: try reader.readU64(),
                    chunkIndex: try reader.readU32(),
                    data: try reader.readBytes32()
                )
            case typePaneSnapshotEnd:
                let paneId = try reader.readString16(maxBytes: 36)
                let seq = try reader.readU64()
                let sha = try reader.readExact(32)
                let sz = try reader.readU64()
                frame = .paneSnapshotEnd(paneId: paneId, snapshotSeq: seq, uncompressedSha256: sha, uncompressedSize: sz)
            case typeInputAck:
                let paneId = try reader.readString16(maxBytes: 36)
                let clientInstId = try reader.readString16(maxBytes: 64)
                guard isCanonicalUuid(paneId), isCanonicalUuid(clientInstId) else {
                    return .failure(.invalidUuid)
                }
                frame = .inputAck(
                    paneId: paneId,
                    clientInstanceId: clientInstId,
                    lastAppliedInputSeq: try reader.readU64()
                )
            case typeLeaseState:
                frame = .leaseState(
                    paneId: try reader.readString16(maxBytes: 36),
                    leaseEpoch: try reader.readU64(),
                    holder: LeaseHolder.fromWire(try reader.readU8()),
                    holderDeviceId: try reader.readString16(maxBytes: 128),
                    cols: try reader.readU16(),
                    rows: try reader.readU16()
                )
            case typePing:
                frame = .ping(try reader.readU64())
            case typePong:
                frame = .pong(try reader.readU64())
            case typeError:
                let code = try reader.readU16()
                let rawReason = try reader.readString16(maxBytes: 256)
                let clean = rawReason.unicodeScalars.filter { $0.value >= 0x20 && $0.value <= 0x7E }
                frame = .error(code: code, reason: String(String.UnicodeScalarView(clean)))
            case typeRotatePrepare:
                frame = .rotatePrepare(
                    nextEpoch: try reader.readU64(),
                    nextRoomId: try reader.readString16(maxBytes: 64),
                    nextRoomToken: try reader.readString16(maxBytes: 128)
                )
            case typePaneManage:
                guard let op = PaneManageOp(rawValue: try reader.readU8()) else {
                    return .failure(.invalidField("pane_manage_op"))
                }
                let target = try reader.readString16(maxBytes: 36)
                if op == .createTab {
                    guard target.isEmpty else { return .failure(.invalidField("CreateTab target must be empty")) }
                } else {
                    guard isCanonicalUuid(target) else { return .failure(.invalidUuid) }
                }
                let cols = try reader.readU16()
                let rows = try reader.readU16()
                let splitRaw = try reader.readU8()
                guard splitRaw <= 1 else { return .failure(.invalidField("split_vertical")) }
                frame = .paneManage(op: op, targetPaneId: target, cols: cols, rows: rows, splitVertical: splitRaw == 1)
            case typePaneNotification:
                let paneId = try reader.readString16(maxBytes: 36)
                guard isCanonicalUuid(paneId) else { return .failure(.invalidUuid) }
                guard let kind = PaneNotificationKind(rawValue: try reader.readU8()) else {
                    return .failure(.invalidField("pane_notification_kind"))
                }
                let hasExitRaw = try reader.readU8()
                guard hasExitRaw <= 1 else { return .failure(.invalidField("has_exit_code")) }
                let exitCode = Int32(bitPattern: try reader.readU32())
                let title = try reader.readString16(maxBytes: maxNotificationTitleBytes)
                let textBody = try reader.readString16(maxBytes: maxNotificationBodyBytes)
                guard !hasAsciiControlChar(title), !hasAsciiControlChar(textBody) else {
                    return .failure(.invalidField("pane_notification_text"))
                }
                let eventId = try reader.readU64()
                frame = .paneNotification(
                    paneId: paneId,
                    kind: kind,
                    hasExitCode: hasExitRaw == 1,
                    exitCode: exitCode,
                    title: title,
                    body: textBody,
                    eventId: eventId
                )
            case typeFileOffer:
                let transferId = try reader.readString16(maxBytes: 36)
                guard isCanonicalUuid(transferId) else { return .failure(.invalidUuid) }
                let requestId = try reader.readU64()
                let filename = try reader.readString16(maxBytes: maxRemoteFileNameBytes)
                guard isSafeRemoteFilename(filename) else {
                    return .failure(.invalidField("unsafe_filename"))
                }
                let mimeType = try reader.readString16(maxBytes: maxRemoteFileMimeBytes)
                guard !mimeType.isEmpty,
                      !mimeType.unicodeScalars.contains(where: { $0.value <= 0x20 || $0.value >= 0x7F }) else {
                    return .failure(.invalidField("invalid_mime_type"))
                }
                let uncompressedSize = try reader.readU64()
                guard uncompressedSize <= maxRemoteFileBytes else {
                    return .failure(.payloadTooLarge)
                }
                let codec = try reader.readU8()
                guard codec == codecRaw || codec == codecZlib else {
                    return .failure(.invalidField("unsupported_codec"))
                }
                let sha = try reader.readExact(32)
                frame = .fileOffer(
                    transferId: transferId,
                    requestId: requestId,
                    filename: filename,
                    mimeType: mimeType,
                    uncompressedSize: uncompressedSize,
                    codec: codec,
                    uncompressedSha256: sha
                )
            case typeFileChunk:
                let transferId = try reader.readString16(maxBytes: 36)
                guard isCanonicalUuid(transferId) else { return .failure(.invalidUuid) }
                let chunkIndex = try reader.readU32()
                let isLastRaw = try reader.readU8()
                guard isLastRaw <= 1 else {
                    return .failure(.invalidField("file_chunk_is_last"))
                }
                let data = try reader.readBytes32()
                guard data.count <= maxRemoteFileChunkBytes else {
                    return .failure(.payloadTooLarge)
                }
                frame = .fileChunk(
                    transferId: transferId,
                    chunkIndex: chunkIndex,
                    isLast: isLastRaw == 1,
                    data: data
                )
            case typeFileAck:
                let transferId = try reader.readString16(maxBytes: 36)
                guard isCanonicalUuid(transferId) else { return .failure(.invalidUuid) }
                guard let status = FileAckStatus(rawValue: try reader.readU8()) else {
                    return .failure(.invalidField("file_ack_status"))
                }
                let nextChunkIndex = try reader.readU32()
                let reason = try reader.readString16(maxBytes: maxRemoteFileReasonBytes)
                guard !hasAsciiControlChar(reason) else {
                    return .failure(.invalidField("file_ack_reason"))
                }
                frame = .fileAck(
                    transferId: transferId,
                    status: status,
                    nextChunkIndex: nextChunkIndex,
                    reason: reason
                )
            default:
                return .failure(.invalidField("unexpected_frame_type"))
            }
            guard reader.remaining == 0 else { return .failure(.trailingBytes) }
            return .success(frame)
        } catch let e as WireCodecError {
            return .failure(e)
        } catch {
            return .failure(.truncated)
        }
    }

    private static func hasAsciiControlChar(_ s: String) -> Bool {
        s.unicodeScalars.contains { $0.value < 0x20 || $0.value == 0x7F }
    }

    private static func appendU16(_ out: inout Data, _ v: UInt16) {
        out.append(UInt8((v >> 8) & 0xFF))
        out.append(UInt8(v & 0xFF))
    }

    private static func appendU32(_ out: inout Data, _ v: UInt32) {
        out.append(UInt8((v >> 24) & 0xFF))
        out.append(UInt8((v >> 16) & 0xFF))
        out.append(UInt8((v >> 8) & 0xFF))
        out.append(UInt8(v & 0xFF))
    }

    private static func appendU64(_ out: inout Data, _ v: UInt64) {
        for shift in stride(from: 56, through: 0, by: -8) {
            out.append(UInt8((v >> shift) & 0xFF))
        }
    }

    private static func appendString16(_ out: inout Data, _ s: String, maxBytes: Int = 0xFFFF) -> Bool {
        let utf8 = Array(s.utf8)
        guard utf8.count <= maxBytes, utf8.count <= 0xFFFF else { return false }
        appendU16(&out, UInt16(utf8.count))
        out.append(contentsOf: utf8)
        return true
    }

    private static func appendBytes32(_ out: inout Data, _ data: Data) {
        appendU32(&out, UInt32(data.count))
        out.append(data)
    }

    private struct BigEndianReader {
        let bytes: [UInt8]
        var offset: Int = 0
        var remaining: Int { bytes.count - offset }

        mutating func readU8() throws -> UInt8 {
            guard remaining >= 1 else { throw WireCodecError.truncated }
            defer { offset += 1 }
            return bytes[offset]
        }

        mutating func readU16() throws -> UInt16 {
            guard remaining >= 2 else { throw WireCodecError.truncated }
            defer { offset += 2 }
            return (UInt16(bytes[offset]) << 8) | UInt16(bytes[offset + 1])
        }

        mutating func readU32() throws -> UInt32 {
            guard remaining >= 4 else { throw WireCodecError.truncated }
            defer { offset += 4 }
            return (UInt32(bytes[offset]) << 24) |
                   (UInt32(bytes[offset + 1]) << 16) |
                   (UInt32(bytes[offset + 2]) << 8) |
                   UInt32(bytes[offset + 3])
        }

        mutating func readU64() throws -> UInt64 {
            guard remaining >= 8 else { throw WireCodecError.truncated }
            var v: UInt64 = 0
            for i in 0..<8 { v = (v << 8) | UInt64(bytes[offset + i]) }
            offset += 8
            return v
        }

        mutating func readExact(_ n: Int) throws -> Data {
            guard n >= 0, remaining >= n else { throw WireCodecError.truncated }
            defer { offset += n }
            return Data(bytes[offset..<(offset + n)])
        }

        mutating func readString16(maxBytes: Int) throws -> String {
            let len = Int(try readU16())
            guard len <= maxBytes, remaining >= len else { throw WireCodecError.invalidField("string16") }
            defer { offset += len }
            guard let s = String(bytes: bytes[offset..<(offset + len)], encoding: .utf8) else {
                throw WireCodecError.invalidField("invalid_utf8")
            }
            return s
        }

        mutating func readBytes32() throws -> Data {
            let len = Int(try readU32())
            guard len >= 0, len <= WireFrameCodec.maxInnerPayloadBytes, remaining >= len else {
                throw WireCodecError.invalidLength
            }
            defer { offset += len }
            return Data(bytes[offset..<(offset + len)])
        }
    }
}
