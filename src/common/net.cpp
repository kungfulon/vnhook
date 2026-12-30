#include "net.h"

#include <cctype>
#include <cstring>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using sock_t = SOCKET;
using socklen = int;
static int last_error() { return WSAGetLastError(); }
static void close_native(sock_t s) { closesocket(s); }
#else
#  include <arpa/inet.h>
#  include <cerrno>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
using sock_t = int;
using socklen = socklen_t;
static int last_error() { return errno; }
static void close_native(sock_t s) { ::close(s); }
#endif

namespace vnhook::net {

namespace {

sock_t native(Socket s) { return static_cast<sock_t>(s); }

Socket wrap(sock_t s) {
#ifdef _WIN32
    return s == INVALID_SOCKET ? kInvalid : static_cast<Socket>(s);
#else
    return s < 0 ? kInvalid : static_cast<Socket>(s);
#endif
}

bool make_addr(const std::string& host, uint16_t port, sockaddr_in& addr, std::string& err) {
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        err = "invalid IPv4 address: " + host;
        return false;
    }
    return true;
}

void no_delay(sock_t s) {
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
}

} // namespace

bool startup() {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    return true;
#endif
}

void cleanup() {
#ifdef _WIN32
    WSACleanup();
#endif
}

Socket listen_tcp(const std::string& host, uint16_t port, std::string& err) {
    sockaddr_in addr;
    if (!make_addr(host, port, addr, err)) return kInvalid;
    Socket s = wrap(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (s == kInvalid) {
        err = "socket() failed: " + std::to_string(last_error());
        return kInvalid;
    }
#ifndef _WIN32
    // On Windows SO_REUSEADDR would let a second listener steal the port.
    int one = 1;
    setsockopt(native(s), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
    if (bind(native(s), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        err = "bind(" + host + ":" + std::to_string(port) + ") failed: " + std::to_string(last_error());
        close_native(native(s));
        return kInvalid;
    }
    if (listen(native(s), 8) != 0) {
        err = "listen() failed: " + std::to_string(last_error());
        close_native(native(s));
        return kInvalid;
    }
    return s;
}

Socket accept_client(Socket listener) {
    Socket s = wrap(accept(native(listener), nullptr, nullptr));
    if (s != kInvalid) no_delay(native(s));
    return s;
}

Socket connect_tcp(const std::string& host, uint16_t port, std::string& err) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* list = nullptr;
    const std::string service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &list) != 0 || !list) {
        err = "cannot resolve " + host;
        return kInvalid;
    }
    Socket result = kInvalid;
    err = "connect(" + host + ":" + service + ") failed";
    for (addrinfo* ai = list; ai && result == kInvalid; ai = ai->ai_next) {
        Socket s = wrap(socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
        if (s == kInvalid) continue;
        if (connect(native(s), ai->ai_addr, static_cast<socklen>(ai->ai_addrlen)) == 0) {
            no_delay(native(s));
            result = s;
        } else {
            err = "connect(" + host + ":" + service + ") failed: " + std::to_string(last_error());
            close_native(native(s));
        }
    }
    freeaddrinfo(list);
    return result;
}

void close_socket(Socket s) {
    if (s != kInvalid) close_native(native(s));
}

bool is_loopback(const std::string& host) {
    std::string h = host;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h == "localhost" || h == "::1" || h.compare(0, 4, "127.") == 0;
}

std::string local_address_towards(const std::string& host, uint16_t port) {
    std::string err;
    Socket s = connect_tcp(host, port, err);
    if (s == kInvalid) return std::string();
    sockaddr_storage addr;
    std::memset(&addr, 0, sizeof(addr));
    socklen len = sizeof(addr);
    char text[INET_ADDRSTRLEN] = "";
    if (getsockname(native(s), reinterpret_cast<sockaddr*>(&addr), &len) == 0 && addr.ss_family == AF_INET)
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(&addr)->sin_addr, text, sizeof(text));
    close_socket(s);
    return text;
}

bool send_all(Socket s, const char* data, size_t len) {
    while (len > 0) {
        int chunk = len > 0x10000 ? 0x10000 : static_cast<int>(len);
#ifdef MSG_NOSIGNAL
        int n = send(native(s), data, chunk, MSG_NOSIGNAL);
#else
        int n = send(native(s), data, chunk, 0);
#endif
        if (n <= 0) return false;
        data += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

int recv_some(Socket s, char* buf, size_t len) {
    int chunk = len > 0x10000 ? 0x10000 : static_cast<int>(len);
    return recv(native(s), buf, chunk, 0);
}

int wait_readable(const std::vector<Socket>& socks, std::vector<bool>& ready, int timeout_ms) {
    ready.assign(socks.size(), false);
    fd_set rd;
    FD_ZERO(&rd);
    sock_t maxfd = 0;
    for (Socket s : socks) {
        FD_SET(native(s), &rd);
        if (native(s) > maxfd) maxfd = native(s);
    }
    timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int n = select(static_cast<int>(maxfd + 1), &rd, nullptr, nullptr, &tv);
    if (n <= 0) return n < 0 ? -1 : 0;
    for (size_t i = 0; i < socks.size(); ++i) ready[i] = FD_ISSET(native(socks[i]), &rd) != 0;
    return n;
}

} // namespace vnhook::net
