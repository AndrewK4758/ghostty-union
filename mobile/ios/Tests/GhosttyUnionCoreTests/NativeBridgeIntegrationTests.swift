import Foundation
import XCTest
@testable import GhosttyUnionCore

final class NativeBridgeIntegrationTests: XCTestCase {
    func testNativeBridgeRoundTripWhenLinked() {
        if ProcessInfo.processInfo.environment["GHOSTTY_UNION_REQUIRE_NATIVE_BRIDGE"] == "1" {
            XCTAssertTrue(NativeBridgeFactory.isAvailable, "Expected CGhosttyUnionBridge XCFramework to be linked")
        }

        guard let bridge = NativeBridgeFactory.makeDefault() else {
            return
        }

        guard let kp = bridge.generateKeypair() else {
            XCTFail("generateKeypair() returned nil")
            return
        }
        XCTAssertGreaterThanOrEqual(kp.privateKeyB64Url.count, 40)
        XCTAssertGreaterThanOrEqual(kp.publicKeyB64Url.count, 40)

        guard let room = bridge.deriveRoom(roomSecretB64Url: kp.publicKeyB64Url, epoch: 100) else {
            XCTFail("deriveRoom() returned nil")
            return
        }
        XCTAssertEqual(room.roomId.count, 32)
        XCTAssertEqual(room.roomToken.count, 64)

        guard let noise = bridge.createNoiseSession(
            clientPrivateKeyB64Url: kp.privateKeyB64Url,
            expectedHostPubB64Url: kp.publicKeyB64Url
        ) else {
            XCTFail("createNoiseSession() returned nil")
            return
        }
        let xxMsg = noise.startXX()
        XCTAssertNotNil(xxMsg)
        XCTAssertFalse(xxMsg?.isEmpty ?? true)
        let ikMsg = noise.startIK()
        XCTAssertNotNil(ikMsg)
        XCTAssertFalse(ikMsg?.isEmpty ?? true)

        guard let term = bridge.createTerminal(cols: 40, rows: 10) else {
            XCTFail("createTerminal() returned nil")
            return
        }
        XCTAssertTrue(term.feedVt(Data("hello ios\r\n".utf8)))
        let frame = term.currentRenderFrame()
        XCTAssertEqual(frame.cols, 40)
        XCTAssertEqual(frame.rows, 10)
        var row0Chars = Array(repeating: Character(" "), count: Int(frame.cols))
        for cell in frame.cells where cell.row == 0 {
            let idx = Int(cell.col)
            if idx >= 0 && idx < row0Chars.count, let ch = cell.text.first {
                row0Chars[idx] = ch
            }
        }
        let row0 = String(row0Chars)
        XCTAssertTrue(row0.contains("hello ios"), "Expected row 0 to contain 'hello ios', got '\(row0)'")

        // Verify canonical v1 pairing URI accepted by both Swift validator and native C bridge.
        let canonicalUri = "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com" +
            "&admit=\(kp.publicKeyB64Url)" +
            "&pub=\(kp.publicKeyB64Url)" +
            "&secret=\(kp.publicKeyB64Url)" +
            "&name=HostBox" +
            "&direct=192.168.50.10%3A39471"
        guard case .success(let parsed) = PairingUriValidator.parse(canonicalUri) else {
            return XCTFail("Expected PairingUriValidator to accept canonical /v1 URI")
        }
        XCTAssertEqual(parsed.directEndpoint, "192.168.50.10:39471")
        XCTAssertEqual(bridge.decompressDelta(Data("raw".utf8), codec: WireFrameCodec.codecRaw), Data("raw".utf8))
    }
}
