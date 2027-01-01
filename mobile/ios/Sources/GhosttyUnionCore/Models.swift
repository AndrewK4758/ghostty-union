import Foundation

public enum ActiveTransportMode: String, Codable, Equatable, Sendable {
    case none
    case direct
    case relay
}

public enum PromptState: UInt8, Codable, Equatable, Sendable {
    case unknown = 0
    case running = 1
    case waitingForInput = 2

    public static func fromWire(_ value: UInt8) -> PromptState {
        PromptState(rawValue: value) ?? .unknown
    }
}

public enum LeaseHolder: UInt8, Codable, Equatable, Sendable {
    case none = 0
    case desktop = 1
    case mobile = 2

    public static func fromWire(_ value: UInt8) -> LeaseHolder {
        LeaseHolder(rawValue: value) ?? .none
    }
}

public enum PaneManageOp: UInt8, Codable, Equatable, Sendable {
    case createTab = 0
    case splitPane = 1
    case closeExitedPane = 2
}

public enum SessionConnectionState: Equatable, Sendable {
    case disconnected
    case pairing
    case connecting
    case connected
    case reconnecting
    case roaming
    case pausedScreenOff
    case authError(String)
    case roleReplaced
}

public struct PairedHostRecord: Codable, Equatable, Identifiable, CustomStringConvertible, Sendable {
    public var id: String { hostId }
    public let hostId: String
    public var hostName: String
    public var relayUrl: String
    public var admitHex64: String
    public var hostStaticPubB64Url: String
    public var roomSecretB64Url: String
    public var clientPrivateKeyB64Url: String
    public var clientPublicKeyB64Url: String
    public var pairedAtUtcSec: Int64
    public var directEndpoint: String

    public init(
        hostId: String,
        hostName: String,
        relayUrl: String,
        admitHex64: String,
        hostStaticPubB64Url: String,
        roomSecretB64Url: String,
        clientPrivateKeyB64Url: String,
        clientPublicKeyB64Url: String,
        pairedAtUtcSec: Int64,
        directEndpoint: String = ""
    ) {
        self.hostId = hostId
        self.hostName = hostName
        self.relayUrl = relayUrl
        self.admitHex64 = admitHex64
        self.hostStaticPubB64Url = hostStaticPubB64Url
        self.roomSecretB64Url = roomSecretB64Url
        self.clientPrivateKeyB64Url = clientPrivateKeyB64Url
        self.clientPublicKeyB64Url = clientPublicKeyB64Url
        self.pairedAtUtcSec = pairedAtUtcSec
        self.directEndpoint = directEndpoint
    }

    public var description: String {
        "PairedHostRecord(hostId=\(hostId), hostName=\(hostName), relayUrl=\(relayUrl), " +
        "directEndpoint=\(directEndpoint), secrets=<redacted>)"
    }
}

public struct PaneSummary: Equatable, Identifiable, Sendable {
    public static let defaultTabId = "default"
    public static let defaultTabTitle = "Terminal"

    public var id: String { paneId }
    public let paneId: String
    public let title: String
    public let cwd: String
    public let cols: UInt16
    public let rows: UInt16
    public let promptState: PromptState
    public let leaseHolder: LeaseHolder
    public let leaseEpoch: UInt64
    public let alive: Bool
    public let tabId: String
    public let tabTitle: String
    public let tabIndex: UInt32
    public let foregroundProcess: String

    public init(
        paneId: String,
        title: String,
        cwd: String,
        cols: UInt16,
        rows: UInt16,
        promptState: PromptState,
        leaseHolder: LeaseHolder,
        leaseEpoch: UInt64,
        alive: Bool,
        tabId: String = PaneSummary.defaultTabId,
        tabTitle: String = PaneSummary.defaultTabTitle,
        tabIndex: UInt32 = 0,
        foregroundProcess: String = ""
    ) {
        self.paneId = paneId
        self.title = title
        self.cwd = cwd
        self.cols = cols
        self.rows = rows
        self.promptState = promptState
        self.leaseHolder = leaseHolder
        self.leaseEpoch = leaseEpoch
        self.alive = alive
        self.tabId = tabId
        self.tabTitle = tabTitle
        self.tabIndex = tabIndex
        self.foregroundProcess = foregroundProcess
    }
}

public struct WorkspaceTab: Equatable, Identifiable, Sendable {
    public var id: String { tabId }
    public let tabId: String
    public let tabTitle: String
    public let tabIndex: UInt32
    public let panes: [PaneSummary]

    public static func group(panes: [PaneSummary]) -> [WorkspaceTab] {
        var order: [String] = []
        var byTab: [String: [PaneSummary]] = [:]
        var titles: [String: String] = [:]
        var indices: [String: UInt32] = [:]

        for pane in panes {
            let tid = pane.tabId.isEmpty ? PaneSummary.defaultTabId : pane.tabId
            if byTab[tid] == nil {
                order.append(tid)
                byTab[tid] = []
                titles[tid] = pane.tabTitle.isEmpty ? PaneSummary.defaultTabTitle : pane.tabTitle
                indices[tid] = pane.tabIndex
            }
            byTab[tid]?.append(pane)
        }

        return order.map { tid in
            WorkspaceTab(
                tabId: tid,
                tabTitle: titles[tid] ?? PaneSummary.defaultTabTitle,
                tabIndex: indices[tid] ?? 0,
                panes: byTab[tid] ?? []
            )
        }.sorted { lhs, rhs in
            if lhs.tabIndex != rhs.tabIndex { return lhs.tabIndex < rhs.tabIndex }
            return lhs.tabId < rhs.tabId
        }
    }
}

public struct RenderCell: Equatable, Sendable {
    public let row: UInt16
    public let col: UInt16
    public let spanCols: UInt8
    public let styleFlags: UInt8
    public let fgArgb: UInt32
    public let bgArgb: UInt32
    public let text: String

    public var isBold: Bool { (styleFlags & 0x01) != 0 }
    public var isItalic: Bool { (styleFlags & 0x02) != 0 }
    public var isFaint: Bool { (styleFlags & 0x04) != 0 }
    public var isUnderline: Bool { (styleFlags & 0x08) != 0 }
    public var isStrikethrough: Bool { (styleFlags & 0x10) != 0 }

    public init(row: UInt16, col: UInt16, spanCols: UInt8, styleFlags: UInt8, fgArgb: UInt32, bgArgb: UInt32, text: String) {
        self.row = row
        self.col = col
        self.spanCols = max(1, spanCols)
        self.styleFlags = styleFlags
        self.fgArgb = fgArgb
        self.bgArgb = bgArgb
        self.text = text
    }
}

/// Binary render frame matching mobile/android/app/src/main/cpp/TerminalRenderPacker.cpp (little-endian).
public struct RenderFrame: Equatable, Sendable {
    public static let flagAltScreen: UInt16 = 0x0001
    public static let flagMouseTracking: UInt16 = 0x0002
    public static let flagAppCursorKeys: UInt16 = 0x0004
    public static let flagHasScrollback: UInt16 = 0x0008
    public static let flagViewportScrolledUp: UInt16 = 0x0010

    public static let empty = RenderFrame(
        cols: 80,
        rows: 24,
        defaultBgArgb: 0xFF111318,
        defaultFgArgb: 0xFFE6E9EF,
        cursorArgb: 0xFFF5A97F,
        cursorX: 0,
        cursorY: 0,
        cursorVisible: true,
        cursorStyle: 0,
        modeFlags: 0,
        cells: []
    )

    public let cols: UInt16
    public let rows: UInt16
    public let defaultBgArgb: UInt32
    public let defaultFgArgb: UInt32
    public let cursorArgb: UInt32
    public let cursorX: UInt16
    public let cursorY: UInt16
    public let cursorVisible: Bool
    public let cursorStyle: UInt8
    public let modeFlags: UInt16
    public let cells: [RenderCell]

    public var isAlternateScreen: Bool { (modeFlags & Self.flagAltScreen) != 0 }
    public var isMouseTracking: Bool { (modeFlags & Self.flagMouseTracking) != 0 }
    public var isAppCursorKeys: Bool { (modeFlags & Self.flagAppCursorKeys) != 0 }
    public var hasScrollback: Bool { (modeFlags & Self.flagHasScrollback) != 0 }
    public var isViewportScrolledUp: Bool { (modeFlags & Self.flagViewportScrolledUp) != 0 }

    public init(
        cols: UInt16,
        rows: UInt16,
        defaultBgArgb: UInt32,
        defaultFgArgb: UInt32,
        cursorArgb: UInt32,
        cursorX: UInt16,
        cursorY: UInt16,
        cursorVisible: Bool,
        cursorStyle: UInt8,
        modeFlags: UInt16,
        cells: [RenderCell]
    ) {
        self.cols = cols
        self.rows = rows
        self.defaultBgArgb = defaultBgArgb
        self.defaultFgArgb = defaultFgArgb
        self.cursorArgb = cursorArgb
        self.cursorX = cursorX
        self.cursorY = cursorY
        self.cursorVisible = cursorVisible
        self.cursorStyle = cursorStyle
        self.modeFlags = modeFlags
        self.cells = cells
    }

    public static func decode(_ data: Data) -> RenderFrame {
        guard data.count >= 28 else { return .empty }
        let bytes = [UInt8](data)
        var offset = 0

        func readU8() -> UInt8 {
            let v = bytes[offset]
            offset += 1
            return v
        }
        func readU16Le() -> UInt16 {
            let v = UInt16(bytes[offset]) | (UInt16(bytes[offset + 1]) << 8)
            offset += 2
            return v
        }
        func readU32Le() -> UInt32 {
            let v = UInt32(bytes[offset]) |
                    (UInt32(bytes[offset + 1]) << 8) |
                    (UInt32(bytes[offset + 2]) << 16) |
                    (UInt32(bytes[offset + 3]) << 24)
            offset += 4
            return v
        }

        let cols = max(1, readU16Le())
        let rows = max(1, readU16Le())
        let defBg = readU32Le()
        let defFg = readU32Le()
        let curArgb = readU32Le()
        let curX = readU16Le()
        let curY = readU16Le()
        let curVis = readU8() != 0
        let curStyle = readU8()
        let modeFlags = readU16Le()
        let cellCount = Int(readU32Le())
        guard cellCount >= 0 && cellCount <= 262_144 else { return .empty }

        var cells: [RenderCell] = []
        cells.reserveCapacity(min(cellCount, 4096))
        for _ in 0..<cellCount {
            guard offset + 16 <= bytes.count else { break }
            let row = readU16Le()
            let col = readU16Le()
            let span = readU8()
            let flags = readU8()
            let fg = readU32Le()
            let bg = readU32Le()
            let ulen = Int(readU16Le())
            guard offset + ulen <= bytes.count else { break }
            let text: String
            if ulen > 0 {
                text = String(bytes: bytes[offset..<(offset + ulen)], encoding: .utf8) ?? ""
                offset += ulen
            } else {
                text = ""
            }
            cells.append(RenderCell(row: row, col: col, spanCols: span, styleFlags: flags, fgArgb: fg, bgArgb: bg, text: text))
        }

        return RenderFrame(
            cols: cols,
            rows: rows,
            defaultBgArgb: defBg,
            defaultFgArgb: defFg,
            cursorArgb: curArgb,
            cursorX: curX,
            cursorY: curY,
            cursorVisible: curVis,
            cursorStyle: curStyle,
            modeFlags: modeFlags,
            cells: cells
        )
    }
}

public enum StickyModifierState: String, Codable, Equatable, Sendable {
    case off
    case armedOnce
    case locked

    public mutating func tap(doubleTap: Bool = false) -> StickyModifierState {
        if doubleTap {
            self = (self == .locked) ? .off : .locked
        } else {
            switch self {
            case .off: self = .armedOnce
            case .armedOnce: self = .locked
            case .locked: self = .off
            }
        }
        return self
    }
}

public enum AccessoryKey: String, Codable, Equatable, Sendable {
    case esc, tab
    case arrowUp, arrowDown, arrowLeft, arrowRight
    case home, end, pageUp, pageDown
    case enter, backspace
    case ctrlC, ctrlD, ctrlZ, ctrlL
    case slash, pipe, dash, tilde
}

public struct QuickKeyItem: Codable, Equatable, Identifiable, Sendable {
    public enum Kind: String, Codable, Sendable {
        case builtIn
        case snippet
    }

    public let id: String
    public let kind: Kind
    public let label: String
    public let text: String
    public let sendEnter: Bool

    public static func builtIn(_ id: String, label: String) -> QuickKeyItem {
        QuickKeyItem(id: id, kind: .builtIn, label: label, text: "", sendEnter: false)
    }

    public static func snippet(label: String, text: String, sendEnter: Bool = false) -> QuickKeyItem {
        let cleanLabel = QuickKeyStripConfig.sanitize(label, maxLen: 24)
        let cleanText = QuickKeyStripConfig.sanitize(text, maxLen: 128)
        return QuickKeyItem(
            id: "snip-\(UUID().uuidString.prefix(8))",
            kind: .snippet,
            label: cleanLabel,
            text: cleanText,
            sendEnter: sendEnter
        )
    }
}

public struct QuickKeyStripConfig: Codable, Equatable, Sendable {
    public static let maxSnippets = 16
    public var items: [QuickKeyItem]

    public init(items: [QuickKeyItem] = Self.defaultItems) {
        self.items = items
    }

    public static let defaultItems: [QuickKeyItem] = [
        .builtIn("esc", label: "Esc"),
        .builtIn("tab", label: "Tab"),
        .builtIn("ctrl", label: "Ctrl"),
        .builtIn("alt", label: "Alt"),
        .builtIn("backspace", label: "⌫"),
        .builtIn("enter", label: "↵"),
        .builtIn("paste", label: "Paste"),
        .builtIn("pgup", label: "PgUp"),
        .builtIn("pgdn", label: "PgDn"),
    ]

    public static func sanitize(_ raw: String, maxLen: Int) -> String {
        let filtered = raw.unicodeScalars.filter { $0.value != 0 && $0 != "\r" && $0 != "\n" }
        return String(String.UnicodeScalarView(filtered)).trimmingCharacters(in: .whitespacesAndNewlines).prefix(maxLen).description
    }

    public mutating func addSnippet(label: String, text: String, sendEnter: Bool = false) {
        let snippetCount = items.filter { $0.kind == .snippet }.count
        guard snippetCount < Self.maxSnippets else { return }
        let item = QuickKeyItem.snippet(label: label, text: text, sendEnter: sendEnter)
        guard !item.label.isEmpty && !item.text.isEmpty else { return }
        items.append(item)
    }

    public mutating func removeSnippet(id: String) {
        items.removeAll { $0.kind == .snippet && $0.id == id }
    }
}

public final class TerminalKeyEncoder {
    public private(set) var ctrlState: StickyModifierState = .off
    public private(set) var altState: StickyModifierState = .off

    public init() {}

    @discardableResult
    public func tapCtrl(doubleTap: Bool = false) -> StickyModifierState {
        ctrlState.tap(doubleTap: doubleTap)
    }

    @discardableResult
    public func tapAlt(doubleTap: Bool = false) -> StickyModifierState {
        altState.tap(doubleTap: doubleTap)
    }

    public func encodeAccessory(_ key: AccessoryKey, appCursorKeys: Bool = false) -> Data {
        let raw: Data
        switch key {
        case .esc: raw = Data([0x1B])
        case .tab: raw = Data([0x09])
        case .arrowUp: raw = Data((appCursorKeys ? "\u{1B}OA" : "\u{1B}[A").utf8)
        case .arrowDown: raw = Data((appCursorKeys ? "\u{1B}OB" : "\u{1B}[B").utf8)
        case .arrowRight: raw = Data((appCursorKeys ? "\u{1B}OC" : "\u{1B}[C").utf8)
        case .arrowLeft: raw = Data((appCursorKeys ? "\u{1B}OD" : "\u{1B}[D").utf8)
        case .home: raw = Data("\u{1B}[H".utf8)
        case .end: raw = Data("\u{1B}[F".utf8)
        case .pageUp: raw = Data("\u{1B}[5~".utf8)
        case .pageDown: raw = Data("\u{1B}[6~".utf8)
        case .enter: raw = Data([0x0D])
        case .backspace: raw = Data([0x7F])
        case .ctrlC: raw = Data([0x03])
        case .ctrlD: raw = Data([0x04])
        case .ctrlZ: raw = Data([0x1A])
        case .ctrlL: raw = Data([0x0C])
        case .slash: raw = Data("/".utf8)
        case .pipe: raw = Data("|".utf8)
        case .dash: raw = Data("-".utf8)
        case .tilde: raw = Data("~".utf8)
        }
        let out = (altState != .off && key != .esc) ? (Data([0x1B]) + raw) : raw
        if ctrlState == .armedOnce { ctrlState = .off }
        if altState == .armedOnce { altState = .off }
        return out
    }

    public func encodeTextInput(_ text: String) -> Data {
        guard !text.isEmpty else { return Data() }
        let useAlt = altState != .off
        var base: Data
        if ctrlState == .off {
            base = Data(text.replacingOccurrences(of: "\n", with: "\r").utf8)
        } else {
            let first = text.first!
            if ctrlState == .armedOnce { ctrlState = .off }
            if let ctrlByte = controlByte(for: first) {
                let tail = String(text.dropFirst()).replacingOccurrences(of: "\n", with: "\r")
                base = Data([ctrlByte]) + Data(tail.utf8)
            } else {
                base = Data(text.replacingOccurrences(of: "\n", with: "\r").utf8)
            }
        }
        if altState == .armedOnce { altState = .off }
        if useAlt && !base.isEmpty {
            return Data([0x1B]) + base
        }
        return base
    }

    public func encodePromptComposerSubmit(_ promptText: String, submitEnter: Bool = true) -> Data {
        guard !promptText.isEmpty else { return submitEnter ? Data([0x0D]) : Data() }
        let normalizedScalars = promptText
            .replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
            .unicodeScalars
            .filter { $0.value != 0x1B && $0.value != 0x00 }
        let normalized = String(String.UnicodeScalarView(normalizedScalars))
        let body = normalized.contains("\n") ? "\u{1B}[200~\(normalized)\u{1B}[201~" : normalized
        let payload = submitEnter ? "\(body)\r" : body
        return Data(payload.utf8)
    }

    private func controlByte(for ch: Character) -> UInt8? {
        guard let ascii = ch.asciiValue else { return nil }
        if ascii >= 97 && ascii <= 122 { return ascii - 97 + 1 } // a-z
        if ascii >= 65 && ascii <= 90 { return ascii - 65 + 1 }  // A-Z
        switch ch {
        case "@": return 0x00
        case "[": return 0x1B
        case "\\": return 0x1C
        case "]": return 0x1D
        case "^": return 0x1E
        case "_": return 0x1F
        case "?": return 0x7F
        default: return nil
        }
    }
}
