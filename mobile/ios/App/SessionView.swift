import SwiftUI
import GhosttyUnionCore
#if canImport(UIKit)
import UIKit
#endif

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
                                    return FileTransferErrorFormatter.message(for: err)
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
                SessionPromptBar(
                    viewModel: viewModel,
                    composerText: $composerText,
                    onOpenHistory: { showHistory = true }
                )
            } else {
                SessionRawBar(viewModel: viewModel)
            }

            SessionAccessoryBar(viewModel: viewModel)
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
