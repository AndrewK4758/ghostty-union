import SwiftUI
import GhosttyUnionCore

struct MobileSettingsView: View {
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
