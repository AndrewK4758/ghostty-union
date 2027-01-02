import XCTest
@testable import GhosttyUnionCore

final class SessionStateMachineTests: XCTestCase {
    private final class StubSocket: RelaySocket {
        var sent: [Data] = []
        func sendBinary(_ data: Data) -> Bool { sent.append(data); return true }
        func close(code: Int, reason: String) {}
    }

    private final class StubTransport: RelayTransportFactory {
        var lastSocket = StubSocket()
        func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
            lastSocket = StubSocket()
            return lastSocket
        }
    }

    private final class StubNoise: NoiseBridgeSession {
        var hasActiveTransport: Bool = false
        func startXX() -> Data? { Data([0x01]) }
        func startIK() -> Data? { Data([0x02]) }
        func handleOuter(_ outer: Data) -> HandshakeStepOutput? {
            hasActiveTransport = true
            return HandshakeStepOutput(outboundOuter: nil, innerFrame: outer, handshakeCompleted: true, promotedPending: false, hasActiveTransport: true)
        }
        func encryptInner(_ inner: Data) -> Data? { inner }
    }

    private final class StubBridge: GhosttyUnionNativeBridge {
        var lastDecompressedCodec: UInt8?
        func generateKeypair() -> (privateKeyB64Url: String, publicKeyB64Url: String)? {
            (String(repeating: "C", count: 43), String(repeating: "D", count: 43))
        }
        func deriveRoom(roomSecretB64Url: String, epoch: UInt64) -> DerivedRoomInfo? {
            DerivedRoomInfo(epoch: epoch, roomId: String(repeating: "a", count: 32), roomToken: String(repeating: "b", count: 64))
        }
        func decompressDelta(_ payload: Data, codec: UInt8) -> Data? {
            lastDecompressedCodec = codec
            return codec == WireFrameCodec.codecRaw ? payload : Data("inflated".utf8)
        }
        func createNoiseSession(clientPrivateKeyB64Url: String, expectedHostPubB64Url: String) -> NoiseBridgeSession? {
            StubNoise()
        }
        func createTerminal(cols: UInt16, rows: UInt16) -> TerminalBridgeHandle? { StubTerminal() }
        func createFileReceiver() -> FileReceiverBridgeHandle? { StubFileReceiver() }
    }

    private final class StubFileReceiver: FileReceiverBridgeHandle {
        private var buf = Data()
        private var filename = ""
        private var mime = ""
        private var txId = ""
        private var reqId: UInt64 = 0

        func onOffer(
            transferId: String,
            requestId: UInt64,
            filename: String,
            mimeType: String,
            uncompressedSize: UInt64,
            codec: UInt8,
            sha256: Data
        ) -> Data? {
            txId = transferId
            reqId = requestId
            self.filename = filename
            mime = mimeType
            buf = Data()
            guard case .success(let ack) = WireFrameCodec.encode(
                .fileAck(transferId: transferId, status: .accept, nextChunkIndex: 0, reason: "")
            ) else { return nil }
            return ack
        }

        func onChunk(
            transferId: String,
            chunkIndex: UInt32,
            isLast: Bool,
            data: Data
        ) -> FileReceiverStepOutput? {
            buf.append(data)
            let status: FileAckStatus = isLast ? .completed : .chunkAck
            guard case .success(let ack) = WireFrameCodec.encode(
                .fileAck(transferId: transferId, status: status, nextChunkIndex: chunkIndex + 1, reason: "")
            ) else { return nil }
            let completed: CompletedRemoteFileInfo? = isLast
                ? CompletedRemoteFileInfo(transferId: txId, requestId: reqId, filename: filename, mimeType: mime, payload: buf)
                : nil
            return FileReceiverStepOutput(ackFrame: ack, completedFile: completed)
        }

        func reset() { buf = Data() }
    }

    private final class FileCaptureDelegate: SessionStateDelegate {
        var receivedUrl: URL?
        var cleared = false
        func sessionDidUpdate(_ snapshot: SessionSnapshot) {}
        func sessionDidPair(_ host: PairedHostRecord) {}
        func sessionDidReceiveFile(url: URL, filename: String, mimeType: String) {
            receivedUrl = url
        }
        func sessionDidClearSharedFiles() {
            cleared = true
        }
    }

    private func makeRawFileOfferFrame(txId: String, reqId: UInt64, filename: String, mime: String, size: UInt64, codec: UInt8, sha: Data) -> Data {
        var body = Data()
        func u16(_ v: UInt16) { body.append(UInt8(v >> 8)); body.append(UInt8(v & 0xFF)) }
        func u64(_ v: UInt64) { for s in stride(from: 56, through: 0, by: -8) { body.append(UInt8((v >> s) & 0xFF)) } }
        func str16(_ s: String) { let b = Array(s.utf8); u16(UInt16(b.count)); body.append(contentsOf: b) }
        str16(txId); u64(reqId); str16(filename); str16(mime); u64(size); body.append(codec); body.append(sha)
        var out = Data([WireFrameCodec.typeFileOffer])
        let len = UInt32(body.count)
        out.append(contentsOf: [UInt8((len >> 24) & 0xFF), UInt8((len >> 16) & 0xFF), UInt8((len >> 8) & 0xFF), UInt8(len & 0xFF)])
        out.append(body)
        return out
    }

    private func makeRawFileChunkFrame(txId: String, idx: UInt32, isLast: Bool, data: Data) -> Data {
        var body = Data()
        let idBytes = Array(txId.utf8)
        body.append(UInt8(idBytes.count >> 8)); body.append(UInt8(idBytes.count & 0xFF)); body.append(contentsOf: idBytes)
        body.append(contentsOf: [UInt8((idx >> 24) & 0xFF), UInt8((idx >> 16) & 0xFF), UInt8((idx >> 8) & 0xFF), UInt8(idx & 0xFF)])
        body.append(isLast ? 1 : 0)
        let dLen = UInt32(data.count)
        body.append(contentsOf: [UInt8((dLen >> 24) & 0xFF), UInt8((dLen >> 16) & 0xFF), UInt8((dLen >> 8) & 0xFF), UInt8(dLen & 0xFF)])
        body.append(data)
        var out = Data([WireFrameCodec.typeFileChunk])
        let len = UInt32(body.count)
        out.append(contentsOf: [UInt8((len >> 24) & 0xFF), UInt8((len >> 16) & 0xFF), UInt8((len >> 8) & 0xFF), UInt8(len & 0xFF)])
        out.append(body)
        return out
    }

    private final class StubTerminal: TerminalBridgeHandle {
        var fed: [Data] = []
        func feedVt(_ bytes: Data) -> Bool { fed.append(bytes); return true }
        func resize(cols: UInt16, rows: UInt16) -> Bool { true }
        func scrollDelta(_ lines: Int32) -> Bool { true }
        func scrollToBottom() -> Bool { true }
        func encodePaste(_ text: String, allowUnsafe: Bool) -> Data? {
            allowUnsafe ? Data(text.utf8) : Data("\u{1b}[200~\(text)\u{1b}[201~".utf8)
        }
        func currentRenderFrame() -> RenderFrame { .empty }
    }

    private func makeRawPaneDeltaFrame(paneId: String, seq: UInt64, codec: UInt8, data: Data) -> Data {
        var body = Data()
        let paneUtf8 = Array(paneId.utf8)
        body.append(UInt8((paneUtf8.count >> 8) & 0xFF))
        body.append(UInt8(paneUtf8.count & 0xFF))
        body.append(contentsOf: paneUtf8)
        for shift in stride(from: 56, through: 0, by: -8) {
            body.append(UInt8((seq >> shift) & 0xFF))
        }
        body.append(codec)
        let dLen = UInt32(data.count)
        body.append(UInt8((dLen >> 24) & 0xFF))
        body.append(UInt8((dLen >> 16) & 0xFF))
        body.append(UInt8((dLen >> 8) & 0xFF))
        body.append(UInt8(dLen & 0xFF))
        body.append(data)

        var out = Data(capacity: 5 + body.count)
        out.append(WireFrameCodec.typePaneDelta)
        let bLen = UInt32(body.count)
        out.append(UInt8((bLen >> 24) & 0xFF))
        out.append(UInt8((bLen >> 16) & 0xFF))
        out.append(UInt8((bLen >> 8) & 0xFF))
        out.append(UInt8(bLen & 0xFF))
        out.append(body)
        return out
    }

    private func extractPaneInputPayload(_ raw: Data) -> Data? {
        let bytes = [UInt8](raw)
        guard bytes.count >= 5, bytes[0] == WireFrameCodec.typePaneInput else { return nil }
        let bodyLen = Int(
            (UInt32(bytes[1]) << 24) | (UInt32(bytes[2]) << 16) |
            (UInt32(bytes[3]) << 8) | UInt32(bytes[4])
        )
        guard bytes.count == 5 + bodyLen else { return nil }
        var off = 5
        guard off + 2 <= bytes.count else { return nil }
        let paneLen = (Int(bytes[off]) << 8) | Int(bytes[off + 1])
        off += 2 + paneLen
        guard off + 2 <= bytes.count else { return nil }
        let instLen = (Int(bytes[off]) << 8) | Int(bytes[off + 1])
        off += 2 + instLen + 8 // clientInstanceId + clientInputSeq (u64)
        guard off + 4 <= bytes.count else { return nil }
        let dataLen = Int(
            (UInt32(bytes[off]) << 24) | (UInt32(bytes[off + 1]) << 16) |
            (UInt32(bytes[off + 2]) << 8) | UInt32(bytes[off + 3])
        )
        off += 4
        guard off + dataLen == bytes.count else { return nil }
        return Data(bytes[off..<(off + dataLen)])
    }

    func testConnectsSendsIKReceivesWorkspaceAndRequestsCreateTab() {
        let transport = StubTransport()
        let bridge = StubBridge()
        let sm = SessionStateMachine(transportFactory: transport, nativeBridge: bridge, clockUtcSec: { 3300 })
        let host = PairedHostRecord(
            hostId: "h1", hostName: "Desktop", relayUrl: "wss://relay.example.com",
            admitHex64: String(repeating: "0", count: 64),
            hostStaticPubB64Url: String(repeating: "A", count: 43),
            roomSecretB64Url: String(repeating: "B", count: 43),
            clientPrivateKeyB64Url: String(repeating: "C", count: 43),
            clientPublicKeyB64Url: String(repeating: "D", count: 43),
            pairedAtUtcSec: 100
        )
        sm.connect(host: host)
        sm.onOpen()
        XCTAssertEqual(transport.lastSocket.sent.first, Data([0x02]))

        let paneUuid = "11111111-2222-4333-8444-555555555555"
        let pane = PaneSummary(paneId: paneUuid, title: "sh", cwd: "/", cols: 80, rows: 24, promptState: .waitingForInput, leaseHolder: .desktop, leaseEpoch: 1, alive: true)
        guard case .success(let wsFrame) = WireFrameCodec.encode(.workspaceState([pane])) else {
            return XCTFail("encode failed")
        }
        sm.onBinaryMessage(wsFrame)
        XCTAssertEqual(sm.currentSnapshot().status, .connected)
        XCTAssertEqual(sm.currentSnapshot().activePaneId, paneUuid)

        sm.requestCreateTab()
        let last = transport.lastSocket.sent.last!
        guard case .success(.paneManage(let op, _, _, _, _)) = WireFrameCodec.decode(last) else {
            return XCTFail("Expected PaneManage frame")
        }
        XCTAssertEqual(op, .createTab)

        let zDelta = makeRawPaneDeltaFrame(
            paneId: paneUuid,
            seq: 1,
            codec: WireFrameCodec.codecZlib,
            data: Data([0x78, 0x9C])
        )
        sm.onBinaryMessage(zDelta)
        XCTAssertEqual(bridge.lastDecompressedCodec, WireFrameCodec.codecZlib)

        XCTAssertTrue(sm.sendClipboardPaste("ls\n", allowUnsafe: false))
        guard let sentPaste = transport.lastSocket.sent.last,
              let pasted = extractPaneInputPayload(sentPaste) else {
            return XCTFail("Expected PaneInput frame for paste")
        }
        XCTAssertEqual(String(data: pasted, encoding: .utf8), "\u{1b}[200~ls\n\u{1b}[201~")
    }

    func testUnexpectedCloseSchedulesReconnect() {
        let transport = StubTransport()
        let bridge = StubBridge()
        let sm = SessionStateMachine(
            transportFactory: transport,
            nativeBridge: bridge,
            clockUtcSec: { 3300 },
            reconnectDelaysSec: [0.05]
        )
        let host = PairedHostRecord(
            hostId: "h1", hostName: "Desktop", relayUrl: "wss://relay.example.com",
            admitHex64: String(repeating: "0", count: 64),
            hostStaticPubB64Url: String(repeating: "A", count: 43),
            roomSecretB64Url: String(repeating: "B", count: 43),
            clientPrivateKeyB64Url: String(repeating: "C", count: 43),
            clientPublicKeyB64Url: String(repeating: "D", count: 43),
            pairedAtUtcSec: 100
        )
        sm.connect(host: host)
        let firstSock = transport.lastSocket
        sm.onClosed(code: 1006, reason: "network_lost")
        XCTAssertEqual(sm.currentSnapshot().status, .reconnecting)

        let exp = expectation(description: "reconnect opens new socket")
        DispatchQueue.global().asyncAfter(deadline: .now() + 0.25) {
            if transport.lastSocket !== firstSock {
                exp.fulfill()
            }
        }
        wait(for: [exp], timeout: 1.0)
    }

    func testFileTransferWritesSharedFileAndWipesOnDisconnect() {
        let transport = StubTransport()
        let bridge = StubBridge()
        let delegate = FileCaptureDelegate()
        let sm = SessionStateMachine(transportFactory: transport, nativeBridge: bridge, clockUtcSec: { 3300 })
        sm.delegate = delegate
        let host = PairedHostRecord(
            hostId: "h1", hostName: "Desktop", relayUrl: "wss://relay.example.com",
            admitHex64: String(repeating: "0", count: 64),
            hostStaticPubB64Url: String(repeating: "A", count: 43),
            roomSecretB64Url: String(repeating: "B", count: 43),
            clientPrivateKeyB64Url: String(repeating: "C", count: 43),
            clientPublicKeyB64Url: String(repeating: "D", count: 43),
            pairedAtUtcSec: 100
        )
        sm.connect(host: host)
        sm.onOpen()
        let paneUuid = "11111111-2222-4333-8444-555555555555"
        let pane = PaneSummary(paneId: paneUuid, title: "sh", cwd: "/", cols: 80, rows: 24, promptState: .waitingForInput, leaseHolder: .desktop, leaseEpoch: 1, alive: true)
        guard case .success(let wsFrame) = WireFrameCodec.encode(.workspaceState([pane])) else {
            return XCTFail("encode failed")
        }
        sm.onBinaryMessage(wsFrame)
        XCTAssertTrue(sm.requestOpenFile(path: "/tmp/report.html"))
        XCTAssertEqual(transport.lastSocket.sent.last?.first, WireFrameCodec.typeFileOpenRequest)

        let txId = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
        let payload = Data("<h1>ok</h1>".utf8)
        let sha = Data(repeating: 0x11, count: 32)
        sm.onBinaryMessage(makeRawFileOfferFrame(txId: txId, reqId: 1, filename: "report.html", mime: "text/html", size: UInt64(payload.count), codec: WireFrameCodec.codecRaw, sha: sha))
        sm.onBinaryMessage(makeRawFileChunkFrame(txId: txId, idx: 0, isLast: true, data: payload))
        guard let url = delegate.receivedUrl else {
            return XCTFail("Expected file URL callback")
        }
        XCTAssertTrue(FileManager.default.fileExists(atPath: url.path))
        XCTAssertEqual(try? Data(contentsOf: url), payload)

        sm.disconnect()
        XCTAssertTrue(delegate.cleared)
        XCTAssertFalse(FileManager.default.fileExists(atPath: url.path))
    }
}
