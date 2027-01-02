#include "ghostty_union_daemon/PtyHost.h"

#ifdef _WIN32
#include <algorithm>
#include <cwctype>
#include <map>
#include <windows.h>
#endif

namespace ghostty_union::daemon {

std::string quoteWindowsArg(std::string_view arg) {
    const bool needs_quotes = arg.empty() ||
        arg.find_first_of(" \t\n\v\"") != std::string_view::npos;
    if (!needs_quotes) return std::string(arg);

    std::string out;
    out.push_back('"');
    size_t backslashes = 0;
    for (const char ch : arg) {
        if (ch == '\\') {
            ++backslashes;
        } else if (ch == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                out.append(backslashes, '\\');
                backslashes = 0;
            }
            out.push_back(ch);
        }
    }
    if (backslashes > 0) out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

proto::Result<std::string> buildWindowsCommandLine(
    std::string_view program,
    const std::vector<std::string> &argv) {
    if (program.empty() || program.find('\0') != std::string_view::npos) {
        return proto::Result<std::string>(proto::ErrorCode::InvalidArgument,
                                          "invalid Windows program path");
    }
    std::string cmd = quoteWindowsArg(program);
    const size_t start = (!argv.empty() && argv[0] == program) ? 1 : 0;
    for (size_t i = start; i < argv.size(); ++i) {
        if (argv[i].find('\0') != std::string::npos) {
            return proto::Result<std::string>(proto::ErrorCode::InvalidArgument,
                                              "Windows arg contains embedded NUL");
        }
        cmd.push_back(' ');
        cmd += quoteWindowsArg(argv[i]);
    }
    return cmd;
}

#ifdef _WIN32

namespace {

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                        s.data(), static_cast<int>(s.size()),
                                        nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                          s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring toUpperWide(std::wstring_view s) {
    std::wstring out(s);
    for (auto &ch : out) {
        ch = static_cast<wchar_t>(::towupper(ch));
    }
    return out;
}

std::vector<wchar_t> buildWindowsEnvBlock(
    const std::vector<std::pair<std::string, std::string>> &overrides) {
    if (overrides.empty()) return {};
    struct WideKeyLess {
        bool operator()(const std::wstring &a, const std::wstring &b) const {
            return toUpperWide(a) < toUpperWide(b);
        }
    };
    std::map<std::wstring, std::wstring, WideKeyLess> merged;
    if (LPWCH raw_env = ::GetEnvironmentStringsW()) {
        for (const wchar_t *p = raw_env; *p != L'\0';) {
            const std::wstring_view entry(p);
            const size_t eq = entry.find(L'=', entry.starts_with(L'=') ? 1 : 0);
            if (eq != std::wstring_view::npos && eq > 0) {
                merged[std::wstring(entry.substr(0, eq))] = std::wstring(entry.substr(eq + 1));
            }
            p += entry.size() + 1;
        }
        ::FreeEnvironmentStringsW(raw_env);
    }
    for (const auto &[k, v] : overrides) {
        const std::wstring wk = utf8ToWide(k);
        if (wk.empty() || wk.find(L'=') != std::wstring::npos) continue;
        merged[wk] = utf8ToWide(v);
    }
    std::vector<wchar_t> block;
    for (const auto &[k, v] : merged) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

class WinConPtyHost final : public IPtyHost {
public:
    WinConPtyHost() = default;
    ~WinConPtyHost() override { cleanup(); }

    proto::Result<void> spawn(const PtyLaunchSpec &spec) override {
        if (!isValidTerminalDimensions(spec.cols, spec.rows)) {
            return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                       "invalid terminal dimensions");
        }
        auto cmd_res = buildWindowsCommandLine(spec.program, spec.argv);
        if (!cmd_res) return cmd_res.error();
        std::wstring wcmd = utf8ToWide(cmd_res.value());
        std::wstring wcwd = utf8ToWide(spec.cwd);
        if (wcmd.empty()) {
            return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                       "failed UTF-8 to UTF-16 command conversion");
        }

        HANDLE in_read = nullptr, in_write = nullptr;
        HANDLE out_read = nullptr, out_write = nullptr;
        if (!::CreatePipe(&in_read, &in_write, nullptr, 0) ||
            !::CreatePipe(&out_read, &out_write, nullptr, 0)) {
            if (in_read) ::CloseHandle(in_read);
            if (in_write) ::CloseHandle(in_write);
            if (out_read) ::CloseHandle(out_read);
            if (out_write) ::CloseHandle(out_write);
            return proto::Result<void>(proto::ErrorCode::InternalError, "CreatePipe failed");
        }

        COORD size{static_cast<SHORT>(spec.cols), static_cast<SHORT>(spec.rows)};
        if (FAILED(::CreatePseudoConsole(size, in_read, out_write, 0, &conpty_))) {
            ::CloseHandle(in_read);
            ::CloseHandle(in_write);
            ::CloseHandle(out_read);
            ::CloseHandle(out_write);
            return proto::Result<void>(proto::ErrorCode::InternalError,
                                       "CreatePseudoConsole failed");
        }
        ::CloseHandle(in_read);
        ::CloseHandle(out_write);

        SIZE_T attr_size = 0;
        ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
        std::vector<uint8_t> attr_buf(attr_size);
        auto *attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
        si.lpAttributeList = attr_list;
        if (!::InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size) ||
            !::UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                         conpty_, sizeof(HPCON), nullptr, nullptr)) {
            ::CloseHandle(in_write);
            ::CloseHandle(out_read);
            ::ClosePseudoConsole(conpty_);
            conpty_ = nullptr;
            return proto::Result<void>(proto::ErrorCode::InternalError,
                                       "ConPTY attribute init failed");
        }

        std::vector<wchar_t> env_block = buildWindowsEnvBlock(spec.env);
        DWORD create_flags = EXTENDED_STARTUPINFO_PRESENT;
        LPVOID env_ptr = nullptr;
        if (!env_block.empty()) {
            create_flags |= CREATE_UNICODE_ENVIRONMENT;
            env_ptr = env_block.data();
        }
        PROCESS_INFORMATION pi{};
        const BOOL ok = ::CreateProcessW(
            nullptr, wcmd.data(), nullptr, nullptr, FALSE,
            create_flags, env_ptr,
            wcwd.empty() ? nullptr : wcwd.c_str(), &si.StartupInfo, &pi);
        ::DeleteProcThreadAttributeList(attr_list);
        if (!ok) {
            ::CloseHandle(in_write);
            ::CloseHandle(out_read);
            ::ClosePseudoConsole(conpty_);
            conpty_ = nullptr;
            return proto::Result<void>(proto::ErrorCode::InvalidArgument,
                                       "CreateProcessW failed");
        }
        ::CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        in_write_ = in_write;
        out_read_ = out_read;
        cwd_ = spec.cwd;
        return {};
    }

    int pollFd() const noexcept override { return -1; }

    PtyReadResult readNonBlocking(uint8_t *buf, size_t max_bytes) override {
        if (!out_read_ || pty_eof_ || !buf || max_bytes == 0) return {0, pty_eof_, !pty_eof_};
        DWORD avail = 0;
        if (!::PeekNamedPipe(out_read_, nullptr, 0, nullptr, &avail, nullptr)) {
            pty_eof_ = true;
            return {0, true, false};
        }
        if (avail == 0) return {0, false, true};
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<size_t>(avail, max_bytes));
        if (!::ReadFile(out_read_, buf, want, &got, nullptr) || got == 0) {
            pty_eof_ = true;
            return {0, true, false};
        }
        return {static_cast<size_t>(got), false, false};
    }

    proto::Result<size_t> writeBytes(std::span<const uint8_t> data) override {
        if (!in_write_) return proto::Result<size_t>(proto::ErrorCode::InvalidState, "PTY closed");
        DWORD written = 0;
        if (!::WriteFile(in_write_, data.data(), static_cast<DWORD>(data.size()),
                         &written, nullptr)) {
            return proto::Result<size_t>(proto::ErrorCode::InternalError, "WriteFile failed");
        }
        return static_cast<size_t>(written);
    }

    proto::Result<void> resize(uint16_t cols, uint16_t rows) override {
        if (!isValidTerminalDimensions(cols, rows)) {
            return proto::Result<void>(proto::ErrorCode::InvalidArgument, "invalid dims");
        }
        if (!conpty_) return proto::Result<void>(proto::ErrorCode::InvalidState, "PTY closed");
        COORD sz{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
        if (FAILED(::ResizePseudoConsole(conpty_, sz))) {
            return proto::Result<void>(proto::ErrorCode::InternalError, "ResizePseudoConsole failed");
        }
        return {};
    }

    PtyExitStatus pollExit() override {
        if (exited_) return {true, exit_code_};
        if (!process_) return {false, 0};
        DWORD code = 0;
        if (::GetExitCodeProcess(process_, &code) && code != STILL_ACTIVE) {
            exited_ = true;
            exit_code_ = static_cast<int32_t>(code);
            return {true, exit_code_};
        }
        return {false, 0};
    }

    std::string foregroundCwd() const override { return cwd_; }
    std::string foregroundProcessName() const override { return {}; }
    bool isEchoOffCanonical() const override { return true; }

    void terminate(int /*signal_num*/) override {
        if (process_) ::TerminateProcess(process_, 1);
    }

    bool isAlive() const noexcept override { return process_ != nullptr && !exited_; }
    bool isPtyEof() const noexcept override { return pty_eof_; }

private:
    void cleanup() noexcept {
        if (process_ && !exited_) {
            ::TerminateProcess(process_, 1);
            ::WaitForSingleObject(process_, 500);
        }
        if (conpty_) { ::ClosePseudoConsole(conpty_); conpty_ = nullptr; }
        if (in_write_) { ::CloseHandle(in_write_); in_write_ = nullptr; }
        if (out_read_) { ::CloseHandle(out_read_); out_read_ = nullptr; }
        if (process_) { ::CloseHandle(process_); process_ = nullptr; }
    }

    HPCON conpty_{nullptr};
    HANDLE in_write_{nullptr};
    HANDLE out_read_{nullptr};
    HANDLE process_{nullptr};
    std::string cwd_;
    bool exited_{false};
    int32_t exit_code_{0};
    bool pty_eof_{false};
};

} // namespace

std::unique_ptr<IPtyHost> createPlatformPtyHost() {
    return std::make_unique<WinConPtyHost>();
}

#endif

} // namespace ghostty_union::daemon
