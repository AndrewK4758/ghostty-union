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

        enum CodingKeys: String, CodingKey {
            case name, uri, epoch
            case allowLoopbackWs = "allow_loopback_ws"
            case relayUrl = "relay_url"
            case admitHex64 = "admit_hex64"
            case hostPubB64url = "host_pub_b64url"
            case roomSecretB64url = "room_secret_b64url"
            case hostName = "host_name"
            case directEndpoint = "direct_endpoint"
            case expectedRoomId = "expected_room_id"
            case expectedRoomToken = "expected_room_token"
        }
    }

    private struct PairingVectorInvalid: Decodable {
        let name: String
        let uri: String
        let allowLoopbackWs: Bool

        enum CodingKeys: String, CodingKey {
            case name, uri
            case allowLoopbackWs = "allow_loopback_ws"
        }
    }

    private struct DirectEndpointVectors: Decodable {
        let valid: [String]
        let invalid: [String]
    }

    private struct PairingVectorsFile: Decodable {
        let valid: [PairingVectorValid]
        let invalid: [PairingVectorInvalid]
        let directEndpoints: DirectEndpointVectors

        enum CodingKeys: String, CodingKey {
            case valid, invalid
            case directEndpoints = "direct_endpoints"
        }
    }

    private struct WireFrameVectorValid: Decodable {
        let name: String
        let kind: String
        let frameType: UInt8
        let direction: String
        let hex: String

        enum CodingKeys: String, CodingKey {
            case name, kind, direction, hex
            case frameType = "frame_type"
        }
    }

    private struct WireFrameVectorInvalid: Decodable {
        let name: String
        let hex: String
    }

    private struct WireFrameVectorsFile: Decodable {
        let valid: [WireFrameVectorValid]
        let invalidFrames: [WireFrameVectorInvalid]

        enum CodingKeys: String, CodingKey {
            case valid
            case invalidFrames = "invalid_frames"
        }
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
        let file = try JSONDecoder().decode(PairingVectorsFile.self, from: Data(contentsOf: url))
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
        let file = try JSONDecoder().decode(WireFrameVectorsFile.self, from: Data(contentsOf: url))

        let uuid1 = "11111111-2222-4333-8444-555555555555"
        let uuid2 = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
        let outboundOnlyExpected: [String: RemoteWireFrame] = [
            "pane_attach": .paneAttach(
                paneId: uuid1,
                lastSeenSeq: 42,
                ghosttyVtVersion: "1.1.0",
                supportedCodecs: WireFrameCodec.codecBitRaw | WireFrameCodec.codecBitZlib,
                clientInstanceId: uuid2,
                forceFormatter: true,
                lastAppliedInputSeq: 9
            ),
            "pane_input": .paneInput(
                paneId: uuid1,
                clientInstanceId: uuid2,
                clientInputSeq: 17,
                data: Data("ls\n".utf8)
            ),
            "lease_acquire": .leaseAcquire(
                paneId: uuid1,
                expectedEpoch: 3,
                cols: 80,
                rows: 24,
                force: true
            ),
            "lease_release": .leaseRelease(
                paneId: uuid1,
                leaseEpoch: 4
            ),
            "file_open_request": .fileOpenRequest(
                paneId: uuid1,
                path: "/tmp/report.html",
                requestId: 12
            ),
        ]

        for v in file.valid {
            let bytes = decodeHex(v.hex)
            XCTAssertEqual(bytes.first, v.frameType, v.name)

            if let outbound = outboundOnlyExpected[v.name] {
                guard case .success(let encoded) = WireFrameCodec.encode(outbound) else {
                    XCTFail("Expected outbound-only frame vector '\(v.name)' to encode")
                    continue
                }
                XCTAssertEqual(encoded, bytes, v.name)
                continue
            }

            guard case .success(let decoded) = WireFrameCodec.decode(bytes) else {
                XCTFail("Expected valid frame vector '\(v.name)' to decode")
                continue
            }

            switch decoded {
            case .workspaceState, .ping, .pong, .paneManage, .paneNotification, .fileAck:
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
