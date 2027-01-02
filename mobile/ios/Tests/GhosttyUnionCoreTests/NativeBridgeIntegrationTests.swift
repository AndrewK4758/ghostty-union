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
        XCTAssertTrue(term.isCompressHistorySupported())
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

        // Verify mouse encoding returns empty when tracking is off, and SGR sequence when on.
        XCTAssertEqual(term.encodeMouseEvent(action: 0, button: 0, col: 2, row: 3, mods: 0), Data())
        XCTAssertTrue(term.feedVt(Data("\u{1b}[?1000h\u{1b}[?1006h".utf8)))
        let mouseSeq = term.encodeMouseEvent(action: 0, button: 0, col: 2, row: 3, mods: 0)
        XCTAssertEqual(mouseSeq, Data("\u{1b}[<0;3;4M".utf8))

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
        XCTAssertTrue(bridge.validateDirectEndpoint("192.168.50.10:39471"))
        XCTAssertFalse(bridge.validateDirectEndpoint("bad-endpoint"))
        guard let nativeParsed = bridge.parsePairingUri(canonicalUri, allowLoopbackWs: false) else {
            return XCTFail("Expected CBridgeAdapter.parsePairingUri to accept canonical /v1 URI")
        }
        XCTAssertEqual(nativeParsed, parsed)
        XCTAssertNotNil(bridge.createSnapshotAssembler())
        guard let receiver = bridge.createFileReceiver() else {
            return XCTFail("createFileReceiver() returned nil")
        }
        // SHA-256 of "ok" (2 bytes): 2689367b205c16ce32ed4200942b8b8b1e262dfc70d9bc9fbc77c49699a4f1df
        let okBytes = Data("ok".utf8)
        let okSha = Data([
            0x26, 0x89, 0x36, 0x7b, 0x20, 0x5c, 0x16, 0xce,
            0x32, 0xed, 0x42, 0x00, 0x94, 0x2b, 0x8b, 0x8b,
            0x1e, 0x26, 0x2d, 0xfc, 0x70, 0xd9, 0xbc, 0x9f,
            0xbc, 0x77, 0xc4, 0x96, 0x99, 0xa4, 0xf1, 0xdf,
        ])
        let txId = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
        let offerAck = receiver.onOffer(
            transferId: txId, requestId: 1, filename: "ok.txt", mimeType: "text/plain",
            uncompressedSize: UInt64(okBytes.count), codec: WireFrameCodec.codecRaw, sha256: okSha
        )
        XCTAssertNotNil(offerAck)
        let step = receiver.onChunk(transferId: txId, chunkIndex: 0, isLast: true, data: okBytes)
        XCTAssertEqual(step?.completedFile?.filename, "ok.txt")
        XCTAssertEqual(step?.completedFile?.payload, okBytes)
        XCTAssertEqual(bridge.decompressDelta(Data("raw".utf8), codec: WireFrameCodec.codecRaw), Data("raw".utf8))
    }
}
