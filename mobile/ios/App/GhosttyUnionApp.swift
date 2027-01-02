import SwiftUI
import GhosttyUnionCore

extension Color {
    static let solarAccent = Color(red: 1.0, green: 0.827, blue: 0.0)
    static let bgDeep = Color(red: 0.067, green: 0.075, blue: 0.094)
    static let bgSurface = Color(red: 0.102, green: 0.118, blue: 0.153)
    static let borderSubtle = Color(red: 0.204, green: 0.243, blue: 0.322)

    init(argb: UInt32) {
        let a = Double((argb >> 24) & 0xFF) / 255.0
        let r = Double((argb >> 16) & 0xFF) / 255.0
        let g = Double((argb >> 8) & 0xFF) / 255.0
        let b = Double(argb & 0xFF) / 255.0
        self.init(.sRGB, red: r, green: g, blue: b, opacity: a)
    }
}

struct PreviewedSharedFile: Identifiable, Equatable {
    let id = UUID()
    let url: URL
    let filename: String
    let mimeType: String
}

enum AccessoryBarMode: String {
    case keys
    case arrows
}

@MainActor
final class SessionViewModel: ObservableObject, SessionStateDelegate {
    @Published var snapshot = SessionSnapshot()
    @Published var savedHosts: [PairedHostRecord] = []
    @Published var commandHistory = CommandHistoryState()
    @Published var stripConfig = QuickKeyStripConfig()
    @Published var ctrlState: StickyModifierState = .off
    @Published var altState: StickyModifierState = .off
    @Published var bufferedPromptMode = true
    @Published var accessoryBarMode: AccessoryBarMode = .keys
    @Published var recordHistory = true
    @Published var allowScreenshots = false
    @Published var pairingError: String?
    @Published var previewedFile: PreviewedSharedFile?

    private let hostStore = KeychainHostStore()
    private let historyKey = "ghostty_union_ios_command_history_v1"
    private let stripKey = "ghostty_union_ios_quick_strip_v1"
    private lazy var stateMachine: SessionStateMachine = {
        let transport = FallbackRelayTransport { [weak self] mode in
            Task { @MainActor in
                self?.stateMachine.onTransportModeSelected(mode)
            }
        }
        let bridge: GhosttyUnionNativeBridge? = NativeBridgeFactory.makeDefault()
        let sm = SessionStateMachine(transportFactory: transport, nativeBridge: bridge)
        sm.delegate = self
        return sm
    }()

    init() {
        savedHosts = (try? hostStore.loadHosts()) ?? []
        if let rawHist = UserDefaults.standard.data(forKey: historyKey),
           let decoded = try? JSONDecoder().decode(CommandHistoryState.self, from: rawHist) {
            commandHistory = decoded
        }
        if let rawStrip = UserDefaults.standard.data(forKey: stripKey),
           let decoded = try? JSONDecoder().decode(QuickKeyStripConfig.self, from: rawStrip) {
            stripConfig = decoded
        }
        stateMachine.startNetworkMonitor()
    }

    nonisolated func sessionDidUpdate(_ snapshot: SessionSnapshot) {
        Task { @MainActor in
            self.snapshot = snapshot
        }
    }

    nonisolated func sessionDidPair(_ host: PairedHostRecord) {
        Task { @MainActor in
            if let next = try? self.hostStore.saveHost(host) {
                self.savedHosts = next
            }
        }
    }

    nonisolated func sessionDidReceiveFile(url: URL, filename: String, mimeType: String) {
        Task { @MainActor in
            self.previewedFile = PreviewedSharedFile(url: url, filename: filename, mimeType: mimeType)
        }
    }

    nonisolated func sessionDidClearSharedFiles() {
        Task { @MainActor in
            self.previewedFile = nil
        }
    }

    func requestOpenFile(_ path: String) {
        stateMachine.requestOpenFile(path: path)
    }

    func dismissFileTransferStatus() {
        stateMachine.dismissFileTransferStatus()
    }

    func pair(uri: String) {
        switch PairingUriValidator.parse(uri) {
        case .success(let parsed):
            pairingError = nil
            _ = stateMachine.startPairing(parsed: parsed)
        case .failure(let err):
            pairingError = err.description
        }
    }

    func connect(host: PairedHostRecord) {
        pairingError = nil
        stateMachine.connect(host: host)
    }

    func updateDirectEndpoint(hostId: String, endpoint: String) {
        do {
            savedHosts = try hostStore.updateDirectEndpoint(hostId: hostId, endpoint: endpoint)
        } catch {
            pairingError = "Invalid direct host:port endpoint"
        }
    }

    func forgetHost(_ hostId: String) {
        if let next = try? hostStore.removeHost(hostId: hostId) {
            savedHosts = next
        }
    }

    func disconnect() {
        stateMachine.disconnect()
    }

    func reconnect() {
        stateMachine.reconnect()
    }

    func selectPane(_ paneId: String) {
        stateMachine.selectPane(paneId)
    }

    func createTab() {
        stateMachine.requestCreateTab()
    }

    func splitPane(_ paneId: String) {
        stateMachine.requestSplitPane(targetPaneId: paneId)
    }

    func closeExitedPane(_ paneId: String) {
        stateMachine.requestCloseExitedPane(targetPaneId: paneId)
    }

    func takeControl() {
        stateMachine.takeControl()
    }

    func tapCtrl() {
        ctrlState = stateMachine.keyEncoder.tapCtrl()
    }

    func tapAlt() {
        altState = stateMachine.keyEncoder.tapAlt()
    }

    func sendAccessory(_ key: AccessoryKey) {
        let bytes = stateMachine.keyEncoder.encodeAccessory(key, appCursorKeys: snapshot.renderFrame.isAppCursorKeys)
        ctrlState = stateMachine.keyEncoder.ctrlState
        altState = stateMachine.keyEncoder.altState
        stateMachine.sendUserInput(bytes)
    }

    func sendQuickText(_ text: String) {
        let bytes = stateMachine.keyEncoder.encodeTextInput(text)
        ctrlState = stateMachine.keyEncoder.ctrlState
        altState = stateMachine.keyEncoder.altState
        stateMachine.sendUserInput(bytes)
    }

    func submitPrompt(_ text: String) {
        let bytes = stateMachine.keyEncoder.encodePromptComposerSubmit(text)
        stateMachine.sendUserInput(bytes)
        if recordHistory {
            recordCommand(text)
        }
    }

    func sendClipboardPaste(_ text: String, allowUnsafe: Bool = false) {
        _ = stateMachine.sendClipboardPaste(text, allowUnsafe: allowUnsafe)
    }

    func sendSnippet(_ item: QuickKeyItem) {
        let bytes = stateMachine.keyEncoder.encodePromptComposerSubmit(item.text, submitEnter: item.sendEnter)
        stateMachine.sendUserInput(bytes)
    }

    func recordCommand(_ command: String) {
        commandHistory = commandHistory.recording(command)
        persistHistory()
    }

    func deleteHistoryEntry(_ command: String) {
        commandHistory = commandHistory.removing(command)
        persistHistory()
    }

    func clearHistory() {
        commandHistory = commandHistory.cleared()
        persistHistory()
    }

    func pinHistoryAsSnippet(_ command: String) {
        stripConfig.addSnippet(label: CommandHistoryState.deriveSnippetLabel(command), text: command, sendEnter: false)
        persistStrip()
    }

    func addSnippet(label: String, text: String, sendEnter: Bool) {
        stripConfig.addSnippet(label: label, text: text, sendEnter: sendEnter)
        persistStrip()
    }

    func removeSnippet(id: String) {
        stripConfig.removeSnippet(id: id)
        persistStrip()
    }

    private func persistHistory() {
        if let encoded = try? JSONEncoder().encode(commandHistory) {
            UserDefaults.standard.set(encoded, forKey: historyKey)
        }
    }

    private func persistStrip() {
        if let encoded = try? JSONEncoder().encode(stripConfig) {
            UserDefaults.standard.set(encoded, forKey: stripKey)
        }
    }
}

@main
struct GhosttyUnionApp: App {
    @StateObject private var viewModel = SessionViewModel()

    var body: some Scene {
        WindowGroup {
            Group {
                switch viewModel.snapshot.status {
                case .disconnected, .authError:
                    HostSwitcherView(viewModel: viewModel, isSheet: false)
                default:
                    SessionView(viewModel: viewModel)
                }
            }
            .preferredColorScheme(.dark)
            .tint(.solarAccent)
        }
    }
}
