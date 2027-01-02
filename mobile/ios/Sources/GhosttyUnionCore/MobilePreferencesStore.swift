import Foundation

public final class MobilePreferencesStore {
    public static let commandHistoryKey = "ghostty_union_ios_command_history_v1"
    public static let stripConfigKey = "ghostty_union_ios_quick_strip_v1"
    public static let accessoryBarModeKey = "ghostty_union_ios_accessory_bar_mode_v1"
    public static let recordHistoryKey = "ghostty_union_ios_record_history_v1"
    public static let allowScreenshotsKey = "ghostty_union_ios_allow_screenshots_v1"
    public static let bufferedPromptModeKey = "ghostty_union_ios_buffered_prompt_mode_v1"

    private let store: KeyValueStoring
    private let encoder = JSONEncoder()
    private let decoder = JSONDecoder()

    public init(store: KeyValueStoring = UserDefaultsKeyValueStore()) {
        self.store = store
    }

    public func loadCommandHistory() -> CommandHistoryState {
        guard let raw = store.data(forKey: Self.commandHistoryKey),
              let decoded = try? decoder.decode(CommandHistoryState.self, from: raw) else {
            return CommandHistoryState()
        }
        return decoded
    }

    public func saveCommandHistory(_ state: CommandHistoryState) {
        if let encoded = try? encoder.encode(state) {
            store.set(encoded, forKey: Self.commandHistoryKey)
        }
    }

    public func loadStripConfig() -> QuickKeyStripConfig {
        guard let raw = store.data(forKey: Self.stripConfigKey),
              let decoded = try? decoder.decode(QuickKeyStripConfig.self, from: raw) else {
            return QuickKeyStripConfig()
        }
        return decoded
    }

    public func saveStripConfig(_ config: QuickKeyStripConfig) {
        if let encoded = try? encoder.encode(config) {
            store.set(encoded, forKey: Self.stripConfigKey)
        }
    }

    public func loadAccessoryBarMode() -> AccessoryBarMode {
        guard let raw = store.string(forKey: Self.accessoryBarModeKey),
              let mode = AccessoryBarMode(rawValue: raw) else {
            return .keys
        }
        return mode
    }

    public func saveAccessoryBarMode(_ mode: AccessoryBarMode) {
        store.set(mode.rawValue, forKey: Self.accessoryBarModeKey)
    }

    public func loadRecordHistory() -> Bool {
        if store.object(forKey: Self.recordHistoryKey) == nil {
            return true
        }
        return store.bool(forKey: Self.recordHistoryKey)
    }

    public func saveRecordHistory(_ enabled: Bool) {
        store.set(enabled, forKey: Self.recordHistoryKey)
    }

    public func loadAllowScreenshots() -> Bool {
        if store.object(forKey: Self.allowScreenshotsKey) == nil {
            return false
        }
        return store.bool(forKey: Self.allowScreenshotsKey)
    }

    public func saveAllowScreenshots(_ allowed: Bool) {
        store.set(allowed, forKey: Self.allowScreenshotsKey)
    }

    public func loadBufferedPromptMode() -> Bool {
        if store.object(forKey: Self.bufferedPromptModeKey) == nil {
            return true
        }
        return store.bool(forKey: Self.bufferedPromptModeKey)
    }

    public func saveBufferedPromptMode(_ enabled: Bool) {
        store.set(enabled, forKey: Self.bufferedPromptModeKey)
    }
}
