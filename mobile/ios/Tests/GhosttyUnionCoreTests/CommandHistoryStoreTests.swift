import XCTest
@testable import GhosttyUnionCore

final class CommandHistoryStoreTests: XCTestCase {
    func testDedupsFiltersSecretsAndSuggestsPrefixes() {
        var state = CommandHistoryState()
        state = state.recording("ls -la", nowUtcSec: 10)
        state = state.recording("docker compose logs -f", nowUtcSec: 20)
        state = state.recording("echo docker ps", nowUtcSec: 30)
        state = state.recording("ls -la", nowUtcSec: 40)
        state = state.recording("export API_TOKEN=secret123", nowUtcSec: 50)
        state = state.recording("PRIVATE_KEY=deadbeef ./app", nowUtcSec: 55)
        state = state.recording("Authorization: Bearer abc", nowUtcSec: 60)

        XCTAssertEqual(state.entries.count, 3)
        XCTAssertEqual(state.entries.first?.command, "ls -la")
        XCTAssertEqual(state.entries.first?.useCount, 2)

        let suggestions = state.inlineSuggestions(draft: "docker")
        XCTAssertEqual(suggestions.map(\.command), ["docker compose logs -f", "echo docker ps"])
        XCTAssertTrue(state.inlineSuggestions(draft: "d").isEmpty)
        XCTAssertEqual(state.removing("ls -la").entries.count, 2)
        XCTAssertTrue(state.cleared().entries.isEmpty)
    }

    func testEncoderSupportsDecckmAppCursorArrows() {
        let enc = TerminalKeyEncoder()
        XCTAssertEqual(enc.encodeAccessory(.arrowUp, appCursorKeys: false), Data("\u{1B}[A".utf8))
        XCTAssertEqual(enc.encodeAccessory(.arrowUp, appCursorKeys: true), Data("\u{1B}OA".utf8))
        XCTAssertEqual(enc.encodeAccessory(.arrowLeft, appCursorKeys: true), Data("\u{1B}OD".utf8))
        XCTAssertEqual(enc.tapCtrl(), .armedOnce)
        XCTAssertEqual(enc.encodeTextInput("c"), Data([0x03]))
        XCTAssertEqual(enc.ctrlState, .off)
    }
}
