import SwiftUI
import GhosttyUnionCore

struct WorkspaceSheetView: View {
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
