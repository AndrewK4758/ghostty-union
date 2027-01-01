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
    public static let maxUriLength = 2048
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
        guard !raw.isEmpty, raw.utf8.count <= 512,
              let comps = URLComponents(string: raw),
              let scheme = comps.scheme?.lowercased(),
              let host = comps.host, !host.isEmpty,
              comps.user == nil, comps.password == nil, comps.fragment == nil else {
            return false
        }
        if scheme == "wss" { return true }
        if allowLoopbackWs && scheme == "ws" {
            let h = host.lowercased()
            return h == "127.0.0.1" || h == "localhost" || h == "::1"
        }
        return false
    }

    public static func parse(_ rawUri: String, allowLoopbackWs: Bool = false) -> Result<ParsedPairingUri, PairingUriError> {
        let trimmed = rawUri.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, trimmed.utf8.count <= maxUriLength else {
            return .failure(.emptyOrTooLong)
        }
        guard let comps = URLComponents(string: trimmed),
              comps.scheme?.lowercased() == "ghostty-union",
              comps.host?.lowercased() == "pair",
              (comps.path.isEmpty || comps.path == "/") else {
            return .failure(.invalidSchemeOrHost)
        }

        var params: [String: String] = [:]
        for item in comps.queryItems ?? [] {
            if params[item.name] != nil {
                return .failure(.duplicateOrMissingParam(item.name))
            }
            params[item.name] = item.value ?? ""
        }

        guard params["v"] == "1" else { return .failure(.invalidVersion) }
        guard let relay = params["relay"], !relay.isEmpty else {
            return .failure(.duplicateOrMissingParam("relay"))
        }
        guard validateRelayUrl(relay, allowLoopbackWs: allowLoopbackWs) else {
            return .failure(.invalidRelayUrl)
        }
        guard let admitB64 = params["admit"], let admitBytes = decodeBase64Url32(admitB64) else {
            return .failure(.invalidKeyOrSecret("admit"))
        }
        guard let pubB64 = params["pub"], decodeBase64Url32(pubB64) != nil else {
            return .failure(.invalidKeyOrSecret("pub"))
        }
        guard let secB64 = params["sec"], decodeBase64Url32(secB64) != nil else {
            return .failure(.invalidKeyOrSecret("sec"))
        }
        guard let host = params["host"], !host.isEmpty, host.utf8.count <= 64,
              host.unicodeScalars.allSatisfy({ $0.value >= 0x20 && $0.value != 0x7F }) else {
            return .failure(.invalidHostName)
        }
        let direct = params["direct"] ?? ""
        if !direct.isEmpty && !validateDirectEndpoint(direct) {
            return .failure(.invalidDirectEndpoint)
        }

        let admitHex = admitBytes.map { String(format: "%02x", $0) }.joined()
        return .success(ParsedPairingUri(
            relayUrl: relay,
            admitHex64: admitHex,
            hostStaticPubB64Url: pubB64,
            roomSecretB64Url: secB64,
            hostName: host,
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
        var std = b64url.replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        std.append("=")
        guard let data = Data(base64Encoded: std), data.count == 32 else { return nil }
        return [UInt8](data)
    }
}
