// TLS transport for http_request(). Exactly one implementation is linked:
//   https_winhttp.cpp      Windows (WinHTTP, part of the OS)
//   https_curl.cpp         macOS / Linux (libcurl)
//   https_unavailable.cpp  builds without libcurl: https:// fails with an explanation
#pragma once

#include "http.h"

namespace vnhook {

bool https_available();

// Same contract as http_request() for a URL with tls = true: the response body
// (already de-chunked) goes to `on_data` on the calling thread, `should_abort`
// is polled about every 50 ms, and `timeout_ms` bounds silence from the server.
bool https_request(const HttpRequest& req, int& status,
                   const std::function<void(const char*, size_t)>& on_data,
                   const std::function<bool()>& should_abort, std::string& err);

} // namespace vnhook
