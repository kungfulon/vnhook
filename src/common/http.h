// Minimal HTTP/1.1 client (plain http only) for talking to local LLM servers.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace vnhook {

struct HttpUrl {
    std::string host;
    uint16_t port = 80;
    std::string path;  // always starts with '/'
};

// Accepts "http://host[:port][/path]". https is rejected with an explanation.
bool parse_http_url(const std::string& url, HttpUrl& out, std::string& err);

struct HttpRequest {
    std::string method = "POST";
    HttpUrl url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeout_ms = 120000;  // maximum silence while waiting for data
};

// Sends the request and streams the (de-chunked) response body to `on_data`.
// `should_abort` is polled roughly every 50 ms; returning true drops the
// connection and makes the call fail with err = "aborted".
bool http_request(const HttpRequest& req, int& status,
                  const std::function<void(const char*, size_t)>& on_data,
                  const std::function<bool()>& should_abort, std::string& err);

} // namespace vnhook
