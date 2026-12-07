// https:// via WinHTTP (part of Windows; also implemented by Wine).
//
// WinHTTP's synchronous calls block, so a worker thread does the network I/O
// and hands body data to the calling thread, which polls `should_abort` every
// 50 ms. Aborting closes the request handle, which cancels the worker's
// pending call.
#include "https_backend.h"

#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace vnhook {

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string describe(DWORD code) {
    switch (code) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "cannot resolve the server name";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "cannot connect to the server";
    case ERROR_WINHTTP_TIMEOUT: return "timed out waiting for the server";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS handshake or certificate check failed";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "connection error";
    default: return "WinHTTP error " + std::to_string(code);
    }
}

struct Shared {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::string> chunks;
    bool done = false;
    int status = 0;
    DWORD error = 0;  // first WinHTTP failure, 0 if none
};

void run(HINTERNET request, const HttpRequest& req, const std::wstring& headers, Shared& sh) {
    auto fail = [&](DWORD code) {
        std::lock_guard<std::mutex> lock(sh.mu);
        if (!sh.error) sh.error = code;
    };
    void* body = req.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(req.body.data());
    const DWORD len = static_cast<DWORD>(req.body.size());
    if (!WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            static_cast<DWORD>(-1L), body, len, len, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        fail(GetLastError());
    } else {
        DWORD code = 0, size = sizeof(code);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &code, &size, WINHTTP_NO_HEADER_INDEX);
        {
            std::lock_guard<std::mutex> lock(sh.mu);
            sh.status = static_cast<int>(code);
        }
        // Ask what has arrived before reading: a synchronous WinHttpReadData
        // otherwise waits for its whole buffer, which defeats streaming.
        char buf[16384];
        for (;;) {
            DWORD avail = 0, got = 0;
            if (!WinHttpQueryDataAvailable(request, &avail)) {
                fail(GetLastError());
                break;
            }
            if (avail == 0) break;  // end of body
            if (!WinHttpReadData(request, buf, avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf)), &got)) {
                fail(GetLastError());
                break;
            }
            if (got == 0) break;
            std::lock_guard<std::mutex> lock(sh.mu);
            sh.chunks.emplace_back(buf, got);
            sh.cv.notify_one();
        }
    }
    std::lock_guard<std::mutex> lock(sh.mu);
    sh.done = true;
    sh.cv.notify_one();
}

} // namespace

bool https_available() { return true; }

bool https_request(const HttpRequest& req, int& status,
                   const std::function<void(const char*, size_t)>& on_data,
                   const std::function<bool()>& should_abort, std::string& err) {
    status = 0;
    HINTERNET session = WinHttpOpen(L"vnhook-translate", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        err = "https: " + describe(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session, 0, req.timeout_ms, req.timeout_ms, req.timeout_ms);
    HINTERNET connection = WinHttpConnect(session, widen(req.url.host).c_str(), req.url.port, 0);
    HINTERNET request =
        connection ? WinHttpOpenRequest(connection, widen(req.method).c_str(), widen(req.url.path).c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                   : nullptr;
    if (!request) {
        err = "https: " + describe(GetLastError());
        if (connection) WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return false;
    }

    std::wstring headers;
    for (const auto& h : req.headers) headers += widen(h.first + ": " + h.second) + L"\r\n";

    Shared sh;
    std::thread worker(run, request, std::cref(req), std::cref(headers), std::ref(sh));
    bool aborted = false;
    for (;;) {
        std::deque<std::string> ready;
        bool done;
        {
            std::unique_lock<std::mutex> lock(sh.mu);
            sh.cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return sh.done || !sh.chunks.empty(); });
            ready.swap(sh.chunks);
            done = sh.done;
            status = sh.status;
        }
        for (const auto& c : ready) on_data(c.data(), c.size());
        if (done) break;
        if (should_abort && should_abort()) {
            aborted = true;
            WinHttpCloseHandle(request);  // cancels the worker's blocking call
            request = nullptr;
            break;
        }
    }
    worker.join();
    if (request) WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);

    if (aborted) {
        err = "aborted";
        return false;
    }
    if (sh.error) {
        err = "https: " + describe(sh.error);
        return false;
    }
    if (status == 0) {
        err = "connection closed before a response arrived";
        return false;
    }
    return true;
}

} // namespace vnhook
