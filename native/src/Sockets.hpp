#pragma once

// Winsock and BSD sockets behind one set of names. The shared network code uses
// the Winsock spelling; on other systems this header maps it to POSIX.

#ifdef _WIN32

#include <winsock2.h>
#include <ws2tcpip.h>

namespace rm {
using SocketLength = int;
}

#else

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>

using SOCKET = int;
inline constexpr SOCKET INVALID_SOCKET = -1;
inline constexpr int SOCKET_ERROR = -1;
inline constexpr int SD_BOTH = SHUT_RDWR;
inline int closesocket(SOCKET socket) { return ::close(socket); }

namespace rm {
using SocketLength = socklen_t;
}

#endif

#include <algorithm>

namespace rm {

inline bool SocketWouldBlock() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR;
#endif
}

// Options every socket needs before use: on POSIX, no SIGPIPE when the other
// computer disconnects and no inheritance by the Blender process.
inline void PrepareSocket(SOCKET socket) {
#ifdef _WIN32
    (void)socket;
#else
    int enabled = 1;
    setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
    fcntl(socket, F_SETFD, FD_CLOEXEC);
#endif
}

inline void SetNonBlocking(SOCKET socket) {
#ifdef _WIN32
    u_long enabled = 1;
    ioctlsocket(socket, FIONBIO, &enabled);
#else
    fcntl(socket, F_SETFL, fcntl(socket, F_GETFL, 0) | O_NONBLOCK);
#endif
}

inline void SetReceiveTimeout(SOCKET socket, int milliseconds) {
#ifdef _WIN32
    DWORD timeout = static_cast<DWORD>(milliseconds);
#else
    timeval timeout{milliseconds / 1000, (milliseconds % 1000) * 1000};
#endif
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout),
               sizeof(timeout));
}

// Lets several nodes on one computer receive the same broadcast and multicast
// discovery datagrams. BSD systems need SO_REUSEPORT for that.
inline void ShareDiscoveryPort(SOCKET socket) {
    int enabled = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&enabled),
               sizeof(enabled));
#ifndef _WIN32
    setsockopt(socket, SOL_SOCKET, SO_REUSEPORT, &enabled, sizeof(enabled));
#endif
}

// A listening port belongs to one node. Windows needs an explicit exclusive
// bind; POSIX is exclusive by default but must skip old TIME_WAIT connections.
inline void ConfigureListener(SOCKET socket) {
    int enabled = 1;
#ifdef _WIN32
    setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
               reinterpret_cast<const char*>(&enabled), sizeof(enabled));
#else
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
#endif
}

enum class SocketWait { Ready, Timeout, Failed };

// Waits until the socket is readable or writable. With `connecting`, a failed
// connection attempt is reported as Failed.
inline SocketWait WaitForSocket(SOCKET socket, bool write, long milliseconds,
                                bool connecting = false) {
#ifdef _WIN32
    fd_set ready;
    FD_ZERO(&ready);
    FD_SET(socket, &ready);
    fd_set failed;
    FD_ZERO(&failed);
    FD_SET(socket, &failed);
    timeval wait{milliseconds / 1000, (milliseconds % 1000) * 1000};
    const int state = select(0, write ? nullptr : &ready, write ? &ready : nullptr, &failed,
                             &wait);
    if (state < 0 || (connecting && FD_ISSET(socket, &failed))) return SocketWait::Failed;
    return state > 0 ? SocketWait::Ready : SocketWait::Timeout;
#else
    // poll() has no FD_SETSIZE limit; a busy node can own many descriptors.
    pollfd entry{socket, static_cast<short>(write ? POLLOUT : POLLIN), 0};
    const int state = poll(&entry, 1, static_cast<int>(milliseconds));
    if (state < 0) return errno == EINTR ? SocketWait::Timeout : SocketWait::Failed;
    if (state == 0) return SocketWait::Timeout;
    if (connecting) {
        int error = 0;
        socklen_t size = sizeof(error);
        if (getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0)
            return SocketWait::Failed;
    }
    return SocketWait::Ready;
#endif
}

}  // namespace rm
