import XCTest
@testable import GhosttyUnionCore

final class WireFrameCodecTests: XCTestCase {
    private let uuid = "11111111-2222-4333-8444-555555555555"

    func testRejectsDesktopLocalOnlyFrames() {
        XCTAssertTrue(WireFrameCodec.isRemoteWireFrameType(0x01))
        XCTAssertTrue(WireFrameCodec.isRemoteWireFrameType(0x10))
        XCTAssertFalse(WireFrameCodec.isRemoteWireFrameType(0x80))
        XCTAssertFalse(WireFrameCodec.isRemoteWireFrameType(0x86))
        let badLocal = Data([0x83, 0, 0, 0, 0])
        if case .success = WireFrameCodec.decode(badLocal) {
            XCTFail("Expected local frame rejection")
        }
    }

    func testRoundTripsWorkspaceStatePingAndPaneManage() {
        let pane = PaneSummary(
            paneId: uuid,
            title: "Build",
            cwd: "/home/user",
            cols: 80,
            rows: 24,
            promptState: .waitingForInput,
            leaseHolder: .mobile,
            leaseEpoch: 7,
            alive: true,
            tabId: "tab-1",
            tabTitle: "Main",
            tabIndex: 1,
            foregroundProcess: "zsh"
        )
        guard case .success(let wsBytes) = WireFrameCodec.encode(.workspaceState([pane])),
              case .success(.workspaceState(let decoded)) = WireFrameCodec.decode(wsBytes) else {
            return XCTFail("WorkspaceState round-trip failed")
        }
        XCTAssertEqual(decoded, [pane])

        guard case .success(let pmBytes) = WireFrameCodec.encode(
            .paneManage(op: .splitPane, targetPaneId: uuid, cols: 80, rows: 24, splitVertical: true)
        ),
              case .success(.paneManage(let op, let target, let c, let r, let v)) = WireFrameCodec.decode(pmBytes) else {
            return XCTFail("PaneManage round-trip failed")
        }
        XCTAssertEqual(op, .splitPane)
        XCTAssertEqual(target, uuid)
        XCTAssertEqual(c, 80)
        XCTAssertEqual(r, 24)
        XCTAssertTrue(v)

        // CreateTab requires empty targetPaneId.
        if case .success = WireFrameCodec.encode(
            .paneManage(op: .createTab, targetPaneId: uuid, cols: 80, rows: 24, splitVertical: false)
        ) {
            XCTFail("Expected CreateTab non-empty target rejection")
        }

        XCTAssertTrue(WireFrameCodec.isRemoteWireFrameType(0x11))
        XCTAssertTrue(WireFrameCodec.isRemoteWireFrameType(0x15))
        XCTAssertFalse(WireFrameCodec.isRemoteWireFrameType(0x16))
        guard case .success(let notifBytes) = WireFrameCodec.encode(
            .paneNotification(
                paneId: uuid,
                kind: .commandFinished,
                hasExitCode: true,
                exitCode: -3,
                title: "Command failed",
                body: "make test",
                eventId: 77
            )
        ),
              case .success(.paneNotification(let np, let nk, let nhe, let nec, let nt, let nb, let neid)) =
                WireFrameCodec.decode(notifBytes) else {
            return XCTFail("PaneNotification round-trip failed")
        }
        XCTAssertEqual(np, uuid)
        XCTAssertEqual(nk, .commandFinished)
        XCTAssertTrue(nhe)
        XCTAssertEqual(nec, -3)
        XCTAssertEqual(nt, "Command failed")
        XCTAssertEqual(nb, "make test")
        XCTAssertEqual(neid, 77)
    }

    func testFileTransferFramesAndLinkDetector() {
        let txId = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
        XCTAssertTrue(WireFrameCodec.isSafeRemoteFilename("report.html"))
        XCTAssertFalse(WireFrameCodec.isSafeRemoteFilename("../secret.env"))
        XCTAssertFalse(WireFrameCodec.isSafeRemoteFilename("dir/file.txt"))

        guard case .success(let reqBytes) = WireFrameCodec.encode(
            .fileOpenRequest(paneId: uuid, path: "/tmp/report.html", requestId: 5)
        ) else {
            return XCTFail("FileOpenRequest encode failed")
        }
        XCTAssertEqual(reqBytes.first, WireFrameCodec.typeFileOpenRequest)

        guard case .success(let ackBytes) = WireFrameCodec.encode(
            .fileAck(transferId: txId, status: .chunkAck, nextChunkIndex: 2, reason: "")
        ),
              case .success(.fileAck(let decodedTx, let status, let nextIdx, let reason)) =
                WireFrameCodec.decode(ackBytes) else {
            return XCTFail("FileAck round-trip failed")
        }
        XCTAssertEqual(decodedTx, txId)
        XCTAssertEqual(status, .chunkAck)
        XCTAssertEqual(nextIdx, 2)
        XCTAssertEqual(reason, "")

        let line = "open \"/tmp/report.html:12:3\","
        let cells = line.enumerated().map { idx, ch in
            RenderCell(row: 0, col: UInt16(idx), spanCols: 1, styleFlags: 0, fgArgb: 0xFFFFFFFF, bgArgb: 0xFF000000, text: String(ch))
        }
        let frame = RenderFrame(
            cols: 40, rows: 4, defaultBgArgb: 0xFF000000, defaultFgArgb: 0xFFFFFFFF,
            cursorArgb: 0xFFFFFFFF, cursorX: 0, cursorY: 0, cursorVisible: true, cursorStyle: 0,
            modeFlags: 0, cells: cells
        )
        XCTAssertEqual(TerminalFileLinkDetector.extractFilePathAt(frame: frame, col: 10, row: 0), "/tmp/report.html:12:3")
        XCTAssertEqual(TerminalFileLinkDetector.displayBasename("/tmp/report.html:12:3"), "report.html")
    }
}
