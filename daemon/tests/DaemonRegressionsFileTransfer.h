#pragma once

#include "DaemonTestUtil.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "ghostty_union_daemon/DaemonServer.h"
#include "ghostty_union_daemon/RemoteFileTransfer.h"
#include "ghostty_union_proto/ZlibCodec.h"

namespace ghostty_union::daemon::test {

inline void testRemoteFileTransferPolicyAndManager() {
    TempDir td("gu-rft");
    const std::string home = "/home/tester";

    // Secret deny-list checks across POSIX and Windows path formats.
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.ssh/id_rsa", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.gnupg/secring.gpg", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.aws/credentials", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/relay.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/daemon-identity.key", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/home/tester/.config/ghostty-union/paired-devices.json", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.env.production", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/.secrets.env", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/srv/app/server.pem", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("/etc/shadow", home));
    DAEMON_CHECK(isDeniedRemoteFilePath("C:\\Users\\tester\\.ssh\\id_ed25519", "C:\\Users\\tester"));
    DAEMON_CHECK(!isDeniedRemoteFilePath("/home/tester/Desktop/report.html", home));
    DAEMON_CHECK(!isDeniedRemoteFilePath("/home/tester/docs/notes.md", home));

    // Safe regular file + relative path + :line:col suffix + MIME inference.
    const std::string html_body = "<html><body><h1>Report</h1><p>" + std::string(400, 'x') + "</p></body></html>";
    const std::string html_path = td.path() + "/report.html";
    DAEMON_CHECK(writeFileWithMode(html_path, html_body, 0644));

    auto r_rel = resolveAndReadRemoteFile("./report.html:12:3", td.path());
    DAEMON_CHECK(r_rel.ok());
    if (r_rel.ok()) {
        DAEMON_CHECK_EQ(r_rel.value().filename, "report.html");
        DAEMON_CHECK_EQ(r_rel.value().mime_type, "text/html");
        DAEMON_CHECK_EQ(r_rel.value().bytes.size(), html_body.size());
    }

#ifndef _WIN32
    // Symlink pointing to denied basename (relay.env) MUST fail closed.
    const std::string secret_path = td.path() + "/relay.env";
    DAEMON_CHECK(writeFileWithMode(secret_path, "KEY=123\n", 0600));
    const std::string sym_to_secret = td.path() + "/innocent.html";
    DAEMON_CHECK(::symlink(secret_path.c_str(), sym_to_secret.c_str()) == 0);
    auto r_sym = resolveAndReadRemoteFile(sym_to_secret, td.path());
    DAEMON_CHECK(!r_sym.ok() && r_sym.code() == proto::ErrorCode::AuthRejected);

    // Directory and FIFO MUST fail closed.
    DAEMON_CHECK(!resolveAndReadRemoteFile(td.path(), td.path()).ok());
    const std::string fifo_path = td.path() + "/pipe.txt";
    DAEMON_CHECK(::mkfifo(fifo_path.c_str(), 0600) == 0);
    DAEMON_CHECK(!resolveAndReadRemoteFile(fifo_path, td.path()).ok());
#else
    DAEMON_CHECK(!resolveAndReadRemoteFile(td.path(), td.path()).ok());
#endif

    // Oversized > 16 MiB file MUST fail closed.
    const std::string big_path = td.path() + "/huge.bin";
    {
        std::ofstream ofs(big_path, std::ios::binary | std::ios::trunc);
        ofs.seekp(static_cast<std::streamoff>(proto::kMaxRemoteFileBytes));
        ofs.put('\0');
    }
    auto r_big = resolveAndReadRemoteFile(big_path, td.path());
    DAEMON_CHECK(!r_big.ok() && r_big.code() == proto::ErrorCode::FrameTooLarge);

    // Ack-paced manager round-trip + owner mismatch check.
    RemoteFileTransferManager mgr;
    auto offer = mgr.startTransfer("dev-a", 99, html_path, "", 1000);
    DAEMON_CHECK(offer.ok());
    if (offer.ok()) {
        DAEMON_CHECK_EQ(offer.value().filename, "report.html");
        DAEMON_CHECK(offer.value().codec == proto::CompressionCodec::Zlib);
        // Wrong device rejected.
        auto bad = mgr.handleAck("dev-b",
                                 proto::FileAckFrame{offer.value().transfer_id,
                                                     proto::FileAckStatus::Accept, 0, ""},
                                 1001);
        DAEMON_CHECK(bad.has_value() && std::holds_alternative<proto::ErrorFrame>(*bad));

        // Owning device receives chunk and completes.
        auto chunk_var = mgr.handleAck("dev-a",
                                       proto::FileAckFrame{offer.value().transfer_id,
                                                           proto::FileAckStatus::Accept, 0, ""},
                                       1002);
        DAEMON_CHECK(chunk_var.has_value() && std::holds_alternative<proto::FileChunkFrame>(*chunk_var));
        const auto &chunk = std::get<proto::FileChunkFrame>(*chunk_var);
        DAEMON_CHECK(chunk.is_last);
        auto done = mgr.handleAck("dev-a",
                                  proto::FileAckFrame{offer.value().transfer_id,
                                                      proto::FileAckStatus::Completed, 1, ""},
                                  1003);
        DAEMON_CHECK(!done.has_value());
        DAEMON_CHECK_EQ(mgr.activeTransferCount(), 0u);
    }

    // Opt-in gate on DaemonServer: allow_remote_file_open defaults to false.
    const std::string sock = td.path() + "/rt/daemon.sock";
    DaemonServerOptions dopts;
    dopts.paths.socket_path = sock;
    dopts.paths.paired_devices_path = td.path() + "/paired.json";
    dopts.paths.relay_env_path = td.path() + "/no-relay.env";
    dopts.paths.host_key_path = td.path() + "/host.key";
    DaemonServer server(std::move(dopts));
    DAEMON_CHECK(server.start().ok());
    LocalIpcTestClient cli;
    DAEMON_CHECK(cli.connectTo(sock));
    server.runOnce(10);
    // Sending LocalSendFile when no phone is connected returns clean InvalidState ErrorFrame.
    DAEMON_CHECK(cli.sendFrame(proto::LocalSendFileFrame{html_path, ""}));
    for (int i = 0; i < 5; ++i) server.runOnce(10);
    const auto reply = cli.recvFrame(300);
    DAEMON_CHECK(reply.has_value() && std::holds_alternative<proto::ErrorFrame>(*reply) &&
                 std::get<proto::ErrorFrame>(*reply).code == proto::ErrorCode::InvalidState);
    server.stop();
}

} // namespace ghostty_union::daemon::test
