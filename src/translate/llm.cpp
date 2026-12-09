#include "llm.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>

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

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string& s, const std::string& prefix) { return s.compare(0, prefix.size(), prefix) == 0; }

// The "error" of an error response: {"error": {...}}, or Google's
// [{"error": {...}}], which Gemini's OpenAI-compatible API sends.
const Json* error_object(const Json& doc) {
    if (doc.kind == Json::Array) return doc.items.empty() ? nullptr : doc.items[0].get("error");
    return doc.get("error");
}

std::string error_message(const Json& doc) {
    const Json* e = error_object(doc);
    if (!e) return std::string();
    if (e->kind == Json::String) return e->s;
    return e->get_string("message", "unknown error");
}

// Text of choices[0].delta.content (streaming) or .message.content, and its
// finish_reason when present.
bool choice_content(const Json& doc, std::string& text, std::string& finish) {
    const Json* choices = doc.get("choices");
    if (!choices || choices->kind != Json::Array || choices->items.empty()) return false;
    const Json& c = choices->items[0];
    const std::string f = c.get_string("finish_reason");
    if (!f.empty()) finish = f;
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

// ---- request adjustments learned from server errors -------------------------

struct Compat {
    bool completion_tokens = false;  // max_completion_tokens instead of max_tokens
    bool no_temperature = false, no_top_p = false, no_top_k = false, no_repeat_penalty = false;
    bool no_stop = false, no_stream = false, no_stream_options = false, no_reasoning_effort = false;
    std::string effort;  // replaces the configured reasoning_effort
    std::vector<std::string> rejected_efforts;  // values the model refused, without saying which it takes
    bool reasoning_in_limit = false;  // hidden reasoning counts against max_tokens as well
};

std::mutex g_compat_mu;
std::map<std::string, Compat> g_compat;

std::string compat_key(const LlmSettings& s) { return s.api_base + "\n" + s.model; }

// OpenAI reasoning models (gpt-5 and later: gpt-5.x, gpt-6-luna, ...; o1/o3/o4)
// never accept max_tokens or stop; starting with the right fields saves two
// failed requests on the first line.
bool openai_reasoning_model(std::string model) {
    model = lower(model);
    if (starts_with(model, "openai/")) model.erase(0, 7);
    if (starts_with(model, "gpt-")) {
        size_t i = 4, major = 0;
        while (i < model.size() && std::isdigit(static_cast<unsigned char>(model[i])))
            major = major * 10 + static_cast<size_t>(model[i++] - '0');
        if (i > 4 && major >= 5) return true;
    }
    for (const char* o : {"o1", "o3", "o4"}) {
        if (starts_with(model, o) && (model.size() == 2 || model[2] == '-')) return true;
    }
    return false;
}

// Gemini counts its thinking against max_tokens, which it takes as it is: with
// the model's default thinking, 40 tokens were all spent before any answer.
bool gemini_model(const std::string& model) { return lower(model).find("gemini") != std::string::npos; }

Compat load_compat(const LlmSettings& s) {
    std::lock_guard<std::mutex> lock(g_compat_mu);
    auto it = g_compat.find(compat_key(s));
    if (it != g_compat.end()) return it->second;
    Compat c;
    if (openai_reasoning_model(s.model)) c.completion_tokens = c.no_stop = c.reasoning_in_limit = true;
    if (gemini_model(s.model)) c.reasoning_in_limit = true;
    g_compat.emplace(compat_key(s), c);
    return c;
}

void save_compat(const LlmSettings& s, const Compat& c) {
    std::lock_guard<std::mutex> lock(g_compat_mu);
    g_compat[compat_key(s)] = c;
}

// 'a', 'b' and 'c' after "Supported values are:" in an OpenAI error message.
std::vector<std::string> supported_values(const std::string& msg) {
    std::vector<std::string> out;
    size_t pos = msg.find("upported values are");
    while (pos != std::string::npos) {
        size_t open = msg.find('\'', pos);
        if (open == std::string::npos) break;
        size_t close = msg.find('\'', open + 1);
        if (close == std::string::npos) break;
        out.push_back(msg.substr(open + 1, close - open - 1));
        pos = close + 1;
    }
    return out;
}

// The request fields a 400 error complains about: error.param, the name in
// "Unsupported parameter: 'x'", the list in "Unrecognized request
// argument(s) supplied: x, y" (OpenAI names every unknown field at once), or
// Google's 'Unknown name "x": Cannot find field.', one line per field.
std::vector<std::string> rejected_fields(const Json& error) {
    std::string param = error.get_string("param");
    if (!param.empty()) return {param};
    const std::string msg = error.get_string("message");
    std::vector<std::string> unknown;
    for (size_t at = msg.find("Unknown name \""); at != std::string::npos; at = msg.find("Unknown name \"", at + 1)) {
        const size_t open = at + 13, close = msg.find('"', open + 1);
        if (close != std::string::npos) unknown.push_back(msg.substr(open + 1, close - open - 1));
    }
    if (!unknown.empty()) return unknown;
    if (msg.find("nsupported") != std::string::npos) {
        size_t open = msg.find('\'');
        size_t close = open == std::string::npos ? open : msg.find('\'', open + 1);
        if (close != std::string::npos) return {msg.substr(open + 1, close - open - 1)};
    }
    std::vector<std::string> fields;
    size_t at = msg.find("supplied:");
    if (at != std::string::npos && msg.find("nrecognized request argument") != std::string::npos) {
        std::string word;
        for (size_t i = at + 9; i <= msg.size(); ++i) {
            const char ch = i < msg.size() ? msg[i] : ',';
            if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_') {
                word += ch;
            } else if (!word.empty()) {
                fields.push_back(word);
                word.clear();
                if (ch != ',' && ch != ' ') break;  // end of the list
            }
        }
    }
    return fields;
}

std::string effective_effort(const LlmSettings& s, const Compat& c) {
    if (c.no_reasoning_effort) return std::string();
    return c.effort.empty() ? s.reasoning_effort : c.effort;
}

// Adjusts `c` for one rejected field. False if there is nothing (new) to change.
bool adapt_field(Compat& c, const LlmSettings& s, const Json& error, const std::string& field, std::string& note) {
    auto flag = [&](bool& f, const std::string& what) {
        if (f) return false;
        f = true;
        note = what;
        return true;
    };
    if (field == "max_tokens") {
        if (c.completion_tokens) return false;
        c.completion_tokens = true;
        note = "max_tokens -> max_completion_tokens";
        return true;
    }
    if (field == "max_completion_tokens") {
        if (!c.completion_tokens) return false;
        c.completion_tokens = false;
        note = "max_completion_tokens -> max_tokens";
        return true;
    }
    if (field == "temperature") return flag(c.no_temperature, "temperature dropped");
    if (field == "top_p") return flag(c.no_top_p, "top_p dropped");
    if (field == "top_k") return flag(c.no_top_k, "top_k dropped");
    if (field == "repeat_penalty") return flag(c.no_repeat_penalty, "repeat_penalty dropped");
    if (field == "stop") return flag(c.no_stop, "stop dropped");
    if (field == "stream_options") return flag(c.no_stream_options, "stream_options dropped");
    if (field == "stream") return flag(c.no_stream, "streaming off");
    if (field == "reasoning_effort") {
        const std::vector<std::string> values = supported_values(error.get_string("message"));
        if (!values.empty() && values[0] != effective_effort(s, c)) {
            c.effort = values[0];  // OpenAI lists them from lowest to highest
            note = "reasoning_effort -> " + values[0];
            return true;
        }
        return flag(c.no_reasoning_effort, "reasoning_effort dropped");
    }
    return false;
}

// Gemini refuses a reasoning_effort its model doesn't take without naming the
// field or the values it does take: "Thinking level MINIMAL is not supported
// for this model.", or for gemma-4-31b-it "Thinking budget is not supported
// for this model." ("none") and "Thinking level is not supported for this
// model." ("low"), or, for "none" on a model that always thinks, only
// "Request contains an invalid argument.".
bool effort_value_rejected(const Json& error, const std::string& effort) {
    if (effort.empty()) return false;
    const std::string msg = error.get_string("message");
    if ((msg.find("hinking level") != std::string::npos || msg.find("hinking budget") != std::string::npos) &&
        msg.find("not supported") != std::string::npos)
        return true;
    return effort == "none" && msg == "Request contains an invalid argument.";
}

// Moves on to the lowest effort not yet refused, as for OpenAI's list of
// supported values; without one left, the field is dropped.
bool next_effort(Compat& c, const LlmSettings& s, std::string& note) {
    c.rejected_efforts.push_back(effective_effort(s, c));
    for (const char* e : {"none", "minimal", "low", "medium", "high"}) {
        if (std::find(c.rejected_efforts.begin(), c.rejected_efforts.end(), e) != c.rejected_efforts.end()) continue;
        c.effort = e;
        note = std::string("reasoning_effort -> ") + e;
        return true;
    }
    c.no_reasoning_effort = true;
    note = "reasoning_effort dropped";
    return true;
}

// Adjusts `c` for a 400 response. False if the error names nothing we can
// change (or nothing new), so the caller reports it instead of retrying.
bool adapt(Compat& c, const LlmSettings& s, const Json& doc, std::string& note) {
    const Json* e = error_object(doc);
    if (!e || e->kind != Json::Object) return false;
    if (effort_value_rejected(*e, effective_effort(s, c))) return next_effort(c, s, note);
    bool changed = false;
    for (const std::string& field : rejected_fields(*e)) {
        std::string one;
        if (!adapt_field(c, s, *e, field, one)) continue;
        note += (note.empty() ? "" : ", ") + one;
        changed = true;
    }
    return changed;
}

std::string build_body(const LlmSettings& s, const Compat& c, const std::vector<ChatMessage>& messages) {
    std::string msgs = "[";
    for (size_t i = 0; i < messages.size(); ++i) {
        if (i) msgs += ',';
        msgs += JsonObjectWriter().str("role", messages[i].role).str("content", messages[i].content).text();
    }
    msgs += "]";
    const std::string effort = effective_effort(s, c);
    int limit = s.max_tokens;
    // Reasoning tokens count against the limit (max_completion_tokens, or
    // Gemini's max_tokens): leave room for them, or a short limit (speaker
    // labels) ends before any visible text.
    if ((c.completion_tokens || c.reasoning_in_limit) && effort != "none" && effort != "minimal")
        limit += s.reasoning_budget;

    JsonObjectWriter body;
    body.str("model", s.model).raw("messages", msgs);
    if (!c.no_temperature) body.real("temperature", s.temperature);
    if (!c.no_top_p) body.real("top_p", s.top_p);
    body.num(c.completion_tokens ? "max_completion_tokens" : "max_tokens", limit);
    if (!c.no_stream) {
        body.boolean("stream", true);
        if (!c.no_stream_options) body.raw("stream_options", "{\"include_usage\":true}");
    }
    if (!effort.empty()) body.str("reasoning_effort", effort);
    if (s.top_k > 0 && !c.no_top_k) body.num("top_k", s.top_k);
    if (s.repeat_penalty > 0 && !c.no_repeat_penalty) body.real("repeat_penalty", s.repeat_penalty);
    if (!s.stop.empty() && !c.no_stop) {
        std::string stop = "[";
        for (size_t i = 0; i < s.stop.size(); ++i) {
            if (i) stop += ',';
            json_escape(stop, s.stop[i]);
        }
        body.raw("stop", stop + "]");
    }
    return body.text();
}

} // namespace

void llm_reset_adjustments() {
    std::lock_guard<std::mutex> lock(g_compat_mu);
    g_compat.clear();
}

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

    Compat compat = load_compat(s);
    // Each retry fixes one rejected field; a handful covers every known model.
    for (int attempt = 0; attempt < 8; ++attempt) {
        req.body = build_body(s, compat, messages);
        out.clear();
        std::string pending, whole, stream_error, finish;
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
                    if (usage->kind == Json::Object) {
                        st.prompt_tokens = static_cast<int>(usage->get_number("prompt_tokens", -1));
                        st.completion_tokens = static_cast<int>(usage->get_number("completion_tokens", -1));
                    }
                }
                std::string piece;
                if (choice_content(doc, piece, finish)) {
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
            const bool parsed = json_parse(trim(whole), doc);
            std::string note;
            if (status == 400 && parsed && adapt(compat, s, doc, note)) {
                save_compat(s, compat);
                st.adjustments += (st.adjustments.empty() ? "" : ", ") + note;
                continue;
            }
            std::string msg = parsed ? error_message(doc) : trim(whole).substr(0, 200);
            err = "HTTP " + std::to_string(status) + (msg.empty() ? "" : ": " + msg);
            return false;
        }
        if (out.empty() && !done) {
            // Server ignored "stream" (or we turned it off): a plain JSON completion.
            Json doc;
            if (json_parse(trim(whole), doc)) {
                choice_content(doc, out, finish);
                if (const Json* usage = doc.get("usage")) {
                    if (usage->kind == Json::Object) {
                        st.prompt_tokens = static_cast<int>(usage->get_number("prompt_tokens", -1));
                        st.completion_tokens = static_cast<int>(usage->get_number("completion_tokens", -1));
                    }
                }
            }
        }
        if (!stream_error.empty() && out.empty()) {
            err = stream_error;
            return false;
        }
        if (out.empty() && finish == "length") {
            err = "the model used up its token limit before answering (reasoning tokens count too); "
                  "lower reasoning_effort or raise max_tokens / reasoning_budget";
            return false;
        }
        return true;
    }
    err = "the server kept rejecting the request (" + st.adjustments + ")";
    return false;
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
        for (const Json& m : data->items) {
            // Gemini lists "models/gemini-3.5-flash-lite" and takes either form.
            std::string id = m.get_string("id");
            if (starts_with(id, "models/")) id.erase(0, 7);
            ids.push_back(id);
        }
    }
    return true;
}

bool llm_is_gemini_api(const std::string& api_base) {
    HttpUrl url;
    std::string err;
    return parse_http_url(api_base, url, err) && lower(url.host) == "generativelanguage.googleapis.com";
}

std::string llm_env_api_key(const std::string& api_base) {
    const std::vector<const char*> vars = llm_is_gemini_api(api_base) ? std::vector<const char*>{"GEMINI_API_KEY"}
                                                                      : std::vector<const char*>{"LM_API_TOKEN", "OPENAI_API_KEY"};
    for (const char* var : vars) {
        const char* v = std::getenv(var);
        if (v && *v) return v;
    }
    return std::string();
}

} // namespace vnhook
