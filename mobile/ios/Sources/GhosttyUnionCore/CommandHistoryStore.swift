import Foundation

public struct CommandHistoryEntry: Codable, Equatable, Identifiable, Sendable {
    public var id: String { command }
    public let command: String
    public let lastUsedUtcSec: Int64
    public let useCount: Int

    public init(command: String, lastUsedUtcSec: Int64, useCount: Int = 1) {
        self.command = command
        self.lastUsedUtcSec = lastUsedUtcSec
        self.useCount = max(1, useCount)
    }
}

/// Bounded LRU command history mirroring Android's CommandHistoryState (skips secrets).
public struct CommandHistoryState: Codable, Equatable, Sendable {
    public static let maxEntries = 100
    public static let maxCommandLength = 1024

    private static let secretSubstrings = [
        "password=", "passwd=", "token=", "secret=", "api_key=", "apikey=",
        "authorization: bearer", "ghp_", "gho_", "github_pat_", "sk-", "-----begin ",
    ]

    public let entries: [CommandHistoryEntry]

    public init(entries: [CommandHistoryEntry] = []) {
        self.entries = entries
    }

    public func recording(_ rawCommand: String, nowUtcSec: Int64 = Int64(Date().timeIntervalSince1970)) -> CommandHistoryState {
        let normalized = Self.normalize(rawCommand)
        guard normalized.count >= 2, !Self.containsSensitiveSecret(normalized) else { return self }

        if let idx = entries.firstIndex(where: { $0.command == normalized }) {
            let prev = entries[idx]
            let promoted = CommandHistoryEntry(
                command: normalized,
                lastUsedUtcSec: max(nowUtcSec, prev.lastUsedUtcSec),
                useCount: prev.useCount + 1
            )
            var next = [promoted]
            for (i, item) in entries.enumerated() where i != idx {
                next.append(item)
            }
            return CommandHistoryState(entries: next)
        }

        let added = CommandHistoryEntry(command: normalized, lastUsedUtcSec: nowUtcSec, useCount: 1)
        return CommandHistoryState(entries: Array(([added] + entries).prefix(Self.maxEntries)))
    }

    public func removing(_ command: String) -> CommandHistoryState {
        CommandHistoryState(entries: entries.filter { $0.command != command })
    }

    public func cleared() -> CommandHistoryState {
        CommandHistoryState(entries: [])
    }

    public func filter(query: String, limit: Int = 50) -> [CommandHistoryEntry] {
        guard limit > 0 else { return [] }
        let q = query.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if q.isEmpty { return Array(entries.prefix(limit)) }
        var prefixMatches: [CommandHistoryEntry] = []
        var subMatches: [CommandHistoryEntry] = []
        for entry in entries {
            let lower = entry.command.lowercased()
            if lower.hasPrefix(q) {
                prefixMatches.append(entry)
            } else if lower.contains(q) {
                subMatches.append(entry)
            }
        }
        return Array((prefixMatches + subMatches).prefix(limit))
    }

    public func inlineSuggestions(draft: String, limit: Int = 4) -> [CommandHistoryEntry] {
        let q = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        guard q.count >= 2, limit > 0 else { return [] }
        let qLower = q.lowercased()
        var prefixMatches: [CommandHistoryEntry] = []
        var subMatches: [CommandHistoryEntry] = []
        for entry in entries where entry.command != q {
            let lower = entry.command.lowercased()
            if lower.hasPrefix(qLower) {
                prefixMatches.append(entry)
            } else if lower.contains(qLower) {
                subMatches.append(entry)
            }
        }
        return Array((prefixMatches + subMatches).prefix(limit))
    }

    public static func normalize(_ raw: String) -> String {
        let replaced = raw
            .replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
        let filtered = replaced.unicodeScalars.filter { $0.value != 0 && $0.value != 0x1B }
        let trimmed = String(String.UnicodeScalarView(filtered)).trimmingCharacters(in: .whitespacesAndNewlines)
        return String(trimmed.prefix(maxCommandLength))
    }

    public static func containsSensitiveSecret(_ command: String) -> Bool {
        let lower = command.lowercased()
        if secretSubstrings.contains(where: { lower.contains($0) }) { return true }
        let pattern = #"(?i)\b(?:export\s+)?[A-Z0-9_]*(TOKEN|SECRET|KEY|PASSWORD)="#
        return command.range(of: pattern, options: .regularExpression) != nil
    }

    public static func deriveSnippetLabel(_ command: String) -> String {
        let firstLine = normalize(command)
            .split(separator: "\n", omittingEmptySubsequences: false)
            .first
            .map(String.init) ?? ""
        let collapsed = firstLine.split(whereSeparator: { $0.isWhitespace }).joined(separator: " ")
        if collapsed.isEmpty { return "cmd" }
        return collapsed.count <= 16 ? collapsed : String(collapsed.prefix(15)).trimmingCharacters(in: .whitespaces) + "…"
    }
}
