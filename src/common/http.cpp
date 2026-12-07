#include "http.h"

#include <cctype>
#include <chrono>
#include <cstdlib>

#include "https_backend.h"
#include "net.h"

namespace vnhook {

namespace {

bool starts_with(const std::string& s, const char* prefix) {
    return s.compare(0, std::char_traits<char>::length(prefix), prefix) == 0;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

} // namespace

bool parse_http_url(const std::string& url, HttpUrl& out, std::string& err) {
    if (starts_with(url, "https://")) {
        out.tls = true;
    } else if (starts_with(url, "http://")) {
        out.tls = false;
    } else {
        err = "URL must start with http:// or https://";
        return false;
    }
    std::string rest = url.substr(out.tls ? 8 : 7);
    size_t slash = rest.find('/');
    std::string hostport = rest.substr(0, slash);
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    std::string port;
    if (!hostport.empty() && hostport[0] == '[') {  // [::1]:1234
        size_t rb = hostport.find(']');
        if (rb == std::string::npos) {
            err = "malformed IPv6 address in URL";
            return false;
        }
        out.host = hostport.substr(1, rb - 1);
        if (rb + 1 < hostport.size() && hostport[rb + 1] == ':') port = hostport.substr(rb + 2);
    } else {
        size_t colon = hostport.rfind(':');
        out.host = hostport.substr(0, colon);
        if (colon != std::string::npos) port = hostport.substr(colon + 1);
    }
    if (out.host.empty()) {
        err = "URL has no host";
        return false;
    }
    out.port = out.tls ? 443 : 80;
    if (!port.empty()) {
        char* end = nullptr;
        long p = std::strtol(port.c_str(), &end, 10);
        if (*end || p <= 0 || p > 65535) {
            err = "invalid port in URL";
            return false;
        }
        out.port = static_cast<uint16_t>(p);
    }
    return true;
}

std::string format_http_url(const HttpUrl& url) {
    const bool ipv6 = url.host.find(':') != std::string::npos;
    return std::string(url.tls ? "https://" : "http://") + (ipv6 ? "[" + url.host + "]" : url.host) + ":" +
           std::to_string(url.port) + url.path;
}

bool https_supported() { return https_available(); }

bool http_request(const HttpRequest& req, int& status,
                  const std::function<void(const char*, size_t)>& on_data,
                  const std::function<bool()>& should_abort, std::string& err) {
    using clock = std::chrono::steady_clock;
    status = 0;
    if (req.url.tls) return https_request(req, status, on_data, should_abort, err);
    net::Socket s = net::connect_tcp(req.url.host, req.url.port, err);
    if (s == net::kInvalid) return false;

    std::string head = req.method + " " + req.url.path + " HTTP/1.1\r\n";
    head += "Host: " + req.url.host + ":" + std::to_string(req.url.port) + "\r\n";
    head += "Connection: close\r\n";
    if (!req.body.empty() || req.method == "POST") head += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
    for (const auto& h : req.headers) head += h.first + ": " + h.second + "\r\n";
    head += "\r\n";
    if (!net::send_all(s, head) || !net::send_all(s, req.body)) {
        err = "failed to send request";
        net::close_socket(s);
        return false;
    }

    std::string buf;
    bool have_headers = false, chunked = false, finished = false;
    long long content_length = -1, received = 0;
    enum class Chunk { Size, Data, DataEnd } state = Chunk::Size;
    size_t chunk_left = 0;
    auto last_data = clock::now();
    std::vector<net::Socket> watch{s};
    std::vector<bool> ready;
    char tmp[8192];

    while (!finished) {
        if (should_abort && should_abort()) {
            err = "aborted";
            net::close_socket(s);
            return false;
        }
        if (net::wait_readable(watch, ready, 50) <= 0) {
            if (clock::now() - last_data > std::chrono::milliseconds(req.timeout_ms)) {
                err = "timed out waiting for the server";
                net::close_socket(s);
                return false;
            }
            continue;
        }
        int n = net::recv_some(s, tmp, sizeof(tmp));
        if (n < 0) {
            err = "connection error";
            net::close_socket(s);
            return false;
        }
        if (n == 0) break;  // server closed: end of body
        last_data = clock::now();
        buf.append(tmp, static_cast<size_t>(n));

        if (!have_headers) {
            size_t end = buf.find("\r\n\r\n");
            if (end == std::string::npos) continue;
            std::string headers = buf.substr(0, end);
            buf.erase(0, end + 4);
            size_t sp = headers.find(' ');
            status = sp == std::string::npos ? 0 : std::atoi(headers.c_str() + sp + 1);
            size_t pos = headers.find("\r\n");
            while (pos != std::string::npos) {
                size_t next = headers.find("\r\n", pos + 2);
                std::string line = headers.substr(pos + 2, next == std::string::npos ? std::string::npos : next - pos - 2);
                size_t colon = line.find(':');
                if (colon != std::string::npos) {
                    std::string k = lower(trim(line.substr(0, colon)));
                    std::string v = lower(trim(line.substr(colon + 1)));
                    if (k == "transfer-encoding" && v.find("chunked") != std::string::npos) chunked = true;
                    if (k == "content-length") content_length = std::atoll(v.c_str());
                }
                pos = next;
            }
            have_headers = true;
            if (content_length == 0) finished = true;
        }

        if (!chunked) {
            if (!buf.empty()) {
                on_data(buf.data(), buf.size());
                received += static_cast<long long>(buf.size());
                buf.clear();
            }
            if (content_length >= 0 && received >= content_length) finished = true;
            continue;
        }
        for (;;) {
            if (state == Chunk::Size) {
                size_t eol = buf.find("\r\n");
                if (eol == std::string::npos) break;
                size_t size = std::strtoul(buf.c_str(), nullptr, 16);
                buf.erase(0, eol + 2);
                if (size == 0) {
                    finished = true;
                    break;
                }
                chunk_left = size;
                state = Chunk::Data;
            } else if (state == Chunk::Data) {
                if (buf.empty()) break;
                size_t take = chunk_left < buf.size() ? chunk_left : buf.size();
                on_data(buf.data(), take);
                buf.erase(0, take);
                chunk_left -= take;
                if (chunk_left == 0) state = Chunk::DataEnd;
            } else {
                if (buf.size() < 2) break;
                buf.erase(0, 2);
                state = Chunk::Size;
            }
        }
    }
    net::close_socket(s);
    if (!have_headers) {
        err = "connection closed before a response arrived";
        return false;
    }
    return true;
}

} // namespace vnhook
