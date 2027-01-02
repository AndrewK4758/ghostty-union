import Foundation
import GhosttyUnionCore

struct PreviewedSharedFile: Identifiable, Equatable {
    let id = UUID()
    let url: URL
    let filename: String
    let mimeType: String
}

@MainActor
final class SessionViewModel: ObservableObject, SessionStateDelegate {
    @Published var snapshot = SessionSnapshot()
    @Published var savedHosts: [PairedHostRecord] = []
    @Published var commandHistory = CommandHistoryState()
    @Published var stripConfig = QuickKeyStripConfig()
    @Published var ctrlState: StickyModifierState = .off
    @Published var altState: StickyModifierState = .off
    @Published var bufferedPromptMode: Bool {
        didSet { preferences.saveBufferedPromptMode(bufferedPromptMode) }
    }
    @Published var accessoryBarMode: AccessoryBarMode {
        didSet { preferences.saveAccessoryBarMode(accessoryBarMode) }
    }
    @Published var recordHistory: Bool {
        didSet { preferences.saveRecordHistory(recordHistory) }
    }
    @Published var allowScreenshots: Bool {
        didSet { preferences.saveAllowScreenshots(allowScreenshots) }
    }
    @Published var pairingError: String?
    @Published var previewedFile: PreviewedSharedFile?

    private let hostStore: HostProfileStoring
    private let preferences: MobilePreferencesStore
    private let stateMachineFactory: (@escaping (ActiveTransportMode) -> Void) -> SessionStateMachine
    private lazy var stateMachine: SessionStateMachine = {
        let sm = stateMachineFactory { [weak self] mode in
            Task { @MainActor in
                self?.stateMachine.onTransportModeSelected(mode)
            }
        }
        sm.delegate = self
        return sm
    }()

    init(
        hostStore: HostProfileStoring,
        preferences: MobilePreferencesStore,
        stateMachineFactory: @escaping (@escaping (ActiveTransportMode) -> Void) -> SessionStateMachine
    ) {
        self.hostStore = hostStore
        self.preferences = preferences
        self.stateMachineFactory = stateMachineFactory
        self.bufferedPromptMode = preferences.loadBufferedPromptMode()
        self.accessoryBarMode = preferences.loadAccessoryBarMode()
        self.recordHistory = preferences.loadRecordHistory()
        self.allowScreenshots = preferences.loadAllowScreenshots()
        self.savedHosts = (try? hostStore.loadHosts()) ?? []
        self.commandHistory = preferences.loadCommandHistory()
        self.stripConfig = preferences.loadStripConfig()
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
        _ = stateMachine.requestOpenFile(path: path)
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
        preferences.saveCommandHistory(commandHistory)
    }

    func deleteHistoryEntry(_ command: String) {
        commandHistory = commandHistory.removing(command)
        preferences.saveCommandHistory(commandHistory)
    }

    func clearHistory() {
        commandHistory = commandHistory.cleared()
        preferences.saveCommandHistory(commandHistory)
    }

    func pinHistoryAsSnippet(_ command: String) {
        stripConfig.addSnippet(label: CommandHistoryState.deriveSnippetLabel(command), text: command, sendEnter: false)
        preferences.saveStripConfig(stripConfig)
    }

    func addSnippet(label: String, text: String, sendEnter: Bool) {
        stripConfig.addSnippet(label: label, text: text, sendEnter: sendEnter)
        preferences.saveStripConfig(stripConfig)
    }

    func removeSnippet(id: String) {
        stripConfig.removeSnippet(id: id)
        preferences.saveStripConfig(stripConfig)
    }
}
