#include "ghostty_union_daemon/RemoteFileTransfer.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <utility>

#include "ghostty_union_proto/CryptoUtil.h"
#include "ghostty_union_proto/ZlibCodec.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ghostty_union::daemon {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string normalizeSlashesLower(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (const char c : path) {
        if (c == '\\') {
            if (out.empty() || out.back() != '/') out.push_back('/');
        } else if (c == '/') {
            if (out.empty() || out.back() != '/') out.push_back('/');
        } else {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return out;
}

std::string readEnvVarSafe(const char *name) {
#ifdef _WIN32
    char *buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || !buf) return {};
    std::string out(buf);
    std::free(buf);
    return out;
#else
    const char *val = std::getenv(name);
    return val ? std::string(val) : std::string{};
#endif
}

std::string resolveHomeDir() {
#ifdef _WIN32
    std::string home = readEnvVarSafe("USERPROFILE");
    if (!home.empty()) return home;
    const std::string drive = readEnvVarSafe("HOMEDRIVE");
    const std::string path = readEnvVarSafe("HOMEPATH");
    if (!drive.empty() && !path.empty()) return drive + path;
    return {};
#else
    return readEnvVarSafe("HOME");
#endif
}

std::string baseNameLower(std::string_view norm_path) {
    const size_t slash = norm_path.rfind('/');
    if (slash == std::string_view::npos) return std::string(norm_path);
    return std::string(norm_path.substr(slash + 1));
}

bool hasPathSegment(std::string_view norm_path, std::string_view seg) {
    size_t pos = 0;
    while (pos < norm_path.size()) {
        const size_t next = norm_path.find('/', pos);
        const std::string_view part = (next == std::string_view::npos)
            ? norm_path.substr(pos)
            : norm_path.substr(pos, next - pos);
        if (part == seg) return true;
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return false;
}

bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.substr(s.size() - suffix.size()) == suffix;
}

bool startsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

std::string stripFileSchemeIfLocal(std::string_view raw) {
    if (!startsWith(raw, "file://")) return std::string(raw);
    std::string_view rest = raw.substr(7);
    if (startsWith(rest, "localhost/")) {
        rest = rest.substr(9);
    } else if (!startsWith(rest, "/")) {
        return {};
    }
    // Percent-decode simple %XX escapes (e.g. %20).
    std::string out;
    out.reserve(rest.size());
    for (size_t i = 0; i < rest.size(); ++i) {
        if (rest[i] == '%' && i + 2 < rest.size()) {
            const auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hexVal(rest[i + 1]);
            const int lo = hexVal(rest[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(rest[i]);
    }
    return out;
}

std::string stripOptionalLineSuffix(std::string_view path) {
    // Strip #L123 or #L123C4
    if (const size_t hash = path.rfind("#L"); hash != std::string_view::npos && hash > 0) {
        const std::string_view tail = path.substr(hash + 2);
        bool ok = !tail.empty();
        for (const unsigned char c : tail) {
            if (!std::isdigit(c) && c != 'C' && c != '-' && c != 'L') {
                ok = false;
                break;
            }
        }
        if (ok) return std::string(path.substr(0, hash));
    }
    // Strip :line or :line:col (do not strip Windows drive letter C:\...)
    size_t end = path.size();
    auto stripNumericTail = [&]() -> bool {
        const size_t colon = path.rfind(':', end - 1);
        if (colon == std::string_view::npos || colon <= 1) return false;
        const std::string_view digits = path.substr(colon + 1, end - (colon + 1));
        if (digits.empty()) return false;
        for (const unsigned char c : digits) {
            if (!std::isdigit(c)) return false;
        }
        end = colon;
        return true;
    };
    if (end > 2 && stripNumericTail()) {
        if (end > 2) (void)stripNumericTail();
        return std::string(path.substr(0, end));
    }
    return std::string(path);
}

std::string expandTilde(std::string_view path, std::string_view home) {
    if (home.empty()) return std::string(path);
    if (path == "~") return std::string(home);
    if (startsWith(path, "~/") || startsWith(path, "~\\")) {
        std::string out(home);
        if (!out.empty() && out.back() != '/' && out.back() != '\\') {
            out.push_back('/');
        }
        out.append(path.substr(2));
        return out;
    }
    return std::string(path);
}

bool isSafePathInput(std::string_view s) {
    if (s.empty() || s.size() > proto::kMaxPathBytes) return false;
    for (const unsigned char c : s) {
        if (c < 0x20u || c == 0x7Fu) return false;
    }
    return true;
}

std::filesystem::path toFsPath(std::string_view utf8) {
#ifdef _WIN32
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t *>(utf8.data()), utf8.size()));
#else
    return std::filesystem::path(utf8);
#endif
}

std::string fromFsPath(const std::filesystem::path &p) {
#ifdef _WIN32
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
#else
    return p.string();
#endif
}

proto::Result<std::vector<uint8_t>> readRegularFileBounded(
    const std::filesystem::path &canonical_path) {
#ifdef _WIN32
    const DWORD attrs = ::GetFileAttributesW(canonical_path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return {proto::ErrorCode::InvalidArgument, "file_not_found"};
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return {proto::ErrorCode::InvalidArgument, "not_a_regular_file"};
    }
    HANDLE h = ::CreateFileW(canonical_path.c_str(),
                             GENERIC_READ,
                             FILE_SHARE_READ,
                             nullptr,
                             OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN,
                             nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return {proto::ErrorCode::InvalidArgument, "file_open_failed"};
    }
    struct HandleCloser {
        HANDLE handle;
        ~HandleCloser() {
            if (handle != INVALID_HANDLE_VALUE) ::CloseHandle(handle);
        }
    } closer{h};

    if (::GetFileType(h) != FILE_TYPE_DISK) {
        return {proto::ErrorCode::InvalidArgument, "not_a_regular_file"};
    }
    LARGE_INTEGER sz{};
    if (!::GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        return {proto::ErrorCode::InvalidArgument, "file_stat_failed"};
    }
    if (static_cast<uint64_t>(sz.QuadPart) > proto::kMaxRemoteFileBytes) {
        return {proto::ErrorCode::FrameTooLarge, "file_exceeds_16mib_limit"};
    }
    std::vector<uint8_t> buf;
    buf.reserve(static_cast<size_t>(sz.QuadPart));
    uint8_t scratch[65536];
    for (;;) {
        DWORD got = 0;
        if (!::ReadFile(h, scratch, sizeof(scratch), &got, nullptr)) {
            return {proto::ErrorCode::InternalError, "file_read_failed"};
        }
        if (got == 0) break;
        if (buf.size() + got > proto::kMaxRemoteFileBytes) {
            return {proto::ErrorCode::FrameTooLarge, "file_exceeds_16mib_limit"};
        }
        buf.insert(buf.end(), scratch, scratch + got);
    }
    return buf;
#else
    const std::string p = canonical_path.string();
    const int fd = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        if (errno == ELOOP) {
            return {proto::ErrorCode::AuthRejected, "symlink_rejected"};
        }
        return {proto::ErrorCode::InvalidArgument, "file_not_found"};
    }
    struct FdCloser {
        int fd;
        ~FdCloser() {
            if (fd >= 0) ::close(fd);
        }
    } closer{fd};

    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        return {proto::ErrorCode::InvalidArgument, "file_stat_failed"};
    }
    if (!S_ISREG(st.st_mode)) {
        return {proto::ErrorCode::InvalidArgument, "not_a_regular_file"};
    }
    if (st.st_size < 0) {
        return {proto::ErrorCode::InvalidArgument, "file_stat_failed"};
    }
    if (static_cast<uint64_t>(st.st_size) > proto::kMaxRemoteFileBytes) {
        return {proto::ErrorCode::FrameTooLarge, "file_exceeds_16mib_limit"};
    }

    std::vector<uint8_t> buf;
    buf.reserve(static_cast<size_t>(st.st_size));
    uint8_t scratch[65536];
    for (;;) {
        const ssize_t n = ::read(fd, scratch, sizeof(scratch));
        if (n < 0) {
            if (errno == EINTR) continue;
            return {proto::ErrorCode::InternalError, "file_read_failed"};
        }
        if (n == 0) break;
        if (buf.size() + static_cast<size_t>(n) > proto::kMaxRemoteFileBytes) {
            return {proto::ErrorCode::FrameTooLarge, "file_exceeds_16mib_limit"};
        }
        buf.insert(buf.end(), scratch, scratch + n);
    }
    return buf;
#endif
}

} // namespace

std::string inferMimeTypeFromFilename(std::string_view filename) {
    const std::string lower = toLowerAscii(filename);
    if (endsWith(lower, ".html") || endsWith(lower, ".htm")) return "text/html";
    if (endsWith(lower, ".pdf")) return "application/pdf";
    if (endsWith(lower, ".png")) return "image/png";
    if (endsWith(lower, ".jpg") || endsWith(lower, ".jpeg")) return "image/jpeg";
    if (endsWith(lower, ".webp")) return "image/webp";
    if (endsWith(lower, ".gif")) return "image/gif";
    if (endsWith(lower, ".svg")) return "image/svg+xml";
    if (endsWith(lower, ".md") || endsWith(lower, ".markdown")) return "text/markdown";
    if (endsWith(lower, ".json")) return "application/json";
    if (endsWith(lower, ".csv")) return "text/csv";
    if (endsWith(lower, ".xml")) return "application/xml";
    if (endsWith(lower, ".mp4")) return "video/mp4";
    if (endsWith(lower, ".mp3")) return "audio/mpeg";
    if (endsWith(lower, ".zip")) return "application/zip";
    for (const std::string_view ext : {
             ".txt", ".log", ".toml", ".yaml", ".yml", ".ini", ".cfg", ".conf",
             ".sh", ".bash", ".zsh", ".ps1", ".py", ".c", ".cc", ".cpp", ".cxx",
             ".h", ".hh", ".hpp", ".kt", ".kts", ".java", ".swift", ".ts", ".tsx",
             ".js", ".jsx", ".rs", ".go", ".sql", ".css", ".diff", ".patch"}) {
        if (endsWith(lower, ext)) return "text/plain";
    }
    return "application/octet-stream";
}

bool isDeniedRemoteFilePath(std::string_view path, std::string_view home_dir) {
    const std::string norm = normalizeSlashesLower(path);
    if (norm.empty()) return true;

    // System virtual/credential paths.
    for (const std::string_view prefix : {
             "/etc/shadow", "/etc/gshadow", "/etc/sudoers",
             "/proc/", "/sys/", "/dev/"}) {
        if (norm == prefix || startsWith(norm, prefix)) return true;
    }

    // Home-relative sensitive directories (check absolute under home_dir or any path segment).
    for (const std::string_view seg : {
             ".ssh", ".gnupg", ".aws", ".kube", ".azure", ".docker",
             ".password-store", ".mozilla"}) {
        if (hasPathSegment(norm, seg)) return true;
    }
    for (const std::string_view rel : {
             "/.config/gcloud/", "/.config/gh/", "/.config/google-chrome/",
             "/.config/chromium/"}) {
        if (norm.find(rel) != std::string::npos ||
            endsWith(norm, rel.substr(0, rel.size() - 1))) {
            return true;
        }
    }
    if (!home_dir.empty()) {
        std::string norm_home = normalizeSlashesLower(home_dir);
        while (norm_home.size() > 1 && norm_home.back() == '/') norm_home.pop_back();
        for (const std::string_view rel : {
                 "/.ssh", "/.gnupg", "/.aws", "/.kube", "/.azure", "/.docker",
                 "/.config/gcloud", "/.config/gh", "/.password-store", "/.mozilla",
                 "/.config/google-chrome", "/.config/chromium"}) {
            const std::string full = norm_home + std::string(rel);
            if (norm == full || startsWith(norm, full + "/")) return true;
        }
    }

    const std::string base = baseNameLower(norm);
    // Ghostty Union daemon/relay secrets anywhere.
    if (base == "relay.env" || base == "daemon-identity.key" ||
        base == "paired-devices.json") {
        return true;
    }
    // Common secret files and private key extensions.
    if (base == ".env" || startsWith(base, ".env.") ||
        base == ".secrets" || base == ".secrets.env" ||
        base == ".netrc" || base == ".npmrc" || base == ".pypirc" ||
        base == ".git-credentials" ||
        base == "id_rsa" || base == "id_ed25519" || base == "id_ecdsa" ||
        base == "id_dsa" ||
        base == "credentials.json" ||
        base == "secrets.yaml" || base == "secrets.yml" ||
        base == "secrets.json" ||
        (startsWith(base, "service-account") && endsWith(base, ".json"))) {
        return true;
    }
    for (const std::string_view ext : {".pem", ".key", ".p12", ".pfx", ".kdbx"}) {
        if (endsWith(base, ext)) return true;
    }
    return false;
}

proto::Result<ResolvedRemoteFile> resolveAndReadRemoteFile(std::string_view raw_path,
                                                           std::string_view pane_cwd) {
    if (!isSafePathInput(raw_path)) {
        return {proto::ErrorCode::InvalidArgument, "invalid_file_path"};
    }
    const std::string unschemed = stripFileSchemeIfLocal(raw_path);
    if (unschemed.empty()) {
        return {proto::ErrorCode::InvalidArgument, "invalid_file_uri"};
    }
    const std::string home = resolveHomeDir();
    std::string expanded = expandTilde(unschemed, home);

    std::error_code ec;
    std::filesystem::path candidate = toFsPath(expanded);
    if (candidate.is_relative()) {
        if (pane_cwd.empty()) {
            return {proto::ErrorCode::InvalidArgument, "relative_path_without_cwd"};
        }
        candidate = toFsPath(pane_cwd) / candidate;
    }

    if (!std::filesystem::exists(candidate, ec) || ec) {
        const std::string stripped = stripOptionalLineSuffix(expanded);
        if (stripped != expanded && !stripped.empty()) {
            expanded = stripped;
            candidate = toFsPath(expanded);
            if (candidate.is_relative()) {
                candidate = toFsPath(pane_cwd) / candidate;
            }
        }
    }

    const std::string expanded_str = fromFsPath(candidate);
    if (isDeniedRemoteFilePath(expanded_str, home)) {
        return {proto::ErrorCode::AuthRejected, "file_denied_by_policy"};
    }

    ec.clear();
    const std::filesystem::path canonical = std::filesystem::canonical(candidate, ec);
    if (ec) {
        return {proto::ErrorCode::InvalidArgument, "file_not_found"};
    }

    const std::string canonical_str = fromFsPath(canonical);
    if (isDeniedRemoteFilePath(canonical_str, home)) {
        return {proto::ErrorCode::AuthRejected, "file_denied_by_policy"};
    }

    const std::string filename = fromFsPath(canonical.filename());
    if (!proto::isSafeRemoteFilename(filename)) {
        return {proto::ErrorCode::InvalidArgument, "unsafe_filename"};
    }

    auto bytes = readRegularFileBounded(canonical);
    if (!bytes) return bytes.error();

    ResolvedRemoteFile out;
    out.canonical_path = canonical_str;
    out.filename = filename;
    out.mime_type = inferMimeTypeFromFilename(filename);
    out.bytes = std::move(bytes.value());
    return out;
}

proto::Result<proto::FileOfferFrame> RemoteFileTransferManager::startTransfer(
    std::string_view device_id,
    uint64_t request_id,
    std::string_view raw_path,
    std::string_view pane_cwd,
    int64_t now_utc_s) {
    if (device_id.empty()) {
        return {proto::ErrorCode::InvalidArgument, "empty_device_id"};
    }
    pruneExpired(now_utc_s);

    size_t dev_count = 0;
    for (const auto &[tid, tx] : transfers_) {
        if (tx.device_id == device_id) ++dev_count;
    }
    if (dev_count >= kMaxActiveTransfersPerDevice) {
        return {proto::ErrorCode::InvalidState, "too_many_active_transfers"};
    }

    auto file = resolveAndReadRemoteFile(raw_path, pane_cwd);
    if (!file) return file.error();

    const proto::CompressionCodec codec =
        (file.value().bytes.size() < 256u)
            ? proto::CompressionCodec::Raw
            : proto::CompressionCodec::Zlib;

    proto::StreamingSnapshotDeflater def;
    if (auto r = def.begin(codec); !r) return r.error();
    auto upd = def.update(file.value().bytes);
    if (!upd) return upd.error();
    std::vector<uint8_t> compressed = std::move(upd.value());
    proto::Sha256Digest sha{};
    uint64_t uncompressed_size = 0;
    auto tail = def.finish(sha, uncompressed_size);
    if (!tail) return tail.error();
    compressed.insert(compressed.end(), tail.value().begin(), tail.value().end());

    auto tid = proto::generateUuidV4();
    if (!tid) return tid.error();

    OutgoingTransfer tx;
    tx.device_id = std::string(device_id);
    tx.transfer_id = tid.value();
    tx.last_activity_utc_s = now_utc_s;

    if (compressed.empty()) {
        tx.chunks.emplace_back();
    } else {
        size_t off = 0;
        while (off < compressed.size()) {
            const size_t n = std::min(proto::kRemoteFileChunkUncompressedBytes,
                                      compressed.size() - off);
            tx.chunks.emplace_back(compressed.begin() + static_cast<std::ptrdiff_t>(off),
                                   compressed.begin() + static_cast<std::ptrdiff_t>(off + n));
            off += n;
        }
    }

    proto::FileOfferFrame offer;
    offer.transfer_id = tid.value();
    offer.request_id = request_id;
    offer.filename = std::move(file.value().filename);
    offer.mime_type = std::move(file.value().mime_type);
    offer.uncompressed_size = uncompressed_size;
    offer.codec = codec;
    offer.uncompressed_sha256 = sha;

    transfers_.emplace(tx.transfer_id, std::move(tx));
    return offer;
}

std::optional<proto::FrameVariant> RemoteFileTransferManager::handleAck(
    std::string_view device_id,
    const proto::FileAckFrame &ack,
    int64_t now_utc_s) {
    auto it = transfers_.find(ack.transfer_id);
    if (it == transfers_.end()) {
        return std::nullopt;
    }
    if (it->second.device_id != device_id) {
        return proto::FrameVariant{
            proto::ErrorFrame{proto::ErrorCode::AuthRejected, "transfer_owner_mismatch"}};
    }
    if (ack.status == proto::FileAckStatus::Completed ||
        ack.status == proto::FileAckStatus::Rejected) {
        transfers_.erase(it);
        return std::nullopt;
    }
    if (ack.next_chunk_index >= it->second.chunks.size()) {
        transfers_.erase(it);
        return proto::FrameVariant{
            proto::ErrorFrame{proto::ErrorCode::MalformedFrame, "chunk_index_out_of_range"}};
    }

    it->second.last_activity_utc_s = now_utc_s;
    const uint32_t idx = ack.next_chunk_index;
    const bool is_last = (static_cast<size_t>(idx) + 1u == it->second.chunks.size());
    return proto::FrameVariant{
        proto::FileChunkFrame{ack.transfer_id, idx, is_last, it->second.chunks[idx]}};
}

void RemoteFileTransferManager::pruneExpired(int64_t now_utc_s, int64_t ttl_s) {
    for (auto it = transfers_.begin(); it != transfers_.end();) {
        if (now_utc_s > it->second.last_activity_utc_s &&
            (now_utc_s - it->second.last_activity_utc_s) >= ttl_s) {
            it = transfers_.erase(it);
        } else {
            ++it;
        }
    }
}

void RemoteFileTransferManager::cancelTransfer(std::string_view transfer_id) {
    transfers_.erase(std::string(transfer_id));
}

void RemoteFileTransferManager::clearDevice(std::string_view device_id) {
    for (auto it = transfers_.begin(); it != transfers_.end();) {
        if (it->second.device_id == device_id) {
            it = transfers_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace ghostty_union::daemon
