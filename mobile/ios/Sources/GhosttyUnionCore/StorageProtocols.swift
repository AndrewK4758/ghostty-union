import Foundation

public protocol HostProfileStoring: AnyObject {
    func loadHosts() throws -> [PairedHostRecord]
    @discardableResult
    func saveHost(_ profile: PairedHostRecord) throws -> [PairedHostRecord]
    @discardableResult
    func updateDirectEndpoint(hostId: String, endpoint: String) throws -> [PairedHostRecord]
    @discardableResult
    func removeHost(hostId: String) throws -> [PairedHostRecord]
}

public protocol KeyValueStoring: AnyObject {
    func data(forKey defaultName: String) -> Data?
    func set(_ data: Data?, forKey defaultName: String)
    func bool(forKey defaultName: String) -> Bool
    func set(_ value: Bool, forKey defaultName: String)
    func object(forKey defaultName: String) -> Any?
    func string(forKey defaultName: String) -> String?
    func set(_ value: String?, forKey defaultName: String)
}

public final class UserDefaultsKeyValueStore: KeyValueStoring {
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func data(forKey defaultName: String) -> Data? {
        defaults.data(forKey: defaultName)
    }

    public func set(_ data: Data?, forKey defaultName: String) {
        defaults.set(data, forKey: defaultName)
    }

    public func bool(forKey defaultName: String) -> Bool {
        defaults.bool(forKey: defaultName)
    }

    public func set(_ value: Bool, forKey defaultName: String) {
        defaults.set(value, forKey: defaultName)
    }

    public func object(forKey defaultName: String) -> Any? {
        defaults.object(forKey: defaultName)
    }

    public func string(forKey defaultName: String) -> String? {
        defaults.string(forKey: defaultName)
    }

    public func set(_ value: String?, forKey defaultName: String) {
        defaults.set(value, forKey: defaultName)
    }
}

public final class InMemoryKeyValueStore: KeyValueStoring {
    private let lock = NSLock()
    private var storage: [String: Any] = [:]

    public init() {}

    public func data(forKey defaultName: String) -> Data? {
        lock.lock()
        defer { lock.unlock() }
        return storage[defaultName] as? Data
    }

    public func set(_ data: Data?, forKey defaultName: String) {
        lock.lock()
        defer { lock.unlock() }
        if let data {
            storage[defaultName] = data
        } else {
            storage.removeValue(forKey: defaultName)
        }
    }

    public func bool(forKey defaultName: String) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return (storage[defaultName] as? Bool) ?? false
    }

    public func set(_ value: Bool, forKey defaultName: String) {
        lock.lock()
        defer { lock.unlock() }
        storage[defaultName] = value
    }

    public func object(forKey defaultName: String) -> Any? {
        lock.lock()
        defer { lock.unlock() }
        return storage[defaultName]
    }

    public func string(forKey defaultName: String) -> String? {
        lock.lock()
        defer { lock.unlock() }
        return storage[defaultName] as? String
    }

    public func set(_ value: String?, forKey defaultName: String) {
        lock.lock()
        defer { lock.unlock() }
        if let value {
            storage[defaultName] = value
        } else {
            storage.removeValue(forKey: defaultName)
        }
    }
}

public enum AccessoryBarMode: String, Codable, Equatable, Sendable {
    case keys
    case arrows
}

public enum FileTransferErrorFormatter {
    public static func message(for code: String) -> String {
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
}
