import XCTest
@testable import GhosttyUnionCore

final class KeychainHostStoreTests: XCTestCase {
    func testDeduplicatesByPubkeyPreservesDirectEndpointAndRemoves() throws {
        let store = KeychainHostStore(backend: InMemoryKeychainBackend())
        let h1 = PairedHostRecord(
            hostId: "host-1",
            hostName: "Laptop",
            relayUrl: "wss://relay.example.com",
            admitHex64: String(repeating: "a", count: 64),
            hostStaticPubB64Url: String(repeating: "A", count: 43),
            roomSecretB64Url: String(repeating: "B", count: 43),
            clientPrivateKeyB64Url: String(repeating: "C", count: 43),
            clientPublicKeyB64Url: String(repeating: "D", count: 43),
            pairedAtUtcSec: 100,
            directEndpoint: "192.168.50.10:39471"
        )
        try store.saveHost(h1)
        let repair = PairedHostRecord(
            hostId: "host-2",
            hostName: "Laptop Renamed",
            relayUrl: "wss://relay.example.com",
            admitHex64: h1.admitHex64,
            hostStaticPubB64Url: h1.hostStaticPubB64Url,
            roomSecretB64Url: h1.roomSecretB64Url,
            clientPrivateKeyB64Url: h1.clientPrivateKeyB64Url,
            clientPublicKeyB64Url: h1.clientPublicKeyB64Url,
            pairedAtUtcSec: 200,
            directEndpoint: ""
        )
        let after = try store.saveHost(repair)
        XCTAssertEqual(after.count, 1)
        XCTAssertEqual(after[0].hostId, "host-2")
        XCTAssertEqual(after[0].directEndpoint, "192.168.50.10:39471")

        let updated = try store.updateDirectEndpoint(hostId: "host-2", endpoint: "10.0.0.5:44443")
        XCTAssertEqual(updated[0].directEndpoint, "10.0.0.5:44443")

        XCTAssertThrowsError(try store.updateDirectEndpoint(hostId: "host-2", endpoint: "invalid"))
        let empty = try store.removeHost(hostId: "host-2")
        XCTAssertTrue(empty.isEmpty)
    }
}
