import XCTest
@testable import GhosttyUnionCore

final class PairingUriValidatorTests: XCTestCase {
    private let keyB64 = String(repeating: "A", count: 43)

    func testParsesValidCanonicalV1UriWithAndWithoutDirectEndpoint() {
        let uri = "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com%2Fv1%2Frelay&admit=\(keyB64)&pub=\(keyB64)&secret=\(keyB64)&name=MacBook&direct=192.168.50.10%3A39471"
        guard case .success(let parsed) = PairingUriValidator.parse(uri) else {
            return XCTFail("Expected valid canonical pairing URI")
        }
        XCTAssertEqual(parsed.relayUrl, "wss://relay.example.com/v1/relay")
        XCTAssertEqual(parsed.hostName, "MacBook")
        XCTAssertEqual(parsed.directEndpoint, "192.168.50.10:39471")
        XCTAssertEqual(parsed.admitHex64.count, 64)
        XCTAssertFalse(parsed.description.contains(parsed.admitHex64))

        let noDirect = "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com&admit=\(keyB64)&pub=\(keyB64)&secret=\(keyB64)&name=Arch"
        guard case .success(let parsed2) = PairingUriValidator.parse(noDirect) else {
            return XCTFail("Expected valid canonical pairing URI without direct")
        }
        XCTAssertEqual(parsed2.directEndpoint, "")
    }

    func testRejectsLegacyFormatLocalhostWsDuplicatesUnknownsAndNonCanonicalB64() {
        let legacyUri = "ghostty-union://pair?v=1&relay=wss%3A%2F%2Frelay.example.com&admit=\(keyB64)&pub=\(keyB64)&sec=\(keyB64)&host=MacBook"
        if case .success = PairingUriValidator.parse(legacyUri) {
            XCTFail("Expected legacy ?v=1&sec=&host= URI rejection")
        }

        let wsUri = "ghostty-union://pair/v1?relay=ws%3A%2F%2Frelay.example.com&admit=\(keyB64)&pub=\(keyB64)&secret=\(keyB64)&name=Box"
        if case .success = PairingUriValidator.parse(wsUri) {
            XCTFail("Expected cleartext ws:// rejection")
        }

        XCTAssertTrue(PairingUriValidator.validateRelayUrl("ws://127.0.0.1:8080", allowLoopbackWs: true))
        XCTAssertTrue(PairingUriValidator.validateRelayUrl("ws://[::1]:8080", allowLoopbackWs: true))
        XCTAssertFalse(PairingUriValidator.validateRelayUrl("ws://localhost:8080", allowLoopbackWs: true))
        XCTAssertFalse(PairingUriValidator.validateRelayUrl("ws://127.0.0.1:8080", allowLoopbackWs: false))
        XCTAssertFalse(PairingUriValidator.validateRelayUrl("wss://relay.example.com?x=1"))
        XCTAssertFalse(PairingUriValidator.validateRelayUrl("wss://user@relay.example.com"))

        let base = "ghostty-union://pair/v1?relay=wss%3A%2F%2Frelay.example.com&admit=\(keyB64)&pub=\(keyB64)&secret=\(keyB64)&name=Arch"
        if case .success = PairingUriValidator.parse(base + "&extra=1") {
            XCTFail("Expected unknown query param rejection")
        }
        if case .success = PairingUriValidator.parse(base + "&name=Dup") {
            XCTFail("Expected duplicate query param rejection")
        }

        let badB64 = String(repeating: "A", count: 42) + "B"
        XCTAssertNil(PairingUriValidator.decodeBase64Url32(badB64))

        XCTAssertTrue(PairingUriValidator.validateDirectEndpoint("10.0.0.2:44443"))
        XCTAssertTrue(PairingUriValidator.validateDirectEndpoint("[::1]:44443"))
        XCTAssertFalse(PairingUriValidator.validateDirectEndpoint("10.0.0.2:0"))
        XCTAssertFalse(PairingUriValidator.validateDirectEndpoint("10.0.0.2:99999"))
        XCTAssertFalse(PairingUriValidator.validateDirectEndpoint("10.0.0.2/path:44443"))
    }
}
