import SwiftUI
import GhosttyUnionCore
#if canImport(UIKit)
import UIKit
#endif
#if os(iOS) && canImport(QuickLook)
import QuickLook
#endif

private func formatFileTransferError(_ code: String) -> String {
    switch code {
    case "remote_file_open_disabled":
        return "Remote file open is disabled on desktop ([mobile].allow_remote_file_open)"
    case "file_denied_by_policy":
        return "Blocked by desktop secret-file policy"
    case "file_exceeds_16mib_limit":
        return "File exceeds 16 MiB transfer limit"
    case "file_not_found":
        return "File not found on desktop"
    case "not_a_regular_file":
        return "Path is not a regular file"
    case "symlink_rejected":
        return "Symlink rejected for safety"
    case "checksum_mismatch":
        return "File integrity check failed"
    default:
        return "File open failed: \(code)"
    }
}

struct SessionView: View {
    @ObservedObject var viewModel: SessionViewModel
    @State private var composerText = ""
    @State private var zoomScale: CGFloat = 1.0
    @State private var showHosts = false
    @State private var showWorkspace = false
    @State private var showHistory = false
    @State private var showSettings = false
    @State private var copiedToast = false
    @State private var pendingFileLink: String?

    private var activePane: PaneSummary? {
        viewModel.snapshot.panes.first { $0.paneId == viewModel.snapshot.activePaneId }
    }

    var body: some View {
        VStack(spacing: 0) {
            topBar

            ZStack {
                TerminalCanvasView(
                    frame: viewModel.snapshot.renderFrame,
                    zoomScale: $zoomScale,
                    onCopyAll: {
                        copyFrameText()
                    },
                    onDetectFileLink: { link in
                        pendingFileLink = link
                    }
                )
                VStack {
                    if let tx = viewModel.snapshot.fileTransferStatus {
                        HStack(spacing: 8) {
                            let label: String = {
                                if let err = tx.error {
                                    return formatFileTransferError(err)
                                }
                                if tx.totalBytes > 0 {
                                    return "Receiving \(tx.filename) (\(tx.receivedBytes / 1024)/\((tx.totalBytes + 1023) / 1024) KiB)"
                                }
                                return "Requesting \(tx.filename)..."
                            }()
                            Text(label)
                                .font(.caption2.weight(.medium))
                                .foregroundStyle(tx.error != nil ? Color.red.opacity(0.95) : Color.white)
                                .lineLimit(2)
                            Button("×") {
                                viewModel.dismissFileTransferStatus()
                            }
                            .font(.caption.weight(.bold))
                            .foregroundStyle(.secondary)
                        }
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6)
                        .background(tx.error != nil ? Color.red.opacity(0.24) : Color.bgSurface.opacity(0.94))
                        .clipShape(Capsule())
                        .padding(.top, 8)
                    }
                    HStack {
                        Spacer()
                        if abs(zoomScale - 1.0) > 0.02 {
                            Button("\(Int((zoomScale * 100).rounded()))% ↺") {
                                zoomScale = 1.0
                            }
                            .font(.caption2.weight(.semibold))
                            .padding(.horizontal, 10)
                            .padding(.vertical, 5)
                            .background(Color.bgSurface.opacity(0.92))
                            .foregroundStyle(Color.solarAccent)
                            .clipShape(Capsule())
                        }
                        if copiedToast {
                            Text("Copied")
                                .font(.caption2.weight(.semibold))
                                .padding(.horizontal, 10)
                                .padding(.vertical, 5)
                                .background(Color.green.opacity(0.25))
                                .foregroundStyle(.white)
                                .clipShape(Capsule())
                        }
                    }
                    .padding(.horizontal, 10)
                    .padding(.top, 4)

                    Spacer()

                    if let detected = pendingFileLink, viewModel.snapshot.status == .connected {
                        HStack(spacing: 8) {
                            Text("Open \(TerminalFileLinkDetector.displayBasename(detected)) on phone")
                                .font(.caption2.weight(.medium))
                                .foregroundStyle(.white)
                                .lineLimit(1)
                            Button("Open") {
                                viewModel.requestOpenFile(detected)
                                pendingFileLink = nil
                            }
                            .font(.caption2.weight(.semibold))
                            .padding(.horizontal, 10)
                            .padding(.vertical, 4)
                            .background(Color.solarAccent)
                            .foregroundStyle(.black)
                            .clipShape(Capsule())
                            Button("×") {
                                pendingFileLink = nil
                            }
                            .font(.caption.weight(.bold))
                            .foregroundStyle(.secondary)
                        }
                        .padding(.horizontal, 12)
                        .padding(.vertical, 6)
                        .background(Color.bgSurface.opacity(0.95))
                        .overlay(Capsule().stroke(Color.solarAccent, lineWidth: 1))
                        .clipShape(Capsule())
                        .padding(.bottom, 10)
                    }
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)

            if viewModel.bufferedPromptMode {
                let suggestions = viewModel.commandHistory.inlineSuggestions(draft: composerText)
                if !suggestions.isEmpty {
                    ScrollView(.horizontal, showsIndicators: false) {
                        HStack(spacing: 6) {
                            ForEach(suggestions) { entry in
                                Button {
                                    composerText = entry.command
                                } label: {
                                    Text(entry.command.replacingOccurrences(of: "\n", with: "↵"))
                                        .font(.system(.caption2, design: .monospaced))
                                        .lineLimit(1)
                                        .padding(.horizontal, 10)
                                        .padding(.vertical, 5)
                                        .background(Color.bgSurface)
                                        .foregroundStyle(.white)
                                        .clipShape(RoundedRectangle(cornerRadius: 8))
                                }
                            }
                        }
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                    }
                    .background(Color.bgDeep)
                }
                promptBar
            } else {
                rawBar
            }

            accessoryBar
        }
        .background(Color.bgDeep)
        .sheet(isPresented: $showHosts) {
            HostSwitcherView(viewModel: viewModel, isSheet: true)
        }
        .sheet(isPresented: $showWorkspace) {
            WorkspaceSheetView(viewModel: viewModel)
        }
        .sheet(isPresented: $showHistory) {
            CommandHistorySheetView(viewModel: viewModel) { selected in
                composerText = selected
                viewModel.bufferedPromptMode = true
            }
        }
        .sheet(isPresented: $showSettings) {
            MobileSettingsView(viewModel: viewModel)
        }
        .sheet(item: $viewModel.previewedFile) { item in
            #if os(iOS) && canImport(QuickLook)
            QuickLookPreviewView(url: item.url)
                .ignoresSafeArea()
            #else
            NavigationStack {
                Text(item.filename)
                    .padding()
                    .navigationTitle("Preview")
            }
            #endif
        }
        .onChange(of: viewModel.snapshot.activePaneId) { _, _ in
            pendingFileLink = nil
        }
        .onChange(of: viewModel.snapshot.status) { _, nextStatus in
            if nextStatus != .connected {
                pendingFileLink = nil
            }
        }
    }

    private var topBar: some View {
        HStack(spacing: 8) {
            Text(statusLabel)
                .font(.caption2.weight(.semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color.bgSurface)
                .foregroundStyle(.white)
                .clipShape(Capsule())

            Button {
                showWorkspace = true
            } label: {
                Text(activePane?.tabTitle ?? "Panes")
                    .font(.caption.weight(.medium))
                    .lineLimit(1)
                    .padding(.horizontal, 8)
                    .padding(.vertical, 4)
                    .background(Color.bgSurface)
                    .clipShape(Capsule())
            }

            if activePane?.leaseHolder == .desktop {
                Button("Take Control") {
                    viewModel.takeControl()
                }
                .font(.caption2.weight(.semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(Color.solarAccent.opacity(0.2))
                .foregroundStyle(Color.solarAccent)
                .clipShape(Capsule())
            }

            Spacer()

            Button {
                showSettings = true
            } label: {
                Image(systemName: "gearshape")
                    .foregroundStyle(.secondary)
            }

            Button {
                showHosts = true
            } label: {
                let tag = viewModel.snapshot.activeTransportMode == .direct ? " · D" :
                          (viewModel.snapshot.activeTransportMode == .relay ? " · R" : "")
                Text("\(viewModel.snapshot.hostName.isEmpty ? "Hosts" : viewModel.snapshot.hostName)\(tag) ▾")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 8)
        .background(Color.bgSurface)
    }

    private var statusLabel: String {
        switch viewModel.snapshot.status {
        case .connected: return "Live"
        case .roaming: return "Roaming"
        case .connecting, .reconnecting: return "Connecting"
        case .pairing: return "Pairing"
        case .pausedScreenOff: return "Paused"
        case .roleReplaced: return "Replaced"
        case .authError: return "Re-pair"
        case .disconnected: return "Offline"
        }
    }

    private var promptBar: some View {
        HStack(spacing: 6) {
            Button("Prompt") { viewModel.bufferedPromptMode = false }
                .font(.caption2.weight(.semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 8)
                .background(Color.blue.opacity(0.25))
                .foregroundStyle(.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            Button {
                showHistory = true
            } label: {
                Image(systemName: "clock.arrow.circlepath")
                    .padding(8)
                    .background(Color.bgSurface)
                    .foregroundStyle(viewModel.commandHistory.entries.isEmpty ? Color.secondary : Color.solarAccent)
                    .clipShape(RoundedRectangle(cornerRadius: 8))
            }

            TextField("Prompt (autocomplete, tap Send)...", text: $composerText, axis: .vertical)
                .lineLimit(1...4)
                .textInputAutocapitalization(.never)
                .font(.system(.subheadline, design: .monospaced))
                .padding(8)
                .background(Color.bgSurface)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            Button {
                guard !composerText.isEmpty else { return }
                viewModel.submitPrompt(composerText)
                composerText = ""
            } label: {
                Image(systemName: "paperplane.fill")
                    .padding(10)
                    .background(composerText.isEmpty ? Color.bgSurface : Color.solarAccent)
                    .foregroundStyle(composerText.isEmpty ? Color.secondary : Color.black)
                    .clipShape(RoundedRectangle(cornerRadius: 8))
            }
            .disabled(composerText.isEmpty)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
        .background(Color.bgDeep)
    }

    private var rawBar: some View {
        HStack(spacing: 6) {
            Button("Raw") { viewModel.bufferedPromptMode = true }
                .font(.caption2.weight(.semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 8)
                .background(Color.bgSurface)
                .foregroundStyle(.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            Text("Tap quick keys or switch to Prompt mode for full autocomplete.")
                .font(.caption)
                .foregroundStyle(.secondary)
            Spacer()
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
        .background(Color.bgDeep)
    }

    private var accessoryBar: some View {
        let isArrows = viewModel.accessoryBarMode == .arrows
        let arrowIds: Set<String> = ["left", "down", "up", "right"]
        let keyItems = viewModel.stripConfig.items.filter { !arrowIds.contains($0.id) }
        return HStack(spacing: 5) {
            Menu {
                Button {
                    viewModel.accessoryBarMode = .keys
                } label: {
                    Label("Quick Keys (Esc, Tab, Ctrl...)", systemImage: !isArrows ? "checkmark" : "")
                }
                Button {
                    viewModel.accessoryBarMode = .arrows
                } label: {
                    Label("Arrows (← ↑ ↓ →)", systemImage: isArrows ? "checkmark" : "")
                }
            } label: {
                HStack(spacing: 3) {
                    Text(isArrows ? "Arrows" : "Keys")
                        .font(.caption2.weight(.semibold))
                    Image(systemName: "chevron.down")
                        .font(.system(size: 9, weight: .semibold))
                }
                .padding(.horizontal, 8)
                .padding(.vertical, 9)
                .background(isArrows ? Color.solarAccent.opacity(0.2) : Color.borderSubtle.opacity(0.55))
                .foregroundStyle(isArrows ? Color.solarAccent : Color.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))
            }

            Divider()
                .frame(height: 24)
                .background(Color.borderSubtle)

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 5) {
                    if isArrows {
                        arrowButton("←", key: .arrowLeft)
                        arrowButton("↑", key: .arrowUp)
                        arrowButton("↓", key: .arrowDown)
                        arrowButton("→", key: .arrowRight)
                        accessoryKeyButton("Enter", key: .enter)
                        accessoryKeyButton("Esc", key: .esc)
                        accessoryKeyButton("PgUp", key: .pageUp)
                        accessoryKeyButton("PgDn", key: .pageDown)
                    } else {
                        ForEach(keyItems) { item in
                            Button {
                                handleStripItem(item)
                            } label: {
                                Text(itemLabel(item))
                                    .font(.system(.caption, design: .monospaced))
                                    .padding(.horizontal, 10)
                                    .padding(.vertical, 8)
                                    .background(itemBg(item))
                                    .foregroundStyle(Color.white)
                                    .clipShape(RoundedRectangle(cornerRadius: 8))
                            }
                        }
                    }
                }
            }
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 6)
        .background(Color.bgSurface)
    }

    private func accessoryKeyButton(_ label: String, key: AccessoryKey) -> some View {
        Button {
            viewModel.sendAccessory(key)
        } label: {
            Text(label)
                .font(.system(.caption, design: .monospaced))
                .padding(.horizontal, 10)
                .padding(.vertical, 8)
                .background(Color.borderSubtle.opacity(0.55))
                .foregroundStyle(Color.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))
        }
    }

    private func arrowButton(_ label: String, key: AccessoryKey) -> some View {
        Button {
            viewModel.sendAccessory(key)
        } label: {
            Text(label)
                .font(.system(.subheadline, design: .monospaced))
                .frame(width: 42, height: 34)
                .background(Color.borderSubtle.opacity(0.6))
                .foregroundStyle(Color.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))
        }
    }

    private func itemLabel(_ item: QuickKeyItem) -> String {
        if item.id == "ctrl" { return viewModel.ctrlState == .locked ? "CTRL*" : "Ctrl" }
        if item.id == "alt" { return viewModel.altState == .locked ? "ALT*" : "Alt" }
        return item.label
    }

    private func itemBg(_ item: QuickKeyItem) -> Color {
        if item.id == "ctrl" && viewModel.ctrlState != .off { return viewModel.ctrlState == .locked ? .red : .orange }
        if item.id == "alt" && viewModel.altState != .off { return viewModel.altState == .locked ? .red : .orange }
        return item.kind == .snippet ? Color.blue.opacity(0.35) : Color.borderSubtle.opacity(0.55)
    }

    private func handleStripItem(_ item: QuickKeyItem) {
        if item.kind == .snippet {
            viewModel.sendSnippet(item)
            return
        }
        switch item.id {
        case "esc": viewModel.sendAccessory(.esc)
        case "tab": viewModel.sendAccessory(.tab)
        case "ctrl": viewModel.tapCtrl()
        case "alt": viewModel.tapAlt()
        case "backspace": viewModel.sendAccessory(.backspace)
        case "enter": viewModel.sendAccessory(.enter)
        case "pgup": viewModel.sendAccessory(.pageUp)
        case "pgdn": viewModel.sendAccessory(.pageDown)
        case "paste":
            #if canImport(UIKit)
            if let clip = UIPasteboard.general.string, !clip.isEmpty {
                viewModel.sendClipboardPaste(clip, allowUnsafe: false)
            }
            #endif
        default: break
        }
    }

    private func copyFrameText() {
        #if canImport(UIKit)
        var byRow: [UInt16: [RenderCell]] = [:]
        for cell in viewModel.snapshot.renderFrame.cells {
            byRow[cell.row, default: []].append(cell)
        }
        let text = byRow.keys.sorted().map { row in
            (byRow[row] ?? []).sorted(by: { $0.col < $1.col }).map(\.text).joined()
        }.joined(separator: "\n")
        UIPasteboard.general.string = text
        copiedToast = true
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) { copiedToast = false }
        #endif
    }
}

private struct TerminalCanvasView: View {
    let frame: RenderFrame
    @Binding var zoomScale: CGFloat
    let onCopyAll: () -> Void
    let onDetectFileLink: (String?) -> Void
    @State private var baseZoom: CGFloat = 1.0

    var body: some View {
        GeometryReader { geo in
            let cols = max(1, CGFloat(frame.cols))
            let rows = max(1, CGFloat(frame.rows))
            let cellW = max(5, (geo.size.width / cols) * zoomScale)
            let cellH = max(10, min(geo.size.height / rows, cellW * 2.0))
            let font = Font.system(size: cellW * 1.45, design: .monospaced)

            Canvas { context, size in
                context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color(argb: frame.defaultBgArgb)))

                for cell in frame.cells {
                    let x = CGFloat(cell.col) * cellW
                    let y = CGFloat(cell.row) * cellH
                    if cell.bgArgb != frame.defaultBgArgb {
                        let rect = CGRect(x: x, y: y, width: cellW * CGFloat(cell.spanCols), height: cellH)
                        context.fill(Path(rect), with: .color(Color(argb: cell.bgArgb)))
                    }
                    if !cell.text.isEmpty {
                        let text = Text(cell.text).font(font).foregroundColor(Color(argb: cell.fgArgb))
                        context.draw(text, at: CGPoint(x: x, y: y), anchor: .topLeading)
                    }
                }

                if frame.cursorVisible {
                    let cx = CGFloat(frame.cursorX) * cellW
                    let cy = CGFloat(frame.cursorY) * cellH
                    let rect = CGRect(x: cx, y: cy, width: cellW, height: cellH)
                    context.fill(Path(rect), with: .color(Color(argb: frame.cursorArgb).opacity(0.65)))
                }
            }
            .gesture(
                SpatialTapGesture()
                    .onEnded { value in
                        let col = min(max(0, Int(value.location.x / cellW)), max(0, Int(frame.cols) - 1))
                        let row = min(max(0, Int(value.location.y / cellH)), max(0, Int(frame.rows) - 1))
                        onDetectFileLink(TerminalFileLinkDetector.extractFilePathAt(frame: frame, col: col, row: row))
                    }
            )
            .gesture(
                MagnificationGesture()
                    .onChanged { value in zoomScale = min(max(baseZoom * value, 0.7), 3.0) }
                    .onEnded { _ in baseZoom = zoomScale }
            )
            .onLongPressGesture(perform: onCopyAll)
        }
    }
}

#if os(iOS) && canImport(QuickLook)
private struct QuickLookPreviewView: UIViewControllerRepresentable {
    let url: URL

    func makeCoordinator() -> Coordinator {
        Coordinator(url: url)
    }

    func makeUIViewController(context: Context) -> QLPreviewController {
        let controller = QLPreviewController()
        controller.dataSource = context.coordinator
        return controller
    }

    func updateUIViewController(_ uiViewController: QLPreviewController, context: Context) {
        context.coordinator.url = url
        uiViewController.reloadData()
    }

    final class Coordinator: NSObject, QLPreviewControllerDataSource {
        var url: URL

        init(url: URL) {
            self.url = url
        }

        func numberOfPreviewItems(in controller: QLPreviewController) -> Int {
            1
        }

        func previewController(_ controller: QLPreviewController, previewItemAt index: Int) -> QLPreviewItem {
            url as NSURL
        }
    }
}
#endif

private struct WorkspaceSheetView: View {
    @ObservedObject var viewModel: SessionViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                let tabs = WorkspaceTab.group(panes: viewModel.snapshot.panes)
                ForEach(tabs) { tab in
                    Section(tab.tabTitle) {
                        ForEach(tab.panes) { pane in
                            HStack {
                                VStack(alignment: .leading) {
                                    Text(pane.title.isEmpty ? pane.foregroundProcess : pane.title)
                                        .font(.subheadline.weight(.medium))
                                    if !pane.foregroundProcess.isEmpty {
                                        Text(pane.foregroundProcess)
                                            .font(.caption2)
                                            .foregroundStyle(.secondary)
                                    }
                                }
                                Spacer()
                                if pane.alive {
                                    Button("Split") { viewModel.splitPane(pane.paneId) }
                                        .controlSize(.mini)
                                } else {
                                    Button("Clean") { viewModel.closeExitedPane(pane.paneId) }
                                        .controlSize(.mini)
                                        .tint(.red)
                                }
                                Button("Open") {
                                    viewModel.selectPane(pane.paneId)
                                    dismiss()
                                }
                                .buttonStyle(.borderedProminent)
                                .tint(.solarAccent)
                                .foregroundStyle(.black)
                                .controlSize(.mini)
                            }
                        }
                    }
                }
            }
            .navigationTitle("Workspace")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button("+ Tab") { viewModel.createTab() }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}

private struct CommandHistorySheetView: View {
    @ObservedObject var viewModel: SessionViewModel
    let onSelectToEdit: (String) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""

    var body: some View {
        NavigationStack {
            List {
                let filtered = viewModel.commandHistory.filter(query: query, limit: 100)
                if filtered.isEmpty {
                    Text(viewModel.recordHistory ? "No saved commands yet." : "History recording is paused in Settings.")
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(filtered) { entry in
                        HStack {
                            Button {
                                onSelectToEdit(entry.command)
                                dismiss()
                            } label: {
                                VStack(alignment: .leading) {
                                    Text(entry.command.replacingOccurrences(of: "\n", with: "↵"))
                                        .font(.system(.caption, design: .monospaced))
                                        .foregroundStyle(.white)
                                        .lineLimit(2)
                                    if entry.useCount > 1 {
                                        Text("Used \(entry.useCount)x")
                                            .font(.caption2)
                                            .foregroundStyle(.secondary)
                                    }
                                }
                            }
                            Spacer()
                            Button {
                                viewModel.submitPrompt(entry.command)
                                dismiss()
                            } label: {
                                Image(systemName: "play.fill").foregroundStyle(Color.solarAccent)
                            }
                            Button {
                                viewModel.pinHistoryAsSnippet(entry.command)
                            } label: {
                                Image(systemName: "plus.circle").foregroundStyle(.blue)
                            }
                            Button {
                                viewModel.deleteHistoryEntry(entry.command)
                            } label: {
                                Image(systemName: "xmark").foregroundStyle(.secondary)
                            }
                        }
                    }
                }
            }
            .searchable(text: $query, prompt: "Filter commands...")
            .navigationTitle("History (\(viewModel.commandHistory.entries.count))")
            .toolbar {
                if !viewModel.commandHistory.entries.isEmpty {
                    ToolbarItem(placement: .topBarLeading) {
                        Button("Clear", role: .destructive) { viewModel.clearHistory() }
                    }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}

private struct MobileSettingsView: View {
    @ObservedObject var viewModel: SessionViewModel
    @Environment(\.dismiss) private var dismiss
    @State private var snippetLabel = ""
    @State private var snippetText = ""
    @State private var sendEnter = false

    var body: some View {
        NavigationStack {
            Form {
                Section("Terminal & Input") {
                    Picker("Accessory bar", selection: $viewModel.accessoryBarMode) {
                        Text("Quick Keys").tag(AccessoryBarMode.keys)
                        Text("Arrows").tag(AccessoryBarMode.arrows)
                    }
                    Toggle("Save command history", isOn: $viewModel.recordHistory)
                    if !viewModel.commandHistory.entries.isEmpty {
                        Button("Clear command history (\(viewModel.commandHistory.entries.count))", role: .destructive) {
                            viewModel.clearHistory()
                        }
                    }
                }

                Section("Privacy") {
                    Toggle("Allow screenshots", isOn: $viewModel.allowScreenshots)
                }

                Section("Quick-Key Snippets") {
                    ForEach(viewModel.stripConfig.items.filter { $0.kind == .snippet }) { snip in
                        HStack {
                            Text("\(snip.label): \(snip.text)")
                                .font(.caption)
                            Spacer()
                            Button("Remove", role: .destructive) {
                                viewModel.removeSnippet(id: snip.id)
                            }
                            .controlSize(.mini)
                        }
                    }
                    TextField("Snippet label", text: $snippetLabel)
                    TextField("Snippet text", text: $snippetText)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                    Toggle("Send Enter", isOn: $sendEnter)
                    Button("Add Snippet") {
                        viewModel.addSnippet(label: snippetLabel, text: snippetText, sendEnter: sendEnter)
                        snippetLabel = ""
                        snippetText = ""
                        sendEnter = false
                    }
                    .disabled(snippetLabel.isEmpty || snippetText.isEmpty)
                }
            }
            .navigationTitle("Settings")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done") { dismiss() }
                }
            }
        }
    }
}
