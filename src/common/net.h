// Minimal blocking TCP helpers over Winsock or BSD sockets.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vnhook::net {

using Socket = intptr_t;
constexpr Socket kInvalid = -1;

bool startup();  // WSAStartup on Windows, no-op elsewhere
void cleanup();

Socket listen_tcp(const std::string& host, uint16_t port, std::string& err);
Socket accept_client(Socket listener);
// `host` may be a name ("localhost") or an IPv4/IPv6 literal.
Socket connect_tcp(const std::string& host, uint16_t port, std::string& err);
void close_socket(Socket s);

bool send_all(Socket s, const char* data, size_t len);
inline bool send_all(Socket s, const std::string& d) { return send_all(s, d.data(), d.size()); }
// >0: bytes read, 0: orderly close, <0: error.
int recv_some(Socket s, char* buf, size_t len);

// Waits until any socket is readable. `ready[i]` mirrors `socks[i]`.
// Returns the number of ready sockets, 0 on timeout, -1 on error.
int wait_readable(const std::vector<Socket>& socks, std::vector<bool>& ready, int timeout_ms);

} // namespace vnhook::net
