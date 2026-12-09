#include "libre.h"

#include "../common/http.h"
#include "../common/json.h"

namespace vnhook {

namespace {

std::string trim_slashes(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

bool get(const LibreSettings& s, const std::string& path, int& status, std::string& body, std::string& err) {
    HttpRequest req;
    req.method = "GET";
    req.timeout_ms = 10000;
    if (!parse_http_url(trim_slashes(s.url) + path, req.url, err)) return false;
    return http_request(req, status, [&](const char* d, size_t n) { body.append(d, n); }, nullptr, err);
}

std::string error_of(int status, const std::string& body) {
    Json doc;
    std::string msg;
    if (json_parse(body, doc)) msg = doc.get_string("error");
    return "HTTP " + std::to_string(status) + (msg.empty() ? std::string() : ": " + msg);
}

} // namespace

std::string libre_request_body(const LibreSettings& s, const std::string& text) {
    JsonObjectWriter w;
    w.str("q", text).str("source", s.source).str("target", s.target).str("format", "text");
    if (!s.api_key.empty()) w.str("api_key", s.api_key);
    return w.text();
}

bool libre_parse_translation(int status, const std::string& body, std::string& out, std::string& err) {
    if (status != 200) {
        err = error_of(status, body);
        return false;
    }
    Json doc;
    const Json* t = json_parse(body, doc) ? doc.get("translatedText") : nullptr;
    if (!t || t->kind != Json::String) {
        err = "LibreTranslate's answer has no translatedText";
        return false;
    }
    out = t->s;
    return true;
}

bool libre_translate(const LibreSettings& s, const std::string& text, const std::function<bool()>& should_abort,
                     std::string& out, std::string& err, bool* reached) {
    if (reached) *reached = false;
    HttpRequest req;
    if (!parse_http_url(trim_slashes(s.url) + "/translate", req.url, err)) return false;
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = libre_request_body(s, text);
    req.timeout_ms = s.timeout_ms;
    std::string body;
    int status = 0;
    const bool ok = http_request(req, status, [&](const char* d, size_t n) { body.append(d, n); }, should_abort, err);
    if (status != 0 && reached) *reached = true;
    if (!ok) return false;
    return libre_parse_translation(status, body, out, err);
}

bool libre_check(const LibreSettings& s, bool& has_pair, std::string& err, bool* reached) {
    has_pair = false;
    if (reached) *reached = false;
    int status = 0;
    std::string body;
    const bool ok = get(s, "/languages", status, body, err);
    if (status != 0 && reached) *reached = true;
    if (!ok) return false;
    if (status != 200) {
        err = error_of(status, body);
        return false;
    }
    Json doc;
    if (!json_parse(body, doc) || doc.kind != Json::Array) {
        err = "LibreTranslate's language list isn't JSON";
        return false;
    }
    for (const Json& lang : doc.items) {
        if (lang.get_string("code") != s.source) continue;
        const Json* targets = lang.get("targets");
        if (!targets || targets->kind != Json::Array) continue;
        for (const Json& t : targets->items) {
            if (t.kind == Json::String && t.s == s.target) has_pair = true;
        }
    }
    return true;
}

} // namespace vnhook
