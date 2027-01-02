import Foundation

public struct ParsedPairingUri: Equatable, CustomStringConvertible, Sendable {
    public let relayUrl: String
    public let admitHex64: String
    public let hostStaticPubB64Url: String
    public let roomSecretB64Url: String
    public let hostName: String
    public let directEndpoint: String

    public init(
        relayUrl: String,
        admitHex64: String,
        hostStaticPubB64Url: String,
        roomSecretB64Url: String,
        hostName: String,
        directEndpoint: String = ""
    ) {
        self.relayUrl = relayUrl
        self.admitHex64 = admitHex64
        self.hostStaticPubB64Url = hostStaticPubB64Url
        self.roomSecretB64Url = roomSecretB64Url
        self.hostName = hostName
        self.directEndpoint = directEndpoint
    }

    public var description: String {
        "ParsedPairingUri(relayUrl=\(relayUrl), hostName=\(hostName), directEndpoint=\(directEndpoint), secrets=<redacted>)"
    }
}

public enum PairingUriError: Error, Equatable, CustomStringConvertible, Sendable {
    case emptyOrTooLong
    case invalidSchemeOrHost
    case invalidVersion
    case duplicateOrMissingParam(String)
    case invalidRelayUrl
    case invalidKeyOrSecret(String)
    case invalidHostName
    case invalidDirectEndpoint

    public var description: String {
        switch self {
        case .emptyOrTooLong: return "Pairing URI is empty or too long"
        case .invalidSchemeOrHost: return "Expected ghostty-union://pair URI"
        case .invalidVersion: return "Unsupported pairing URI version"
        case .duplicateOrMissingParam(let k): return "Missing or duplicate parameter: \(k)"
        case .invalidRelayUrl: return "Relay URL must use wss://"
        case .invalidKeyOrSecret(let k): return "Invalid base64url key/secret: \(k)"
        case .invalidHostName: return "Invalid host name"
        case .invalidDirectEndpoint: return "Invalid direct host:port endpoint"
        }
    }
}

public enum PairingUriValidator {
    public static let pairingUriPrefix = "ghostty-union://pair/v1?"
    public static let maxUriLength = 4096
    public static let maxRelayUrlBytes = 2048
    public static let maxDirectEndpointBytes = 256

    public static func validateDirectEndpoint(_ raw: String) -> Bool {
        let ep = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !ep.isEmpty, ep.utf8.count <= maxDirectEndpointBytes else { return false }
        for scalar in ep.unicodeScalars {
            let v = scalar.value
            if v <= 0x20 || v >= 0x7F { return false }
            if ["/", "?", "#", "@", "\\", "\"", "<", ">"].contains(String(scalar)) {
                return false
            }
        }
        let host: Substring
        let portSub: Substring
        if ep.hasPrefix("[") {
            guard let closeIdx = ep.firstIndex(of: "]") else { return false }
            let afterClose = ep.index(after: closeIdx)
            guard afterClose < ep.endIndex, ep[afterClose] == ":" else { return false }
            host = ep[ep.index(after: ep.startIndex)..<closeIdx]
            portSub = ep[ep.index(after: afterClose)...]
            guard !host.isEmpty else { return false }
        } else {
            guard let colonIdx = ep.lastIndex(of: ":") else { return false }
            host = ep[..<colonIdx]
            portSub = ep[ep.index(after: colonIdx)...]
            guard !host.isEmpty, !host.contains(":"), !host.contains("["), !host.contains("]") else {
                return false
            }
        }
        guard !portSub.isEmpty, portSub.count <= 5, portSub.allSatisfy({ $0.isASCII && $0.isNumber }),
              let port = Int(portSub), port >= 1, port <= 65535 else {
            return false
        }
        return true
    }

    public static func validateRelayUrl(_ raw: String, allowLoopbackWs: Bool = false) -> Bool {
        guard !raw.isEmpty, raw.utf8.count <= maxRelayUrlBytes else { return false }
        for scalar in raw.unicodeScalars {
            let v = scalar.value
            if v <= 0x20 || v >= 0x7F { return false }
            if v == 0x5C || v == 0x22 || v == 0x3C || v == 0x3E { return false } // \ " < >
        }
        if raw.contains("?") || raw.contains("#") || raw.contains("@") { return false }
        let isWss = raw.hasPrefix("wss://")
        let isWs = raw.hasPrefix("ws://")
        guard isWss || isWs else { return false }

        let rest = raw.dropFirst(isWss ? 6 : 5)
        let authority = rest.split(separator: "/", maxSplits: 1, omittingEmptySubsequences: false).first ?? ""
        guard !authority.isEmpty, !authority.contains("@") else { return false }
        let host: Substring
        if authority.hasPrefix("[") {
            guard let closeIdx = authority.firstIndex(of: "]") else { return false }
            let afterClose = authority.index(after: closeIdx)
            if afterClose < authority.endIndex {
                guard authority[afterClose] == ":" else { return false }
                let portSub = authority[authority.index(after: afterClose)...]
                guard isValidPort(portSub) else { return false }
            }
            host = authority[...closeIdx]
        } else if let colonIdx = authority.lastIndex(of: ":") {
            let portSub = authority[authority.index(after: colonIdx)...]
            guard isValidPort(portSub) else { return false }
            host = authority[..<colonIdx]
            guard !host.contains(":") else { return false }
        } else {
            host = authority
        }
        guard !host.isEmpty else { return false }
        if isWss { return true }
        if allowLoopbackWs && isWs {
            return host == "127.0.0.1" || host == "[::1]"
        }
        return false
    }

    private static func isValidPort(_ portSub: Substring) -> Bool {
        guard !portSub.isEmpty, portSub.count <= 5,
              portSub.allSatisfy({ $0.isASCII && $0.isNumber }),
              let port = Int(portSub), port >= 1, port <= 65535 else {
            return false
        }
        return true
    }

    private static func percentDecode(_ raw: String) -> String? {
        guard let decoded = raw.removingPercentEncoding else { return nil }
        for scalar in decoded.unicodeScalars {
            if scalar.value < 0x20 || scalar.value == 0x7F { return nil }
        }
        return decoded
    }

    public static func parse(_ rawUri: String, allowLoopbackWs: Bool = false) -> Result<ParsedPairingUri, PairingUriError> {
        let trimmed = rawUri.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.utf8.count <= maxUriLength else {
            return .failure(.emptyOrTooLong)
        }
        guard trimmed.unicodeScalars.allSatisfy({ $0.value >= 0x20 && $0.value != 0x7F }) else {
            return .failure(.invalidSchemeOrHost)
        }
        guard trimmed.hasPrefix(pairingUriPrefix) else {
            return .failure(.invalidSchemeOrHost)
        }
        let query = String(trimmed.dropFirst(pairingUriPrefix.count))
        guard !query.isEmpty, !query.contains("#") else {
            return .failure(.invalidSchemeOrHost)
        }

        let allowedKeys: Set<String> = ["relay", "admit", "pub", "secret", "name", "direct"]
        var params: [String: String] = [:]
        for part in query.split(separator: "&", omittingEmptySubsequences: false) {
            guard !part.isEmpty, let eqIdx = part.firstIndex(of: "=") else {
                return .failure(.duplicateOrMissingParam("malformed"))
            }
            let key = String(part[..<eqIdx])
            let val = String(part[part.index(after: eqIdx)...])
            guard !key.isEmpty, !val.isEmpty, allowedKeys.contains(key) else {
                return .failure(.duplicateOrMissingParam(key))
            }
            if params[key] != nil {
                return .failure(.duplicateOrMissingParam(key))
            }
            params[key] = val
        }

        for reqKey in ["relay", "admit", "pub", "secret", "name"] {
            if params[reqKey] == nil {
                return .failure(.duplicateOrMissingParam(reqKey))
            }
        }
        guard let rawRelay = params["relay"], let relay = percentDecode(rawRelay),
              validateRelayUrl(relay, allowLoopbackWs: allowLoopbackWs) else {
            return .failure(.invalidRelayUrl)
        }
        guard let admitB64 = params["admit"], let admitBytes = decodeBase64Url32(admitB64) else {
            return .failure(.invalidKeyOrSecret("admit"))
        }
        guard let pubB64 = params["pub"], decodeBase64Url32(pubB64) != nil else {
            return .failure(.invalidKeyOrSecret("pub"))
        }
        guard let secB64 = params["secret"], decodeBase64Url32(secB64) != nil else {
            return .failure(.invalidKeyOrSecret("secret"))
        }
        guard let rawName = params["name"], let hostName = percentDecode(rawName),
              !hostName.isEmpty, hostName.utf8.count <= 64 else {
            return .failure(.invalidHostName)
        }
        var direct = ""
        if let rawDirect = params["direct"] {
            guard let decodedDirect = percentDecode(rawDirect), validateDirectEndpoint(decodedDirect) else {
                return .failure(.invalidDirectEndpoint)
            }
            direct = decodedDirect
        }

        let admitHex = admitBytes.map { String(format: "%02x", $0) }.joined()
        return .success(ParsedPairingUri(
            relayUrl: relay,
            admitHex64: admitHex,
            hostStaticPubB64Url: pubB64,
            roomSecretB64Url: secB64,
            hostName: hostName,
            directEndpoint: direct
        ))
    }

    public static func decodeBase64Url32(_ b64url: String) -> [UInt8]? {
        guard !b64url.isEmpty, b64url.count == 43,
              b64url.unicodeScalars.allSatisfy({
                  ($0.value >= 65 && $0.value <= 90) ||
                  ($0.value >= 97 && $0.value <= 122) ||
                  ($0.value >= 48 && $0.value <= 57) ||
                  $0 == "-" || $0 == "_"
              }) else {
            return nil
        }
        // Reject non-canonical trailing bits (2 unused LSBs in the 43rd base64url char).
        guard let lastChar = b64url.last else { return nil }
        let alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
        guard let lastIdx = alphabet.firstIndex(of: lastChar),
              (alphabet.distance(from: alphabet.startIndex, to: lastIdx) & 0x03) == 0 else {
            return nil
        }
        var std = b64url.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        std.append("=")
        guard let data = Data(base64Encoded: std), data.count == 32 else { return nil }
        return [UInt8](data)
    }
}
