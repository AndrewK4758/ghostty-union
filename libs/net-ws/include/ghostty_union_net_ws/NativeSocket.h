#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#endif

namespace ghostty_union::net_ws {

#ifdef _WIN32
using NativeSocketHandle = SOCKET;
inline constexpr NativeSocketHandle kInvalidNativeSocket = INVALID_SOCKET;
#else
using NativeSocketHandle = int;
inline constexpr NativeSocketHandle kInvalidNativeSocket = -1;
#endif

void ensureWinsockInitialized() noexcept;
bool setSocketNonBlockingCloexec(NativeSocketHandle s, bool tcp_nodelay = false) noexcept;
bool isSocketWouldBlock() noexcept;
void closeNativeSocket(NativeSocketHandle s) noexcept;
ptrdiff_t nativeSocketSend(NativeSocketHandle s, const void *buf, size_t len) noexcept;
ptrdiff_t nativeSocketRecv(NativeSocketHandle s, void *buf, size_t len) noexcept;
int dialNonBlockingTcp(const std::string &host, uint16_t port, bool &out_connected_now);

} // namespace ghostty_union::net_ws
