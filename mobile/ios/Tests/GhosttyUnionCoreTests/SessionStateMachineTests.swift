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
        func generateKeypair() -> (privateKeyB64Url: String, publicKeyB64Url: String)? {
            (String(repeating: "C", count: 43), String(repeating: "D", count: 43))
        }
        func deriveRoom(roomSecretB64Url: String, epoch: UInt64) -> DerivedRoomInfo? {
            DerivedRoomInfo(epoch: epoch, roomId: String(repeating: "a", count: 32), roomToken: String(repeating: "b", count: 64))
        }
        func createNoiseSession(clientPrivateKeyB64Url: String, expectedHostPubB64Url: String) -> NoiseBridgeSession? {
            StubNoise()
        }
        func createTerminal(cols: UInt16, rows: UInt16) -> TerminalBridgeHandle? { nil }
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
    }
}
