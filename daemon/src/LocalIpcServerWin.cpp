#include "ghostty_union_daemon/LocalIpcServer.h"

#include "ghostty_union_daemon/DaemonPaths.h"

#ifdef _WIN32
#include <sddl.h>
#include <windows.h>
#endif

namespace ghostty_union::daemon {

#ifdef _WIN32

proto::Result<void *> createOwnerOnlyWindowsPipe(std::string_view pipe_name) {
    if (!isValidWindowsPipeName(pipe_name)) {
        return proto::Result<void *>(proto::ErrorCode::InvalidArgument,
                                     "invalid Windows pipe name");
    }
    const std::string_view sid = pipe_name.substr(kWindowsPipePrefix.size());
    const std::string sddl = "D:P(A;;GA;;;" + std::string(sid) + ")";

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorA(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        return proto::Result<void *>(proto::ErrorCode::AuthRejected,
                                     "failed building owner-only SID DACL");
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    const std::string name(pipe_name);
    HANDLE pipe = ::CreateNamedPipeA(
        name.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        65536,
        65536,
        0,
        &sa);
    ::LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        return proto::Result<void *>(proto::ErrorCode::InternalError,
                                     "CreateNamedPipeA failed");
    }
    return static_cast<void *>(pipe);
}

#endif

} // namespace ghostty_union::daemon
