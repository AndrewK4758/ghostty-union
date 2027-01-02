import Foundation
import Security

public protocol KeychainBackend: AnyObject {
    func readData(account: String) throws -> Data?
    func writeData(_ data: Data, account: String) throws
    func deleteData(account: String) throws
}

public enum KeychainError: Error, Equatable, Sendable {
    case osStatus(Int32)
}

public final class AppleKeychainBackend: KeychainBackend {
    private let service: String

    public init(service: String = "io.github.andrewk4758.ghosttyunion.hosts") {
        self.service = service
    }

    public func readData(account: String) throws -> Data? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var result: AnyObject?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess else { throw KeychainError.osStatus(status) }
        return result as? Data
    }

    public func writeData(_ data: Data, account: String) throws {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        let attributes: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]
        let updateStatus = SecItemUpdate(query as CFDictionary, attributes as CFDictionary)
        if updateStatus == errSecItemNotFound {
            var addQuery = query
            attributes.forEach { addQuery[$0.key] = $0.value }
            let addStatus = SecItemAdd(addQuery as CFDictionary, nil)
            guard addStatus == errSecSuccess else { throw KeychainError.osStatus(addStatus) }
            return
        }
        guard updateStatus == errSecSuccess else { throw KeychainError.osStatus(updateStatus) }
    }

    public func deleteData(account: String) throws {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        let status = SecItemDelete(query as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else {
            throw KeychainError.osStatus(status)
        }
    }
}

public final class InMemoryKeychainBackend: KeychainBackend {
    private var storage: [String: Data] = [:]

    public init() {}

    public func readData(account: String) throws -> Data? { storage[account] }
    public func writeData(_ data: Data, account: String) throws { storage[account] = data }
    public func deleteData(account: String) throws { storage.removeValue(forKey: account) }
}

/// Multi-host Keychain store with automatic deduplication by hostId or static public key.
public final class KeychainHostStore: HostProfileStoring {
    private static let accountName = "paired_hosts_v1"
    private let backend: KeychainBackend
    private let encoder = JSONEncoder()
    private let decoder = JSONDecoder()

    public init(backend: KeychainBackend = AppleKeychainBackend()) {
        self.backend = backend
    }

    public func loadHosts() throws -> [PairedHostRecord] {
        guard let data = try backend.readData(account: Self.accountName) else { return [] }
        return try decoder.decode([PairedHostRecord].self, from: data)
    }

    @discardableResult
    public func saveHost(_ profile: PairedHostRecord) throws -> [PairedHostRecord] {
        var hosts = try loadHosts()
        let preservedDirect: String
        if profile.directEndpoint.isEmpty,
           let prior = hosts.first(where: { $0.hostId == profile.hostId || $0.hostStaticPubB64Url == profile.hostStaticPubB64Url }) {
            preservedDirect = prior.directEndpoint
        } else {
            preservedDirect = profile.directEndpoint
        }
        hosts.removeAll { $0.hostId == profile.hostId || $0.hostStaticPubB64Url == profile.hostStaticPubB64Url }
        var normalized = profile
        normalized.directEndpoint = preservedDirect
        hosts.insert(normalized, at: 0)
        try persist(hosts)
        return hosts
    }

    @discardableResult
    public func updateDirectEndpoint(hostId: String, endpoint: String) throws -> [PairedHostRecord] {
        let trimmed = endpoint.trimmingCharacters(in: .whitespacesAndNewlines)
        guard trimmed.isEmpty || PairingUriValidator.validateDirectEndpoint(trimmed) else {
            throw PairingUriError.invalidDirectEndpoint
        }
        var hosts = try loadHosts()
        guard let idx = hosts.firstIndex(where: { $0.hostId == hostId }) else { return hosts }
        hosts[idx].directEndpoint = trimmed
        try persist(hosts)
        return hosts
    }

    @discardableResult
    public func removeHost(hostId: String) throws -> [PairedHostRecord] {
        var hosts = try loadHosts()
        hosts.removeAll { $0.hostId == hostId }
        try persist(hosts)
        return hosts
    }

    private func persist(_ hosts: [PairedHostRecord]) throws {
        if hosts.isEmpty {
            try backend.deleteData(account: Self.accountName)
            return
        }
        let data = try encoder.encode(hosts)
        try backend.writeData(data, account: Self.accountName)
    }
}
