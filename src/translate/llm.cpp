#include "llm.h"

#include <cctype>
#include <chrono>

#include "../common/http.h"
#include "../common/json.h"

namespace vnhook {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string error_message(const Json& doc) {
    const Json* e = doc.get("error");
    if (!e) return std::string();
    if (e->kind == Json::String) return e->s;
    return e->get_string("message", "unknown error");
}

// Text of choices[0].delta.content (streaming) or .message.content.
bool choice_content(const Json& doc, std::string& text) {
    const Json* choices = doc.get("choices");
    if (!choices || choices->kind != Json::Array || choices->items.empty()) return false;
    const Json& c = choices->items[0];
    for (const char* field : {"delta", "message"}) {
        const Json* m = c.get(field);
        if (!m) continue;
        const Json* content = m->get("content");
        if (content && content->kind == Json::String) {
            text = content->s;
            return true;
        }
    }
    return false;
}

} // namespace

bool llm_chat(const LlmSettings& s, const std::vector<ChatMessage>& messages,
              const std::function<void(const std::string&)>& on_text,
              const std::function<bool()>& should_abort, std::string& out, std::string& err, LlmStats* stats) {
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    auto ms_since_start = [&] {
        return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count());
    };
    LlmStats local;
    LlmStats& st = stats ? *stats : local;
    st = LlmStats();
    out.clear();
    HttpRequest req;
    std::string base = s.api_base;
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!parse_http_url(base + "/chat/completions", req.url, err)) return false;
    req.timeout_ms = s.timeout_ms;
    req.headers.emplace_back("Content-Type", "application/json");
    req.headers.emplace_back("Accept", "text/event-stream");
    if (!s.api_key.empty()) req.headers.emplace_back("Authorization", "Bearer " + s.api_key);

    std::string msgs = "[";
    for (size_t i = 0; i < messages.size(); ++i) {
        if (i) msgs += ',';
        msgs += JsonObjectWriter().str("role", messages[i].role).str("content", messages[i].content).text();
    }
    msgs += "]";
    JsonObjectWriter body;
    body.str("model", s.model)
        .raw("messages", msgs)
        .real("temperature", s.temperature)
        .real("top_p", s.top_p)
        .num("max_tokens", s.max_tokens)
        .boolean("stream", true)
        .raw("stream_options", "{\"include_usage\":true}");
    if (s.top_k > 0) body.num("top_k", s.top_k);
    if (s.repeat_penalty > 0) body.real("repeat_penalty", s.repeat_penalty);
    if (!s.stop.empty()) {
        std::string stop = "[";
        for (size_t i = 0; i < s.stop.size(); ++i) {
            if (i) stop += ',';
            json_escape(stop, s.stop[i]);
        }
        body.raw("stop", stop + "]");
    }
    req.body = body.text();

    std::string pending, whole;
    std::string stream_error;
    bool done = false;
    auto on_data = [&](const char* data, size_t n) {
        whole.append(data, n);
        pending.append(data, n);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = trim(pending.substr(0, nl));
            pending.erase(0, nl + 1);
            if (line.compare(0, 5, "data:") != 0) continue;
            std::string payload = trim(line.substr(5));
            if (payload == "[DONE]") {
                done = true;
                continue;
            }
            Json doc;
            if (!json_parse(payload, doc)) continue;
            if (const Json* usage = doc.get("usage")) {
                st.prompt_tokens = static_cast<int>(usage->get_number("prompt_tokens", -1));
                st.completion_tokens = static_cast<int>(usage->get_number("completion_tokens", -1));
            }
            std::string piece;
            if (choice_content(doc, piece)) {
                if (st.first_token_ms < 0 && !piece.empty()) st.first_token_ms = ms_since_start();
                out += piece;
                if (on_text) on_text(out);
            } else if (!error_message(doc).empty()) {
                stream_error = error_message(doc);
            }
        }
    };

    int status = 0;
    const bool sent = http_request(req, status, on_data, should_abort, err);
    st.total_ms = ms_since_start();
    if (!sent) return false;
    if (status != 200) {
        Json doc;
        std::string msg = json_parse(trim(whole), doc) ? error_message(doc) : trim(whole).substr(0, 200);
        err = "HTTP " + std::to_string(status) + (msg.empty() ? "" : ": " + msg);
        return false;
    }
    if (out.empty() && !done) {
        // Server ignored "stream": a plain JSON completion.
        Json doc;
        if (json_parse(trim(whole), doc)) choice_content(doc, out);
    }
    if (!stream_error.empty() && out.empty()) {
        err = stream_error;
        return false;
    }
    return true;
}

bool llm_list_models(const LlmSettings& s, std::vector<std::string>& ids, std::string& err) {
    HttpRequest req;
    std::string base = s.api_base;
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!parse_http_url(base + "/models", req.url, err)) return false;
    req.method = "GET";
    req.timeout_ms = 10000;
    if (!s.api_key.empty()) req.headers.emplace_back("Authorization", "Bearer " + s.api_key);
    std::string body;
    int status = 0;
    if (!http_request(req, status, [&](const char* d, size_t n) { body.append(d, n); }, nullptr, err)) return false;
    Json doc;
    bool parsed = json_parse(trim(body), doc);
    if (status != 200) {
        std::string msg = parsed ? error_message(doc) : std::string();
        err = "HTTP " + std::to_string(status) + (msg.empty() ? "" : ": " + msg);
        return false;
    }
    const Json* data = parsed ? doc.get("data") : nullptr;
    if (data && data->kind == Json::Array) {
        for (const Json& m : data->items) ids.push_back(m.get_string("id"));
    }
    return true;
}

} // namespace vnhook
