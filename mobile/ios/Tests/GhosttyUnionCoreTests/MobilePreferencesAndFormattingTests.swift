import XCTest
@testable import GhosttyUnionCore

final class MobilePreferencesAndFormattingTests: XCTestCase {
    func testPreferencesDefaultsAndPersistenceRoundTrip() {
        let backing = InMemoryKeyValueStore()
        let prefs = MobilePreferencesStore(store: backing)

        XCTAssertEqual(prefs.loadAccessoryBarMode(), .keys)
        XCTAssertTrue(prefs.loadRecordHistory())
        XCTAssertFalse(prefs.loadAllowScreenshots())
        XCTAssertTrue(prefs.loadBufferedPromptMode())
        XCTAssertTrue(prefs.loadCommandHistory().entries.isEmpty)

        prefs.saveAccessoryBarMode(.arrows)
        prefs.saveRecordHistory(false)
        prefs.saveAllowScreenshots(true)
        prefs.saveBufferedPromptMode(false)

        let history = CommandHistoryState().recording("git status", nowUtcSec: 1234)
        prefs.saveCommandHistory(history)

        var strip = QuickKeyStripConfig()
        strip.addSnippet(label: "GS", text: "git status", sendEnter: true)
        prefs.saveStripConfig(strip)

        let reloaded = MobilePreferencesStore(store: backing)
        XCTAssertEqual(reloaded.loadAccessoryBarMode(), .arrows)
        XCTAssertFalse(reloaded.loadRecordHistory())
        XCTAssertTrue(reloaded.loadAllowScreenshots())
        XCTAssertFalse(reloaded.loadBufferedPromptMode())
        XCTAssertEqual(reloaded.loadCommandHistory().entries.map(\.command), ["git status"])
        XCTAssertTrue(reloaded.loadStripConfig().items.contains(where: { $0.label == "GS" && $0.sendEnter }))
    }

    func testKeychainHostStoreConformsToHostProfileStoring() throws {
        let store: HostProfileStoring = KeychainHostStore(backend: InMemoryKeychainBackend())
        XCTAssertTrue(try store.loadHosts().isEmpty)

        let host = PairedHostRecord(
            hostId: "h1",
            hostName: "Arch",
            relayUrl: "wss://relay.example.com",
            admitHex64: String(repeating: "a", count: 64),
            hostStaticPubB64Url: String(repeating: "A", count: 43),
            roomSecretB64Url: String(repeating: "B", count: 43),
            clientPrivateKeyB64Url: String(repeating: "C", count: 43),
            clientPublicKeyB64Url: String(repeating: "D", count: 43),
            pairedAtUtcSec: 1000,
            directEndpoint: ""
        )
        let saved = try store.saveHost(host)
        XCTAssertEqual(saved.count, 1)
        let updated = try store.updateDirectEndpoint(hostId: "h1", endpoint: "10.8.0.2:4433")
        XCTAssertEqual(updated.first?.directEndpoint, "10.8.0.2:4433")
        let removed = try store.removeHost(hostId: "h1")
        XCTAssertTrue(removed.isEmpty)
    }

    func testFileTransferErrorFormatterMessages() {
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "remote_file_open_disabled"),
            "Remote file open is disabled on desktop ([mobile].allow_remote_file_open)"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "file_denied_by_policy"),
            "Blocked by desktop secret-file policy"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "file_exceeds_16mib_limit"),
            "File exceeds 16 MiB transfer limit"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "file_not_found"),
            "File not found on desktop"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "not_a_regular_file"),
            "Path is not a regular file"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "symlink_rejected"),
            "Symlink rejected for safety"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "checksum_mismatch"),
            "File integrity check failed"
        )
        XCTAssertEqual(
            FileTransferErrorFormatter.message(for: "some_other_error"),
            "File open failed: some_other_error"
        )
    }
}
