#include "net/tcp.h"

#include <algorithm>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace offroad::net {

namespace {

#ifdef _WIN32
using Handle = SOCKET;
constexpr Handle kBad = INVALID_SOCKET;
constexpr int kNoSignal = 0;
void shut(Handle h) { closesocket(h); }
bool must_wait() {
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
}
void no_blocking(Handle h) {
    u_long on = 1;
    ioctlsocket(h, FIONBIO, &on);
}
// Something can be read, or written: 1. Not within 20 ms: 0. The connection failed: -1.
int ready(Handle h, bool write) {
    WSAPOLLFD p{h, SHORT(write ? POLLWRNORM : POLLRDNORM), 0};
    if (WSAPoll(&p, 1, 20) <= 0) return 0;
    return write && (p.revents & (POLLERR | POLLHUP)) ? -1 : 1;
}
#else
using Handle = int;
constexpr Handle kBad = -1;
#ifdef MSG_NOSIGNAL
constexpr int kNoSignal = MSG_NOSIGNAL;
#else
constexpr int kNoSignal = 0;
#endif
void shut(Handle h) { ::close(h); }
bool must_wait() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS; }
void no_blocking(Handle h) { fcntl(h, F_SETFL, fcntl(h, F_GETFL, 0) | O_NONBLOCK); }
int ready(Handle h, bool write) {
    pollfd p{h, short(write ? POLLOUT : POLLIN), 0};
    if (::poll(&p, 1, 20) <= 0) return 0;
    return write && (p.revents & (POLLERR | POLLHUP)) ? -1 : 1;
}
#endif

struct Socket {
    Handle h = kBad;
    ~Socket() { if (h != kBad) shut(h); }
};

} // namespace

bool tcp_ask(const Address& to, const std::string& request, std::size_t most,
             const std::function<bool(const std::string&, bool)>& done, const std::function<bool()>& give_up) {
    Socket s;
    s.h = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s.h == kBad) return false;
    no_blocking(s.h);
    if (connect(s.h, reinterpret_cast<const sockaddr*>(to.storage), socklen_t(to.length)) != 0 && !must_wait()) return false;
    for (std::size_t sent = 0; sent < request.size();) {
        if (give_up()) return false;
        const int r = ready(s.h, true);
        if (r < 0) return false;
        if (r == 0) continue;
        const auto n = send(s.h, request.data() + sent, int(request.size() - sent), kNoSignal);
        if (n > 0) sent += std::size_t(n);
        else if (!must_wait()) return false;
    }
    std::string got;
    char b[4096];
    while (!give_up()) {
        if (ready(s.h, false) == 0) continue;
        const auto n = recv(s.h, b, int(sizeof b), 0);
        if (n < 0) {
            if (must_wait()) continue;
            return done(got, true);
        }
        if (n > 0) got.append(b, std::size_t(n));
        if (got.size() > most) return false;
        if (done(got, n == 0)) return true;
        if (n == 0) return false;
    }
    return false;
}

} // namespace offroad::net
