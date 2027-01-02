import SwiftUI
import GhosttyUnionCore
#if canImport(UIKit)
import UIKit
#endif

struct SessionPromptBar: View {
    @ObservedObject var viewModel: SessionViewModel
    @Binding var composerText: String
    let onOpenHistory: () -> Void

    var body: some View {
        HStack(spacing: 6) {
            Button("Prompt") { viewModel.bufferedPromptMode = false }
                .font(.caption2.weight(.semibold))
                .padding(.horizontal, 8)
                .padding(.vertical, 8)
                .background(Color.blue.opacity(0.25))
                .foregroundStyle(.white)
                .clipShape(RoundedRectangle(cornerRadius: 8))

            Button(action: onOpenHistory) {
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
}

struct SessionRawBar: View {
    @ObservedObject var viewModel: SessionViewModel

    var body: some View {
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
}

struct SessionAccessoryBar: View {
    @ObservedObject var viewModel: SessionViewModel

    var body: some View {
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
}
