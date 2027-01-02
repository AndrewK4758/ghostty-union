import SwiftUI
import GhosttyUnionCore

struct CommandHistorySheetView: View {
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
