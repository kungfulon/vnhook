#include "libre.h"

#include <algorithm>
#include <set>
#include <vector>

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

// The code point starting at s[i], and its length in bytes (1 for a stray byte).
char32_t code_point(const std::string& s, size_t i, size_t& len) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    len = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + len > s.size()) len = 1;
    if (len == 1) return c;
    char32_t cp = c & (0xFF >> (len + 1));
    for (size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    return cp;
}

// The code point that ends just before s[i]; 0 at the start.
char32_t code_point_before(const std::string& s, size_t i) {
    if (i == 0) return 0;
    size_t j = i - 1;
    while (j > 0 && (static_cast<unsigned char>(s[j]) & 0xC0) == 0x80) --j;
    size_t len = 0;
    return code_point(s, j, len);
}

bool is_kanji(char32_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF) ||
           c == 0x3005;  // 々
}
bool is_kana(char32_t c) { return c >= 0x3041 && c <= 0x30FF; }

// Whether a one-kanji name at text[at, end) stands for the name, going by
// what is around it: 麦くん, 麦は, 麦。 but not 小麦, 健康 or 真っ白.
bool reads_as_name(const std::string& text, size_t at, size_t end) {
    if (is_kanji(code_point_before(text, at))) return false;
    if (end >= text.size()) return true;
    size_t len = 0;
    const char32_t next = code_point(text, end, len);
    if (!is_kanji(next) && !is_kana(next)) return true;  // punctuation, a space, Latin
    static const char* const kAfterName[] = {
        // honorifics and the like
        "さん", "くん", "ちゃん", "さま", "たち", "君", "様", "先輩", "先生", "殿", "達", "氏", "兄", "姉",
        // particles and copulas
        "って", "から", "まで", "より", "なら", "だ", "です", "じゃ", "は", "が", "を", "に", "の", "と", "も", "へ",
        "や", "で", "か", "よ", "ね", "ー"};
    for (const char* f : kAfterName) {
        if (text.compare(end, std::char_traits<char>::length(f), f) == 0) return true;
    }
    return false;
}

std::string error_of(int status, const std::string& body) {
    Json doc;
    std::string msg;
    if (json_parse(body, doc)) msg = doc.get_string("error");
    return "HTTP " + std::to_string(status) + (msg.empty() ? std::string() : ": " + msg);
}

} // namespace

std::map<std::string, std::string> libre_glossary(const std::map<std::string, std::string>& names,
                                                  const std::string& text, size_t limit) {
    // Longest first at each place, as LibreTranslate matches them.
    std::vector<const std::pair<const std::string, std::string>*> order;
    for (const auto& kv : names) {
        if (!kv.first.empty() && !kv.second.empty()) order.push_back(&kv);
    }
    std::stable_sort(order.begin(), order.end(), [](auto* a, auto* b) { return a->first.size() > b->first.size(); });
    std::map<std::string, std::string> out;
    std::set<std::string> unsafe;
    for (size_t i = 0; i < text.size();) {
        const std::pair<const std::string, std::string>* hit = nullptr;
        for (auto* kv : order) {
            if (text.compare(i, kv->first.size(), kv->first) == 0) {
                hit = kv;
                break;
            }
        }
        if (!hit) {
            size_t len = 0;
            code_point(text, i, len);
            i += len;
            continue;
        }
        size_t len = 0;
        const bool one_kanji = is_kanji(code_point(hit->first, 0, len)) && len == hit->first.size();
        if (one_kanji && !reads_as_name(text, i, i + hit->first.size())) unsafe.insert(hit->first);
        else out.emplace(hit->first, hit->second);
        i += hit->first.size();
    }
    for (const std::string& n : unsafe) out.erase(n);
    // Over the limit: the longest names, which say the most.
    while (out.size() > limit) {
        auto shortest = std::min_element(out.begin(), out.end(),
                                         [](const auto& a, const auto& b) { return a.first.size() < b.first.size(); });
        out.erase(shortest);
    }
    return out;
}

std::string libre_request_body(const LibreSettings& s, const std::string& text,
                               const std::map<std::string, std::string>& glossary) {
    JsonObjectWriter w;
    w.str("q", text).str("source", s.source).str("target", s.target).str("format", "text");
    if (!glossary.empty()) {
        JsonObjectWriter g;
        for (const auto& kv : glossary) g.str(kv.first.c_str(), kv.second);
        w.raw("glossary", g.text());
    }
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

bool libre_translate(const LibreSettings& s, const std::string& text,
                     const std::map<std::string, std::string>& glossary, const std::function<bool()>& should_abort,
                     std::string& out, std::string& err, bool* reached) {
    if (reached) *reached = false;
    HttpRequest req;
    if (!parse_http_url(trim_slashes(s.url) + "/translate", req.url, err)) return false;
    req.headers.emplace_back("Content-Type", "application/json");
    req.body = libre_request_body(s, text, glossary);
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
