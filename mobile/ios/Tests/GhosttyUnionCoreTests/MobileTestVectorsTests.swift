import Foundation
import XCTest
@testable import GhosttyUnionCore

final class MobileTestVectorsTests: XCTestCase {
    private struct PairingVectorValid: Decodable {
        let name: String
        let uri: String
        let allowLoopbackWs: Bool
        let relayUrl: String
        let admitHex64: String
        let hostPubB64url: String
        let roomSecretB64url: String
        let hostName: String
        let directEndpoint: String
        let epoch: UInt64
        let expectedRoomId: String
        let expectedRoomToken: String
    }

    private struct PairingVectorInvalid: Decodable {
        let name: String
        let uri: String
        let allowLoopbackWs: Bool
    }

    private struct DirectEndpointVectors: Decodable {
        let valid: [String]
        let invalid: [String]
    }

    private struct PairingVectorsFile: Decodable {
        let valid: [PairingVectorValid]
        let invalid: [PairingVectorInvalid]
        let directEndpoints: DirectEndpointVectors
    }

    private struct WireFrameVectorValid: Decodable {
        let name: String
        let kind: String
        let frameType: UInt8
        let direction: String
        let hex: String
    }

    private struct WireFrameVectorInvalid: Decodable {
        let name: String
        let hex: String
    }

    private struct WireFrameVectorsFile: Decodable {
        let valid: [WireFrameVectorValid]
        let invalidFrames: [WireFrameVectorInvalid]
    }

    private func vectorsDir() -> URL {
        // mobile/ios/Tests/GhosttyUnionCoreTests/MobileTestVectorsTests.swift -> mobile/test-vectors
        URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .appendingPathComponent("test-vectors", isDirectory: true)
    }

    private func decodeHex(_ hex: String) -> Data {
        if hex.isEmpty { return Data() }
        var bytes: [UInt8] = []
        bytes.reserveCapacity(hex.count / 2)
        var idx = hex.startIndex
        while idx < hex.endIndex {
            let next = hex.index(idx, offsetBy: 2)
            bytes.append(UInt8(hex[idx..<next], radix: 16)!)
            idx = next
        }
        return Data(bytes)
    }

    func testPairingUriVectorsMatchSharedSpec() throws {
        let url = vectorsDir().appendingPathComponent("pairing_uri_vectors.json")
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        let file = try decoder.decode(PairingVectorsFile.self, from: Data(contentsOf: url))
        let nativeBridge = NativeBridgeFactory.makeDefault()

        for v in file.valid {
            let res = PairingUriValidator.parse(v.uri, allowLoopbackWs: v.allowLoopbackWs)
            guard case .success(let parsed) = res else {
                XCTFail("Expected valid pairing vector '\(v.name)' to parse: \(res)")
                continue
            }
            XCTAssertEqual(parsed.relayUrl, v.relayUrl, v.name)
            XCTAssertEqual(parsed.admitHex64, v.admitHex64, v.name)
            XCTAssertEqual(parsed.hostStaticPubB64Url, v.hostPubB64url, v.name)
            XCTAssertEqual(parsed.roomSecretB64Url, v.roomSecretB64url, v.name)
            XCTAssertEqual(parsed.hostName, v.hostName, v.name)
            XCTAssertEqual(parsed.directEndpoint, v.directEndpoint, v.name)

            if let bridge = nativeBridge {
                XCTAssertEqual(bridge.parsePairingUri(v.uri, allowLoopbackWs: v.allowLoopbackWs), parsed, v.name)
                let room = bridge.deriveRoom(roomSecretB64Url: v.roomSecretB64url, epoch: v.epoch)
                XCTAssertEqual(room?.roomId, v.expectedRoomId, v.name)
                XCTAssertEqual(room?.roomToken, v.expectedRoomToken, v.name)
            }
        }

        for v in file.invalid {
            if case .success = PairingUriValidator.parse(v.uri, allowLoopbackWs: v.allowLoopbackWs) {
                XCTFail("Expected invalid pairing vector '\(v.name)' to fail")
            }
            if let bridge = nativeBridge {
                XCTAssertNil(bridge.parsePairingUri(v.uri, allowLoopbackWs: v.allowLoopbackWs), v.name)
            }
        }

        for ep in file.directEndpoints.valid {
            XCTAssertTrue(PairingUriValidator.validateDirectEndpoint(ep), ep)
            if let bridge = nativeBridge {
                XCTAssertTrue(bridge.validateDirectEndpoint(ep), ep)
            }
        }
        for ep in file.directEndpoints.invalid {
            XCTAssertFalse(PairingUriValidator.validateDirectEndpoint(ep), ep)
            if let bridge = nativeBridge {
                XCTAssertFalse(bridge.validateDirectEndpoint(ep), ep)
            }
        }
    }

    func testWireFrameVectorsMatchSharedSpec() throws {
        let url = vectorsDir().appendingPathComponent("wire_frame_vectors.json")
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        let file = try decoder.decode(WireFrameVectorsFile.self, from: Data(contentsOf: url))

        for v in file.valid {
            let bytes = decodeHex(v.hex)
            XCTAssertEqual(bytes.first, v.frameType, v.name)

            guard case .success(let decoded) = WireFrameCodec.decode(bytes) else {
                XCTFail("Expected valid frame vector '\(v.name)' to decode")
                continue
            }

            switch decoded {
            case .workspaceState, .paneAttach, .paneInput, .leaseAcquire, .leaseRelease,
                 .ping, .pong, .paneManage, .paneNotification:
                guard case .success(let reencoded) = WireFrameCodec.encode(decoded) else {
                    XCTFail("Expected frame vector '\(v.name)' to re-encode")
                    continue
                }
                XCTAssertEqual(reencoded, bytes, v.name)
            default:
                break
            }
        }

        for v in file.invalidFrames {
            let bytes = decodeHex(v.hex)
            if case .success = WireFrameCodec.decode(bytes) {
                XCTFail("Expected invalid frame vector '\(v.name)' to fail decode")
            }
        }
    }
}
