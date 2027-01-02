import Foundation

public enum TerminalFileLinkDetector {
    private static let knownExtensions: Set<String> = [
        "html", "htm", "pdf", "png", "jpg", "jpeg", "webp", "gif", "svg",
        "md", "markdown", "txt", "log", "json", "csv", "xml", "toml",
        "yaml", "yml", "ini", "cfg", "conf", "sh", "bash", "zsh", "ps1",
        "py", "c", "cc", "cpp", "cxx", "h", "hh", "hpp", "kt", "kts",
        "java", "swift", "ts", "tsx", "js", "jsx", "rs", "go", "sql",
        "css", "diff", "patch", "mp4", "mp3", "zip",
    ]

    private static let leadingTrim: Set<Character> = ["\"", "'", "`", "(", "[", "{", "<"]
    private static let trailingTrim: Set<Character> = ["\"", "'", "`", ")", "]", "}", ">", ",", ";", ".", "!", "?"]

    public static func extractFilePathAt(frame: RenderFrame, col: Int, row: Int) -> String? {
        let cols = Int(frame.cols)
        let rows = Int(frame.rows)
        guard cols > 0, rows > 0, row >= 0, row < rows, col >= 0, col < cols else { return nil }

        var grid = Array(repeating: Array(repeating: Character(" "), count: cols), count: rows)
        for cell in frame.cells {
            let r = Int(cell.row)
            let c = Int(cell.col)
            if r >= 0, r < rows, c >= 0, c < cols, let ch = cell.text.first {
                grid[r][c] = ch
            }
        }

        // Join contiguous soft-wrapped lines touching column edges.
        var startRow = row
        while startRow > 0,
              !grid[startRow - 1][cols - 1].isWhitespace,
              !grid[startRow][0].isWhitespace {
            startRow -= 1
        }
        var endRow = row
        while endRow + 1 < rows,
              !grid[endRow][cols - 1].isWhitespace,
              !grid[endRow + 1][0].isWhitespace {
            endRow += 1
        }

        var combined: [Character] = []
        combined.reserveCapacity((endRow - startRow + 1) * cols)
        for r in startRow...endRow {
            combined.append(contentsOf: grid[r])
        }

        let flatIdx = (row - startRow) * cols + col
        guard flatIdx >= 0, flatIdx < combined.count, !combined[flatIdx].isWhitespace else { return nil }

        var left = flatIdx
        while left > 0, !combined[left - 1].isWhitespace { left -= 1 }
        var right = flatIdx + 1
        while right < combined.count, !combined[right].isWhitespace { right += 1 }

        var token = String(combined[left..<right])
        while let first = token.first, leadingTrim.contains(first) { token.removeFirst() }
        while let last = token.last, trailingTrim.contains(last) { token.removeLast() }
        guard token.count >= 2 else { return nil }

        let lower = token.lowercased()
        if lower.hasPrefix("http://") || lower.hasPrefix("https://") ||
           lower.hasPrefix("mailto:") || lower.hasPrefix("ghostty-union://") {
            return nil
        }

        if lower.hasPrefix("file://") { return token }

        let probe = stripLineSuffix(token)
        guard !probe.isEmpty else { return nil }
        if probe.hasPrefix("/") || probe.hasPrefix("~/") ||
           probe.hasPrefix("./") || probe.hasPrefix("../") {
            return probe.count >= 2 ? token : nil
        }

        let base = probe.split(separator: "/").last.map(String.init) ?? probe
        if let dot = base.lastIndex(of: "."), dot > base.startIndex {
            let extIdx = base.index(after: dot)
            if extIdx < base.endIndex {
                let ext = base[extIdx...].lowercased()
                if knownExtensions.contains(ext) {
                    return token
                }
            }
        }
        return nil
    }

    public static func displayBasename(_ rawPath: String) -> String {
        let noScheme: String
        if rawPath.lowercased().hasPrefix("file://") {
            let dropped = String(rawPath.dropFirst(7))
            if let slash = dropped.firstIndex(of: "/") {
                noScheme = String(dropped[dropped.index(after: slash)...])
            } else {
                noScheme = dropped
            }
        } else {
            noScheme = rawPath
        }
        let stripped = stripLineSuffix(noScheme)
        let afterSlash = stripped.split(separator: "/").last.map(String.init) ?? stripped
        let afterBackslash = afterSlash.split(separator: "\\").last.map(String.init) ?? afterSlash
        return afterBackslash.trimmingCharacters(in: .whitespaces).isEmpty ? rawPath : afterBackslash
    }

    private static func stripLineSuffix(_ path: String) -> String {
        if let range = path.range(of: "#L", options: .backwards), range.lowerBound > path.startIndex {
            let tail = path[range.upperBound...]
            if !tail.isEmpty, tail.allSatisfy({ $0.isNumber || $0 == "C" || $0 == "-" || $0 == "L" }) {
                return String(path[..<range.lowerBound])
            }
        }
        var end = path.endIndex
        func stripDigits() -> Bool {
            let slice = path[..<end]
            guard let colon = slice.lastIndex(of: ":") else { return false }
            let prefixCount = path.distance(from: path.startIndex, to: colon)
            guard prefixCount > 1 else { return false }
            let seg = path[path.index(after: colon)..<end]
            guard !seg.isEmpty, seg.allSatisfy({ $0 >= "0" && $0 <= "9" }) else { return false }
            end = colon
            return true
        }
        if path.distance(from: path.startIndex, to: end) > 2, stripDigits() {
            if path.distance(from: path.startIndex, to: end) > 2 {
                _ = stripDigits()
            }
            return String(path[..<end])
        }
        return path
    }
}
