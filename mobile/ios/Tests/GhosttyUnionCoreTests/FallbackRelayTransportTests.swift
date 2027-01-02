import XCTest
@testable import GhosttyUnionCore

final class FallbackRelayTransportTests: XCTestCase {
    private final class MockSocket: RelaySocket {
        var sent: [Data] = []
        var closed = false
        func sendBinary(_ data: Data) -> Bool {
            guard !closed else { return false }
            sent.append(data)
            return true
        }
        func close(code: Int, reason: String) { closed = true }
    }

    private final class MockFactory: RelayTransportFactory {
        var lastListener: RelayTransportListener?
        var lastSocket: MockSocket?
        var openCount = 0
        func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
            openCount += 1
            lastListener = listener
            let s = MockSocket()
            lastSocket = s
            return s
        }
    }

    private final class CapturingListener: RelayTransportListener {
        var messages: [Data] = []
        var openCount = 0
        func onOpen() { openCount += 1 }
        func onBinaryMessage(_ data: Data) { messages.append(data) }
        func onClosed(code: Int, reason: String) {}
        func onFailure(error: String) {}
    }

    func testFailsOverToRelayAndReplaysPendingMessageOnPreReplyFailure() {
        let direct = MockFactory()
        let relay = MockFactory()
        var modes: [ActiveTransportMode] = []
        let fallback = FallbackRelayTransport(
            directTransport: direct,
            relayTransport: relay,
            failoverTimeoutSec: 5.0,
            onTransportSelected: { modes.append($0) }
        )
        let listener = CapturingListener()
        let req = RelayConnectRequest(
            relayUrl: "wss://relay.example.com",
            roomId: "r",
            roomToken: "t",
            admitHex64: String(repeating: "0", count: 64),
            directEndpoint: "192.168.1.10:39471"
        )
        let sock = fallback.open(request: req, listener: listener)
        let hello = Data([1, 2, 3])
        XCTAssertTrue(sock.sendBinary(hello))
        XCTAssertEqual(direct.openCount, 1)
        XCTAssertEqual(relay.openCount, 0)

        direct.lastListener?.onFailure(error: "unreachable")
        XCTAssertEqual(relay.openCount, 1)
        XCTAssertEqual(relay.lastSocket?.sent, [hello])
        XCTAssertEqual(modes.last, .relay)
        sock.close(code: 1000, reason: "done")
    }

    func testStaysOnDirectAfterFirstReply() {
        let direct = MockFactory()
        let relay = MockFactory()
        var modes: [ActiveTransportMode] = []
        let fallback = FallbackRelayTransport(
            directTransport: direct,
            relayTransport: relay,
            failoverTimeoutSec: 5.0,
            onTransportSelected: { modes.append($0) }
        )
        let listener = CapturingListener()
        let req = RelayConnectRequest(
            relayUrl: "wss://relay.example.com",
            roomId: "r",
            roomToken: "t",
            admitHex64: String(repeating: "0", count: 64),
            directEndpoint: "10.0.0.1:39471"
        )
        let sock = fallback.open(request: req, listener: listener)
        direct.lastListener?.onBinaryMessage(Data([9, 9]))
        XCTAssertEqual(listener.messages, [Data([9, 9])])
        XCTAssertEqual(relay.openCount, 0)
        XCTAssertEqual(modes.last, .direct)
        sock.close(code: 1000, reason: "done")
    }

    func testRelayForwarderRetainedWeaklyAndDoesNotDoubleFireOnOpen() {
        final class WeakListenerMockFactory: RelayTransportFactory {
            weak var weakListener: RelayTransportListener?
            var lastSocket: MockSocket?
            var fireOpenSynchronously = false
            func open(request: RelayConnectRequest, listener: RelayTransportListener) -> RelaySocket {
                weakListener = listener
                let s = MockSocket()
                lastSocket = s
                if fireOpenSynchronously {
                    listener.onOpen()
                }
                return s
            }
        }

        let direct = MockFactory()
        let relay = WeakListenerMockFactory()
        relay.fireOpenSynchronously = true
        let fallback = FallbackRelayTransport(
            directTransport: direct,
            relayTransport: relay,
            failoverTimeoutSec: 5.0
        )
        let listener = CapturingListener()
        let req = RelayConnectRequest(
            relayUrl: "wss://relay.example.com",
            roomId: "r",
            roomToken: "t",
            admitHex64: String(repeating: "0", count: 64),
            directEndpoint: "192.168.1.10:39471"
        )
        let sock = fallback.open(request: req, listener: listener)
        direct.lastListener?.onOpen()
        XCTAssertEqual(listener.openCount, 1)
        let msg1 = Data([0x02, 0xAA])
        XCTAssertTrue(sock.sendBinary(msg1))

        direct.lastListener?.onFailure(error: "unreachable")
        XCTAssertNotNil(relay.weakListener, "Relay forwarder must remain retained after fallback")
        XCTAssertEqual(listener.openCount, 1, "Fallback must not fire upstream onOpen() twice")
        XCTAssertEqual(relay.lastSocket?.sent, [msg1], "Original msg1 must be replayed exactly once")

        let reply = Data([0x03, 0xBB])
        relay.weakListener?.onBinaryMessage(reply)
        XCTAssertEqual(listener.messages, [reply])

        sock.close(code: 1000, reason: "done")
        XCTAssertNil(relay.weakListener, "Relay forwarder should be released on close")
    }
}
