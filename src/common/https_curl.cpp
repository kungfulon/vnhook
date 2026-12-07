// https:// via libcurl (macOS ships it in the SDK; Linux: libcurl4-openssl-dev
// or equivalent). The multi interface lets us poll `should_abort` every 50 ms
// instead of waiting for libcurl's once-a-second progress callback.
#include "https_backend.h"

#include <curl/curl.h>

#include <chrono>
#include <mutex>

namespace vnhook {

namespace {

using clock = std::chrono::steady_clock;

struct Transfer {
    const std::function<void(const char*, size_t)>* on_data;
    clock::time_point last_data;
};

size_t on_body(char* data, size_t size, size_t count, void* user) {
    auto* t = static_cast<Transfer*>(user);
    const size_t n = size * count;
    t->last_data = clock::now();
    (*t->on_data)(data, n);
    return n;
}

void global_init() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

} // namespace

bool https_available() { return true; }

bool https_request(const HttpRequest& req, int& status,
                   const std::function<void(const char*, size_t)>& on_data,
                   const std::function<bool()>& should_abort, std::string& err) {
    status = 0;
    global_init();
    CURL* easy = curl_easy_init();
    CURLM* multi = curl_multi_init();
    if (!easy || !multi) {
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
        err = "cannot initialise libcurl";
        return false;
    }

    const std::string url = format_http_url(req.url);
    curl_slist* headers = nullptr;
    for (const auto& h : req.headers) headers = curl_slist_append(headers, (h.first + ": " + h.second).c_str());
    headers = curl_slist_append(headers, "Expect:");  // no 100-continue round trip

    Transfer t{&on_data, clock::now()};
    char errbuf[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &t);
    curl_easy_setopt(easy, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(req.timeout_ms));
    if (req.method == "POST") {
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, req.body.data());
        curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req.body.size()));
    } else if (req.method == "GET") {
        curl_easy_setopt(easy, CURLOPT_HTTPGET, 1L);
    } else {
        curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, req.method.c_str());
        if (!req.body.empty()) {
            curl_easy_setopt(easy, CURLOPT_POSTFIELDS, req.body.data());
            curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req.body.size()));
        }
    }
    curl_multi_add_handle(multi, easy);

    enum class End { Done, Aborted, TimedOut, MultiError } end = End::Done;
    int running = 1;
    while (running) {
        if (curl_multi_perform(multi, &running) != CURLM_OK) {
            end = End::MultiError;
            break;
        }
        if (!running) break;
        if (should_abort && should_abort()) {
            end = End::Aborted;
            break;
        }
        if (clock::now() - t.last_data > std::chrono::milliseconds(req.timeout_ms)) {
            end = End::TimedOut;
            break;
        }
        curl_multi_poll(multi, nullptr, 0, 50, nullptr);
    }

    CURLcode result = CURLE_OK;
    int left = 0;
    while (CURLMsg* msg = curl_multi_info_read(multi, &left)) {
        if (msg->msg == CURLMSG_DONE) result = msg->data.result;
    }
    long code = 0;
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
    status = static_cast<int>(code);

    curl_multi_remove_handle(multi, easy);
    curl_easy_cleanup(easy);
    curl_multi_cleanup(multi);
    curl_slist_free_all(headers);

    switch (end) {
    case End::Aborted: err = "aborted"; return false;
    case End::TimedOut: err = "timed out waiting for the server"; return false;
    case End::MultiError: err = "libcurl transfer error"; return false;
    case End::Done: break;
    }
    if (result != CURLE_OK) {
        err = std::string("https: ") + (errbuf[0] ? errbuf : curl_easy_strerror(result));
        return false;
    }
    if (status == 0) {
        err = "connection closed before a response arrived";
        return false;
    }
    return true;
}

} // namespace vnhook
