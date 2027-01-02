#include "ghostty_union_platform_fs/PlatformPaths.h"
#include "ghostty_union_platform_fs/PrivateFileIo.h"
#include "ghostty_union_platform_fs/RelayEnvParser.h"
#include "ghostty_union_platform_fs/TextUtil.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "ghostty_union_proto/CryptoUtil.h"

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#define PFS_CHECK(expr)                                                                \
    do {                                                                               \
        if (!(expr)) {                                                                 \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);       \
            std::exit(1);                                                              \
        }                                                                              \
    } while (0)

int main() {
    using namespace ghostty_union;
    using namespace ghostty_union::platform_fs;

    // 1. Path & SID helpers.
    PFS_CHECK(parentDirectoryOf("/a/b/c") == "/a/b");
    PFS_CHECK(parentDirectoryOf("/a") == "/");
    PFS_CHECK(isValidWindowsSid("S-1-5-21-12345-67890-1001"));
    PFS_CHECK(!isValidWindowsSid("S-1-5--1001"));
    auto pipe = buildWindowsPipeNameForSid("S-1-5-21-12345-67890-1001");
    PFS_CHECK(pipe && isValidWindowsPipeName(pipe.value()));
    PFS_CHECK(!isValidWindowsPipeName("\\\\.\\pipe\\other-S-1-5-21-1234"));

    const std::string pane_id = "11111111-2222-4333-8444-555555555555";
    PFS_CHECK(isSafeHistoryPathForPane("/tmp/h/" + pane_id + ".history", pane_id));
    PFS_CHECK(!isSafeHistoryPathForPane("/tmp/../" + pane_id + ".history", pane_id));
    PFS_CHECK(!isSafeHistoryPathForPane("/tmp/other.history", pane_id));

    // 2. Temp directory for filesystem tests.
    auto uid_res = proto::generateUuidV4();
    PFS_CHECK(uid_res.ok());
    const std::filesystem::path tmp_root =
        std::filesystem::temp_directory_path() / ("gu-pfs-test-" + uid_res.value());
    const std::filesystem::path secure_dir = tmp_root / "secure";
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);

    PFS_CHECK(ensureSecureOwnerDir(secure_dir.string()).ok());
    const std::filesystem::path missing_file = secure_dir / "nope.env";
    auto missing_res = readStrictPrivateFile(missing_file.string(), 4096);
    PFS_CHECK(missing_res && !missing_res.value().has_value());

    const std::filesystem::path priv_file = secure_dir / "secret.bin";
    const std::string body = "hello-private";
    const std::span<const uint8_t> body_span(
        reinterpret_cast<const uint8_t *>(body.data()), body.size());
    auto w1 = atomicWritePrivateFile(priv_file.string(), body_span, /*fail_if_exists_via_link=*/true);
    PFS_CHECK(w1 && w1.value() == AtomicWriteOutcome::Written);
    auto w2 = atomicWritePrivateFile(priv_file.string(), body_span, /*fail_if_exists_via_link=*/true);
    PFS_CHECK(w2 && w2.value() == AtomicWriteOutcome::AlreadyExisted);

    auto r1 = readStrictPrivateFile(priv_file.string(), 4096, PrivateFileMode::Exact0600);
    PFS_CHECK(r1 && r1.value().has_value() && *r1.value() == body);
    auto r_small = readStrictPrivateFile(priv_file.string(), 4, PrivateFileMode::Exact0600);
    PFS_CHECK(!r_small && r_small.code() == proto::ErrorCode::FrameTooLarge);

#ifndef _WIN32
    struct stat st {};
    PFS_CHECK(::lstat(secure_dir.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);
    PFS_CHECK(::lstat(priv_file.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);

    PFS_CHECK(::chmod(priv_file.c_str(), 0644) == 0);
    auto r_bad = readStrictPrivateFile(priv_file.string(), 4096, PrivateFileMode::Exact0600);
    PFS_CHECK(!r_bad && r_bad.code() == proto::ErrorCode::AuthRejected);

    const std::filesystem::path link_file = secure_dir / "link.bin";
    PFS_CHECK(::symlink(priv_file.c_str(), link_file.c_str()) == 0);
    auto r_link = readStrictPrivateFile(link_file.string(), 4096);
    PFS_CHECK(!r_link && r_link.code() == proto::ErrorCode::AuthRejected);
    PFS_CHECK(!ensureSecureOwnerDir(link_file.string()).ok());
    PFS_CHECK(::unlink(link_file.c_str()) == 0);
#endif

    // 3. Relay env strict loader.
    const std::string key_hex(64, 'a');
    const std::string key_fb(64, 'b');
    const std::string env_str =
        "# comment\n"
        "export RELAY_URL=\"wss://fallback.example.com\"\n"
        "RELAY_ADMISSION_KEY='" + key_fb + "'\n"
        "GHOSTTY_UNION_RELAY_ADMISSION_KEY=" + key_hex + "\n";
    const std::filesystem::path env_file = secure_dir / "relay.env";
    PFS_CHECK(atomicWritePrivateFile(
                  env_file.string(),
                  std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(env_str.data()),
                                           env_str.size()))
                  .ok());
    auto env_ok = loadRelayEnvStrict(env_file.string(), false, true);
    PFS_CHECK(env_ok && env_ok.value().has_value());
    PFS_CHECK(env_ok.value()->relay_url == "wss://fallback.example.com");
    auto got_hex = proto::bytesToLowerHex(env_ok.value()->admission_key.span());
    PFS_CHECK(got_hex && got_hex.value() == key_hex);

    const std::string env_no_url = "RELAY_ADMISSION_KEY=" + key_hex + "\n";
    PFS_CHECK(atomicWritePrivateFile(
                  env_file.string(),
                  std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(env_no_url.data()),
                                           env_no_url.size()))
                  .ok());
    PFS_CHECK(!loadRelayEnvStrict(env_file.string(), false, true).ok());
    auto env_opt = loadRelayEnvStrict(env_file.string(), false, false);
    PFS_CHECK(env_opt && env_opt.value().has_value() && env_opt.value()->relay_url.empty());

    // 4. TextUtil helpers.
    PFS_CHECK(escapeJsonString("a\"b\\c\n\x01") == "a\\\"b\\\\c\\n\\u0001");
    PFS_CHECK(parseOsc7Path("file://host/home/user/my%20dir") == "/home/user/my dir");
    PFS_CHECK(parseOsc7Path("kitty-shell-cwd://host/tmp/work") == "/tmp/work");
    PFS_CHECK(parseOsc7Path("kitty-shell-cwd://host/tmp/work", false).empty());
    PFS_CHECK(parseOsc7Path("file://host/tmp/bad%00name").empty());
    PFS_CHECK(parseOsc7Path("file://host//server/share").empty());

    // 5. History unlink guard.
    const std::filesystem::path hist_file = secure_dir / (pane_id + ".history");
    {
        std::ofstream out(hist_file);
        out << "ls\n";
    }
    PFS_CHECK(unlinkSafeHistoryFiles(hist_file.string(), pane_id));
    PFS_CHECK(!std::filesystem::exists(hist_file, ec));

    std::filesystem::remove_all(tmp_root, ec);
    std::puts("platform_fs_test: all checks passed");
    return 0;
}
