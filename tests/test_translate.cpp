#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#include "../src/common/http.h"
#include "../src/common/net.h"
#include "../src/translate/cache.h"
#include "../src/translate/libre.h"
#include "../src/translate/llm.h"
#include "../src/translate/postprocess.h"
#include "../src/translate/profile.h"
#include "check.h"

using namespace vnhook;

namespace {

std::string temp_file(const char* name) {
    return (std::filesystem::temp_directory_path() / name).u8string();
}

} // namespace

TEST(clean_translation_strips_wrapping) {
    CHECK(clean_translation("<think>hmm</think>\n\"Hi.\"", "", true) == "\"Hi.\"");
    CHECK(clean_translation("<think>unterminated", "", true).empty());
    // Gemma 4 on the Gemini API, thinking.
    CHECK(clean_translation("<thought>*   Input: ...\n    *   Literal: \"Shall I...\"</thought>I guess I'll go.", "",
                            true) == "I guess I'll go.");
    CHECK(clean_translation("<thought>*   Input: \xE3\x80\x90Narration", "", true).empty());
    CHECK(clean_translation("\xE3\x80\x90Rikka\xE3\x80\x91\"Good morning.\"", "Rikka", true) == "\"Good morning.\"");
    CHECK(clean_translation("Rikka: \"Good morning.\"", "Rikka", true) == "\"Good morning.\"");
    CHECK(clean_translation("Line one\nstill one\n\nNote: blah", "", true) == "Line one still one");
    CHECK(clean_translation("a\nb", "", false) == "a\nb");
    CHECK(clean_translation("\"Yes.\" (or \"Okay.\")", "", true) == "\"Yes.\"");
    CHECK(clean_translation("Hi. (Note: polite form)", "", true) == "Hi.");
    CHECK(clean_translation("(I wonder why.)", "", true) == "(I wonder why.)");  // a quoted thought stays
}

TEST(narration_quotes_follow_source) {
    const std::string narration = "\xE5\xAD\xA6\xE6\xA0\xA1\xE2\x80\xA6\xE2\x80\xA6";       // 学校……
    const std::string dialogue = "\xE3\x80\x8C\xE3\x81\x86\xE3\x82\x93\xE3\x80\x8D";        // 「うん」
    CHECK(match_source_quotes(narration, "\"Like a school, huh...\"") == "Like a school, huh...");
    CHECK(match_source_quotes(narration, "\xE2\x80\x9CQuoted\xE2\x80\x9D") == "Quoted");
    CHECK(match_source_quotes(dialogue, "\"Yeah.\"") == "\"Yeah.\"");
    CHECK(match_source_quotes(narration, "\"A,\" she said, \"B.\"") == "\"A,\" she said, \"B.\"");
    CHECK(match_source_quotes(narration, "Plain.") == "Plain.");
}

// Cases taken from a real session log.
TEST(stage_directions_are_removed) {
    const std::string hmm = "\xE3\x80\x8C\xE3\x82\x93\xE2\x80\xA6\xE2\x80\xA6\xE3\x80\x8D";  // 「ん……」
    CHECK(finalize_translation(hmm, "\"Hmm...\" (Mugi hums)", "Mugi") == "\"Hmm...\"");
    CHECK(finalize_translation(hmm, "\"So it's this red?\" (Mugi says, showing the red mark on his face)", "") ==
          "\"So it's this red?\"");
    CHECK(finalize_translation(hmm, "\"Kon kon.\" (A small fox barks)", "") == "\"Kon kon.\"");
    CHECK(finalize_translation(hmm, "Hmm... (Mugi hums)", "") == "Hmm...");  // unquoted answer
    // Partial streamed output: an unfinished aside is hidden too.
    CHECK(finalize_translation(hmm, "\"Hmm...\" (Mugi h", "") == "\"Hmm...\"");
    CHECK(finalize_translation(hmm, "\"Hmm", "") == "\"Hmm");

    const std::string narration = "\xE3\x81\x9F\xE3\x81\xBE\xE3\x82\x89\xE3\x81\xAA\xE3\x81\x84\xE3\x80\x82";  // たまらない。
    CHECK(finalize_translation(narration, "It's irresistible. (I think)", "") == "It's irresistible.");
    CHECK(finalize_translation(narration, "(It's irresistible.)", "") == "It's irresistible.");
    // Markdown italics around narration or after dialogue.
    CHECK(finalize_translation(narration, "*I take a bite of the pizza.*", "") == "I take a bite of the pizza.");
    CHECK(finalize_translation(hmm, "\"It's amazing.\" *I said with all sincerity.*", "") == "\"It's amazing.\"");
    CHECK(finalize_translation(hmm, "\"Delicious...\"*", "") == "\"Delicious...\"");
    // Alternatives listed as separate quotes (seen from the 8B model).
    CHECK(finalize_translation(hmm, "\"That's how it looks to me.\" \"That's just what I see.\" \"My take.\"", "") ==
          "\"That's how it looks to me.\"");
    CHECK(finalize_translation(narration, "\"A heartbroken drifter.\" \"Love's fallen angel.\"", "") ==
          "A heartbroken drifter.");
    CHECK(finalize_translation(hmm, "\xE2\x80\x9CYes.\xE2\x80\x9D \xE2\x80\x9COkay.\xE2\x80\x9D", "") ==
          "\xE2\x80\x9CYes.\xE2\x80\x9D");
    // Two 「」 spans in the source keep two quotes.
    const std::string two = "\xE3\x80\x8C\xE3\x81\x82\xE3\x80\x8D\xE3\x80\x8C\xE3\x81\x84\xE3\x80\x8D";  // 「あ」「い」
    CHECK(finalize_translation(two, "\"Ah.\" \"Eh.\"", "") == "\"Ah.\" \"Eh.\"");
    // Furigana brackets copied into the answer.
    CHECK(finalize_translation(narration, "Mugi\xE3\x80\x8ATears Blood\xE3\x80\x8B", "") == "Mugi (Tears Blood)");
    // Parentheses that exist in the source are kept.
    const std::string thought = "\xEF\xBC\x88\xE3\x81\x84\xE3\x82\x84\xEF\xBC\x89";  // （いや）
    CHECK(finalize_translation(thought, "(No way.)", "") == "(No way.)");
}

TEST(wordless_lines_skip_the_model) {
    std::string en;
    CHECK(translate_without_words(" ", en) && en.empty());
    CHECK(translate_without_words("\xE2\x80\xA6\xE2\x80\xA6", en) && en == "...");                          // ……
    CHECK(translate_without_words("\xE3\x80\x8C\xE2\x80\xA6\xE2\x80\xA6\xEF\xBC\x81\xE3\x80\x8D", en) &&  // 「……！」
          en == "\"...!\"");
    CHECK(translate_without_words("\xE3\x83\xBC\xE3\x83\xBC\xEF\xBC\x9F", en) && en == "\xE2\x80\x94?");  // ーー？
    CHECK(!translate_without_words("\xE3\x80\x8C\xE3\x82\x93\xE3\x80\x8D", en));                        // 「ん」
    CHECK(!translate_without_words("OK", en));
}

TEST(profile_sections_and_glossary) {
    const std::string path = temp_file("vnhook_test_profile.ini");
    {
        std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
        f << "\xEF\xBB\xBF# comment\n[game]\ntitle = demo\n[names]\n"
             "\xE9\x80\x9F\xE5\xB7\x9D \xE5\x85\xAD\xE8\x8A\xB1 = Hayakawa Rikka\n"  // 速川 六花
             "[examples]\nA => B\n[prompt]\n# Heading kept\nLine two\n";
    }
    Profile p;
    std::string err;
    CHECK(load_profile(path, p, err));
    CHECK(p.title == "demo");
    CHECK(p.prompt == "# Heading kept\nLine two");
    CHECK(p.examples.size() == 1 && p.examples[0].first == "A" && p.examples[0].second == "B");
    CHECK(lookup_name(p, "\xE9\x80\x9F\xE5\xB7\x9D \xE5\x85\xAD\xE8\x8A\xB1") == "Hayakawa Rikka");
    // Matches with the space removed or as an ideographic space.
    CHECK(lookup_name(p, "\xE9\x80\x9F\xE5\xB7\x9D\xE5\x85\xAD\xE8\x8A\xB1") == "Hayakawa Rikka");
    CHECK(lookup_name(p, "\xE9\x80\x9F\xE5\xB7\x9D\xE3\x80\x80\xE5\x85\xAD\xE8\x8A\xB1") == "Hayakawa Rikka");
    CHECK(lookup_name(p, "nobody").empty());
    std::filesystem::remove(std::filesystem::u8path(path));
    CHECK(!load_profile(path, p, err));
}

TEST(profile_narrators_by_scene_and_line) {
    const std::string path = temp_file("vnhook_test_narrators.ini");
    {
        std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
        f << "[game]\ntitle = demo\n[narrators]\n# comment\n2:563 = Hairi\n2 = Shiroha\n3 = Ao\nx = nobody\n";
    }
    Profile p;
    std::string err;
    CHECK(load_profile(path, p, err));
    CHECK(p.narrators.size() == 3);
    CHECK(narration_tag(p, 2, 13) == "Narration: Shiroha");
    CHECK(narration_tag(p, 2, 562) == "Narration: Shiroha");
    CHECK(narration_tag(p, 2, 563) == "Narration: Hairi");
    CHECK(narration_tag(p, 2, -1) == "Narration: Shiroha");
    CHECK(narration_tag(p, 3, 900) == "Narration: Ao");
    CHECK(narration_tag(p, 4, 1) == "Narration");
    CHECK(narration_tag(p, -1, -1) == "Narration");
    CHECK(narration_tag(default_profile(), 2, 1) == "Narration");
    std::filesystem::remove(std::filesystem::u8path(path));
}

TEST(cache_persists_entries) {
    const std::string path = temp_file("vnhook_test_cache.jsonl");
    std::filesystem::remove(std::filesystem::u8path(path));
    {
        TranslationCache c;
        std::string err;
        CHECK(c.open(path, err));
        c.store("k1", "one", 1, 2, "m");
        c.store("k1", "uno", 1, 2, "m");
    }
    {
        TranslationCache c;
        std::string err, en;
        CHECK(c.open(path, err));
        CHECK(c.lookup("k1", en) && en == "uno");
        CHECK(!c.lookup("k2", en));
    }
    std::error_code ec;
    std::filesystem::remove(std::filesystem::u8path(path), ec);
}

TEST(http_url_parsing) {
    HttpUrl u;
    std::string err;
    CHECK(parse_http_url("http://127.0.0.1:1234/v1", u, err) && u.host == "127.0.0.1" && u.port == 1234 && u.path == "/v1");
    CHECK(parse_http_url("http://localhost", u, err) && u.port == 80 && u.path == "/");
    CHECK(parse_http_url("http://[::1]:8080/x", u, err) && u.host == "::1" && u.port == 8080);
    CHECK(!u.tls);
    CHECK(parse_http_url("https://api.openai.com/v1", u, err) && u.tls && u.host == "api.openai.com" &&
          u.port == 443 && u.path == "/v1");
    CHECK(format_http_url(u) == "https://api.openai.com:443/v1");
    CHECK(parse_http_url("https://[::1]:8443", u, err) && u.tls && u.port == 8443 && u.path == "/");
    CHECK(format_http_url(u) == "https://[::1]:8443/");
    CHECK(!parse_http_url("ftp://example.com", u, err));
    CHECK(!parse_http_url("http://host:99999/", u, err));
}

namespace {

// Serves one scripted HTTP response per connection, recording each request body.
struct ScriptedServer {
    net::Socket listener = net::kInvalid;
    std::vector<std::string> bodies;
    std::thread thread;

    bool start(uint16_t port, std::vector<std::string> responses) {
        std::string err;
        listener = net::listen_tcp("127.0.0.1", port, err);
        if (listener == net::kInvalid) return false;
        thread = std::thread([this, responses] {
            for (const std::string& resp : responses) {
                net::Socket c = net::accept_client(listener);
                std::string request;
                char buf[4096];
                int n;
                while ((n = net::recv_some(c, buf, sizeof(buf))) > 0) {
                    request.append(buf, static_cast<size_t>(n));
                    size_t end = request.find("\r\n\r\n");
                    if (end == std::string::npos) continue;
                    size_t cl = request.find("Content-Length: ");
                    size_t len = cl == std::string::npos ? 0 : std::stoul(request.substr(cl + 16));
                    if (request.size() >= end + 4 + len) {
                        bodies.push_back(request.substr(end + 4));
                        break;
                    }
                }
                net::send_all(c, resp);
                net::close_socket(c);
            }
        });
        return true;
    }
    void stop() {
        if (thread.joinable()) thread.join();
        net::close_socket(listener);
    }
};

std::string http_400(const std::string& param, const std::string& message) {
    std::string body = "{\"error\":{\"message\":\"" + message + "\",\"type\":\"invalid_request_error\",\"param\":" +
                       (param.empty() ? std::string("null") : "\"" + param + "\"") + ",\"code\":null}}";
    return "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string http_sse(const std::string& content, const std::string& finish = "stop") {
    std::string body = "data: {\"choices\":[{\"delta\":{\"content\":\"" + content +
                       "\"},\"finish_reason\":\"" + finish + "\"}]}\n\ndata: [DONE]\n\n";
    return "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n" + body;  // close-delimited
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

} // namespace

// An OpenAI reasoning model rejecting one field per request, as gpt-5-mini does.
TEST(llm_chat_adapts_to_rejected_fields) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47198;
    CHECK(srv.start(port, {
        http_400("temperature", "Unsupported value: 'temperature' does not support 0.1 with this model. Only the default (1) value is supported."),
        http_400("top_p", "Unsupported parameter: 'top_p' is not supported with this model."),
        http_400("reasoning_effort", "Unsupported value: 'reasoning_effort' does not support 'none' with this model. Supported values are: 'minimal', 'low', 'medium', and 'high'."),
        http_400("", "Unrecognized request argument supplied: top_k"),
        http_sse("Look, Nii-san."),
        http_sse("Again."),  // second call: goes straight through with what was learned
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "gpt-5-mini";
    s.reasoning_effort = "none";
    s.stop = {"\n"};
    std::string out, err;
    LlmStats st;
    const bool ok = llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err, &st);
    std::string out2;
    const bool ok2 = llm_chat(s, {{"user", "again"}}, nullptr, nullptr, out2, err);
    srv.stop();

    CHECK(ok && out == "Look, Nii-san.");
    CHECK(ok2 && out2 == "Again.");
    CHECK(srv.bodies.size() == 6);
    if (srv.bodies.size() != 6) return;
    // Known reasoning model: max_completion_tokens and no stop from the start.
    CHECK(has(srv.bodies[0], "\"max_completion_tokens\":400") && !has(srv.bodies[0], "\"max_tokens\""));
    CHECK(!has(srv.bodies[0], "\"stop\""));
    CHECK(has(srv.bodies[0], "\"reasoning_effort\":\"none\""));
    CHECK(!has(srv.bodies[1], "\"temperature\""));
    CHECK(!has(srv.bodies[2], "\"top_p\""));
    // "minimal" may reason a little: no extra reasoning budget needed, as with "none".
    CHECK(has(srv.bodies[3], "\"reasoning_effort\":\"minimal\"") && has(srv.bodies[3], "\"max_completion_tokens\":400"));
    CHECK(!has(srv.bodies[4], "\"top_k\""));
    CHECK(srv.bodies[5] == srv.bodies[4].substr(0, srv.bodies[4].find("hi")) + "again" +
                               srv.bodies[4].substr(srv.bodies[4].find("hi") + 2));
    CHECK(st.adjustments == "temperature dropped, top_p dropped, reasoning_effort -> minimal, top_k dropped");
}

// A generic server that wants max_tokens renamed, and a reasoning model that
// spends the whole limit on hidden reasoning.
TEST(llm_chat_token_limit_handling) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47197;
    CHECK(srv.start(port, {
        http_400("max_tokens", "Unsupported parameter: 'max_tokens' is not supported with this model. Use 'max_completion_tokens' instead."),
        http_sse("", "length"),
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "some-reasoning-model";
    s.max_tokens = 32;
    s.reasoning_effort = "low";
    s.reasoning_budget = 1000;
    std::string out, err;
    const bool ok = llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err);
    srv.stop();

    CHECK(!ok);
    CHECK(has(err, "token limit"));
    CHECK(srv.bodies.size() == 2);
    if (srv.bodies.size() != 2) return;
    CHECK(has(srv.bodies[0], "\"max_tokens\":32"));
    // Switched field, plus room for reasoning since effort is "low".
    CHECK(has(srv.bodies[1], "\"max_completion_tokens\":1032") && !has(srv.bodies[1], "\"max_tokens\""));
}

// A non-reasoning OpenAI model names every unknown field in one error (param null).
TEST(llm_chat_drops_all_listed_unknown_fields) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47195;
    CHECK(srv.start(port, {
        http_400("", "Unrecognized request arguments supplied: reasoning_effort, top_k"),
        http_sse("Get on."),
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "gpt-4.1-mini";
    s.reasoning_effort = "none";
    std::string out, err;
    LlmStats st;
    const bool ok = llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err, &st);
    srv.stop();
    CHECK(ok && out == "Get on.");
    CHECK(srv.bodies.size() == 2);
    if (srv.bodies.size() != 2) return;
    CHECK(has(srv.bodies[0], "\"max_tokens\":400") && has(srv.bodies[0], "\"top_k\":20"));
    CHECK(!has(srv.bodies[1], "\"reasoning_effort\"") && !has(srv.bodies[1], "\"top_k\""));
    CHECK(has(srv.bodies[1], "\"temperature\"") && has(srv.bodies[1], "\"max_tokens\":400"));
    CHECK(st.adjustments == "reasoning_effort dropped, top_k dropped");
}

// Known OpenAI reasoning model names start with the fields they require.
TEST(llm_chat_reasoning_model_names) {
    CHECK(net::startup());
    llm_reset_adjustments();
    const std::vector<std::pair<std::string, bool>> models = {
        {"gpt-6-luna", true}, {"gpt-6.2-sol", true}, {"openai/gpt-5.6-sol", true}, {"o3", true},
        {"o4-mini", true},    {"gpt-4.1-mini", false}, {"gpt-4o", false},          {"omni-x", false},
    };
    ScriptedServer srv;
    const uint16_t port = 47194;
    CHECK(srv.start(port, std::vector<std::string>(models.size(), http_sse("ok"))));
    for (const auto& m : models) {
        LlmSettings s;
        s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
        s.model = m.first;
        s.stop = {"\n"};
        std::string out, err;
        CHECK(llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err));
    }
    srv.stop();
    CHECK(srv.bodies.size() == models.size());
    for (size_t i = 0; i < srv.bodies.size() && i < models.size(); ++i) {
        const bool reasoning = models[i].second;
        CHECK(has(srv.bodies[i], "\"max_completion_tokens\"") == reasoning);
        CHECK(has(srv.bodies[i], "\"stop\"") == !reasoning);
    }
}

// An error the client cannot fix is reported, not retried.
TEST(llm_chat_reports_unfixable_errors) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47196;
    CHECK(srv.start(port, {http_400("model", "The model 'nope' does not exist.")}));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "nope";
    std::string out, err;
    CHECK(!llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err));
    srv.stop();
    CHECK(err == "HTTP 400: The model 'nope' does not exist.");
    CHECK(srv.bodies.size() == 1);
}

namespace {

// An error as Gemini's OpenAI-compatible API sends it: wrapped in an array.
std::string gemini_400(const std::string& message) {
    std::string body = "[{\n  \"error\": {\n    \"code\": 400,\n    \"message\": \"" + message +
                       "\",\n    \"status\": \"INVALID_ARGUMENT\"\n  }\n}\n]";
    return "HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\n\r\n" + body;
}

std::string http_json(const std::string& body) {
    return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\n\r\n" + body;
}

void set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

} // namespace

// Gemini: an unknown field, then "none" refused with no detail (as
// gemini-3.5-flash-lite does), with the messages the API sent in December 2026.
TEST(llm_chat_adapts_to_gemini_errors) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47193;
    CHECK(srv.start(port, {
        gemini_400("Invalid JSON payload received. Unknown name \\\"top_k\\\": Cannot find field.\\n"
                   "Invalid JSON payload received. Unknown name \\\"repeat_penalty\\\": Cannot find field."),
        gemini_400("Request contains an invalid argument."),
        http_sse("Brother, wake up early tomorrow."),
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "gemini-3.5-flash-lite";
    s.reasoning_effort = "none";
    s.repeat_penalty = 1.1;
    s.stop = {"\n"};
    std::string out, err;
    LlmStats st;
    const bool ok = llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err, &st);
    srv.stop();
    CHECK(ok && out == "Brother, wake up early tomorrow.");
    CHECK(st.adjustments == "top_k dropped, repeat_penalty dropped, reasoning_effort -> minimal");
    CHECK(srv.bodies.size() == 3);
    if (srv.bodies.size() != 3) return;
    // Gemini takes max_tokens and stop; "none" and "minimal" need no reasoning budget.
    CHECK(has(srv.bodies[0], "\"max_tokens\":400") && has(srv.bodies[0], "\"stop\""));
    CHECK(has(srv.bodies[1], "\"reasoning_effort\":\"none\"") && !has(srv.bodies[1], "\"top_k\""));
    CHECK(!has(srv.bodies[1], "\"repeat_penalty\""));
    CHECK(has(srv.bodies[2], "\"reasoning_effort\":\"minimal\"") && has(srv.bodies[2], "\"max_tokens\":400"));
}

// A Gemini model that names the thinking level it refuses (gemini-3.8-flash
// with "minimal") gets the lowest one not yet refused; a generic error with an
// effort other than "none" is reported, not guessed at.
TEST(llm_chat_gemini_thinking_levels) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47192;
    CHECK(srv.start(port, {
        gemini_400("Thinking level MINIMAL is not supported for this model. Please retry with other thinking level."),
        gemini_400("Thinking level NONE is not supported for this model. Please retry with other thinking level."),
        http_sse("ok"),
        gemini_400("Request contains an invalid argument."),
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "gemini-3.8-flash";
    s.top_k = 0;
    s.reasoning_effort = "minimal";
    s.reasoning_budget = 1000;
    std::string out, err;
    LlmStats st;
    CHECK(llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err, &st));
    CHECK(st.adjustments == "reasoning_effort -> none, reasoning_effort -> low");
    LlmSettings other = s;
    other.model = "gemini-3.6-flash";
    other.reasoning_effort = "medium";
    CHECK(!llm_chat(other, {{"user", "hi"}}, nullptr, nullptr, out, err));
    srv.stop();
    CHECK(err == "HTTP 400: Request contains an invalid argument.");
    CHECK(srv.bodies.size() == 4);
    if (srv.bodies.size() != 4) return;
    CHECK(has(srv.bodies[1], "\"reasoning_effort\":\"none\"") && has(srv.bodies[1], "\"max_tokens\":400"));
    // Gemini's thinking counts against max_tokens: room for it from "low" up.
    CHECK(has(srv.bodies[2], "\"reasoning_effort\":\"low\"") && has(srv.bodies[2], "\"max_tokens\":1400"));
    CHECK(has(srv.bodies[3], "\"reasoning_effort\":\"medium\"") && has(srv.bodies[3], "\"max_tokens\":1400"));
}

// Gemma 4 on the Gemini API words it differently: "none" is a thinking budget
// it doesn't take, "minimal" turns its thinking off.
TEST(llm_chat_gemma_thinking_budget) {
    CHECK(net::startup());
    llm_reset_adjustments();
    ScriptedServer srv;
    const uint16_t port = 47190;
    CHECK(srv.start(port, {gemini_400("Thinking budget is not supported for this model."), http_sse("ok")}));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "gemma-4-31b-it";
    s.top_k = 0;
    s.reasoning_effort = "none";
    std::string out, err;
    LlmStats st;
    CHECK(llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err, &st));
    srv.stop();
    CHECK(st.adjustments == "reasoning_effort -> minimal");
    CHECK(srv.bodies.size() == 2);
    if (srv.bodies.size() == 2) CHECK(has(srv.bodies[1], "\"reasoning_effort\":\"minimal\""));
}

// Gemini's model list ("models/..." ids), its wrapped key error, and which
// environment variable holds the key for which server.
TEST(llm_gemini_models_and_keys) {
    CHECK(net::startup());
    ScriptedServer srv;
    const uint16_t port = 47191;
    CHECK(srv.start(port, {
        http_json("{\"object\":\"list\",\"data\":[{\"id\":\"models/gemini-3.5-flash-lite\",\"object\":\"model\"},"
                  "{\"id\":\"gemma-4-31b-it\",\"object\":\"model\"}]}"),
        gemini_400("Please pass a valid API key"),
    }));
    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    std::vector<std::string> ids;
    std::string err;
    CHECK(llm_list_models(s, ids, err));
    CHECK(ids == std::vector<std::string>({"gemini-3.5-flash-lite", "gemma-4-31b-it"}));
    std::string out;
    s.model = "gemini-3.5-flash-lite";
    CHECK(!llm_chat(s, {{"user", "hi"}}, nullptr, nullptr, out, err));
    srv.stop();
    CHECK(err == "HTTP 400: Please pass a valid API key");

    const char* gemini = "https://generativelanguage.googleapis.com/v1beta/openai";
    CHECK(llm_is_gemini_api(gemini));
    CHECK(llm_is_gemini_api("https://generativelanguage.googleapis.com/v1beta/openai/"));
    CHECK(!llm_is_gemini_api("https://api.openai.com/v1"));
    CHECK(!llm_is_gemini_api("http://127.0.0.1:1234/v1"));
    set_env("GEMINI_API_KEY", "gem-key");
    set_env("LM_API_TOKEN", nullptr);
    set_env("OPENAI_API_KEY", "sk-key");
    CHECK(llm_env_api_key(gemini) == "gem-key");
    CHECK(llm_env_api_key("https://api.openai.com/v1") == "sk-key");
    set_env("GEMINI_API_KEY", nullptr);
    CHECK(llm_env_api_key(gemini).empty());  // never another service's key
    set_env("OPENAI_API_KEY", nullptr);
}

// A fake OpenAI-compatible server streaming two chunks over chunked SSE.
TEST(llm_chat_streams_chunked_sse) {
    CHECK(net::startup());
    std::string err;
    const uint16_t port = 47199;
    net::Socket listener = net::listen_tcp("127.0.0.1", port, err);
    CHECK(listener != net::kInvalid);
    if (listener == net::kInvalid) return;

    std::string request;
    std::thread server([&] {
        net::Socket c = net::accept_client(listener);
        char buf[4096];
        int n;
        while ((n = net::recv_some(c, buf, sizeof(buf))) > 0) {
            request.append(buf, static_cast<size_t>(n));
            size_t end = request.find("\r\n\r\n");
            if (end == std::string::npos) continue;
            size_t cl = request.find("Content-Length: ");
            size_t len = cl == std::string::npos ? 0 : std::stoul(request.substr(cl + 16));
            if (request.size() >= end + 4 + len) break;
        }
        auto chunk = [](const std::string& s) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "%zx\r\n", s.size());
            return std::string(hex) + s + "\r\n";
        };
        std::string body =
            chunk("data: {\"choices\":[{\"delta\":{\"content\":\"\\\"Good \"}}]}\n\n") +
            chunk("data: {\"choices\":[{\"delta\":{\"content\":\"morning.\\\"\"}}]}\n\ndata: [DONE]\n\n") + "0\r\n\r\n";
        net::send_all(c, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n" + body);
        net::close_socket(c);
    });

    LlmSettings s;
    s.api_base = "http://127.0.0.1:" + std::to_string(port) + "/v1";
    s.model = "test-model";
    s.api_key = "secret";
    int progress_calls = 0;
    std::string out;
    bool ok = llm_chat(s, {{"system", "sys"}, {"user", "hi"}}, [&](const std::string&) { ++progress_calls; }, nullptr,
                       out, err);
    server.join();
    net::close_socket(listener);

    CHECK(ok);
    CHECK(out == "\"Good morning.\"");
    CHECK(progress_calls == 2);
    CHECK(request.find("POST /v1/chat/completions HTTP/1.1") == 0);
    CHECK(request.find("Authorization: Bearer secret") != std::string::npos);
    CHECK(request.find("\"model\":\"test-model\"") != std::string::npos);
    CHECK(request.find("\"stream\":true") != std::string::npos);
}

TEST(machine_translation_ends_and_wrapping) {
    // Leading and trailing ellipses are taken off for the engine (it does
    // better without them), keeping ! and ?; quotes and parentheses too.
    CHECK(machine_translation_input("「……別に、あんたのために作ったわけじゃないんだからね！」") ==
          "別に、あんたのために作ったわけじゃないんだからね！");
    CHECK(machine_translation_input("（どうしよう……）") == "どうしよう");
    CHECK(machine_translation_input("「ちょ、ちょっと待って……！」") == "ちょ、ちょっと待って！");
    CHECK(machine_translation_input("「ミユ……どこに行くの？」") == "ミユ……どこに行くの？");  // inside: kept
    CHECK(machine_translation_input("「……」") == "……");  // nothing else: as it was

    // ... and put back afterwards, with the line's quotes or parentheses.
    CHECK(finalize_machine_translation("「……別に、あんたのために作ったわけじゃないんだからね！」",
                                       "I don't make it for you!") == "\"...I don't make it for you!\"");
    CHECK(finalize_machine_translation("（どうしよう……）", "What to do") == "(What to do...)");
    CHECK(finalize_machine_translation("「ちょ、ちょっと待って……！」", "Wait a little.") == "\"Wait a little...!\"");
    CHECK(finalize_machine_translation("「どうして？」", "Why") == "\"Why?\"");
    CHECK(finalize_machine_translation("「……はい」", "yes") == "\"...Yes\"");
    CHECK(finalize_machine_translation("窓の外では、桜の花びらが風に舞っていた。",
                                       "Outside the window, the petals danced in the wind.") ==
          "Outside the window, the petals danced in the wind.");
    // Japanese punctuation the engine copied, and its own quotes.
    CHECK(finalize_machine_translation("「ミユ……どこに行くの？」", "\"Miyu……where are you going？\"") ==
          "\"Miyu... where are you going?\"");
    CHECK(finalize_machine_translation("「……」", "......").empty());
    // Ruby readings don't go to the engine; Japanese it left stands apart.
    CHECK(machine_translation_input("「総羽愛乃《ふさばあいの》です」") == "総羽愛乃です");
    CHECK(machine_translation_input("《注意》よく見て") == "《注意》よく見て");  // not after kanji: kept
    CHECK(finalize_machine_translation("六花がテントに入った。", "Rikka entered theテント。") ==
          "Rikka entered the テント.");
    // Nothing translated: the line itself rather than a fragment or a web phrase.
    CHECK(finalize_machine_translation("「おはよう」", "お") == "\"おはよう\"");
    CHECK(finalize_machine_translation("「うん」", "Home") == "\"うん\"");
    CHECK(finalize_machine_translation("「待って！」", "Contact Us!") == "\"待って！\"");
    CHECK(finalize_machine_translation("近いのか……？", "Close...?") == "Close...?");  // 近い: it is
    CHECK(finalize_machine_translation("「家に帰ろう」", "Home") == "\"Home\"");
}

TEST(libre_glossary_takes_the_names_in_the_line) {
    const std::map<std::string, std::string> names = {
        {"六花", "Rikka"}, {"速川六花", "Hayakawa Rikka"}, {"麦", "Mugi"}, {"健", "Ken"}, {"真", "Makoto"}};
    using G = std::map<std::string, std::string>;
    CHECK((libre_glossary(names, "六花ちゃん、待って！") == G{{"六花", "Rikka"}}));
    CHECK(libre_glossary(names, "おはよう").empty());
    // The longest name at a place, as LibreTranslate replaces them.
    CHECK((libre_glossary(names, "速川六花です") == G{{"速川六花", "Hayakawa Rikka"}}));
    CHECK((libre_glossary(names, "速川六花と六花") == G{{"六花", "Rikka"}, {"速川六花", "Hayakawa Rikka"}}));
    // One-kanji names only where they read as the name.
    CHECK((libre_glossary(names, "麦くん、健さんが呼んでる") == G{{"健", "Ken"}, {"麦", "Mugi"}}));
    CHECK((libre_glossary(names, "麦。") == G{{"麦", "Mugi"}}));
    CHECK(libre_glossary(names, "小麦粉を買った").empty());
    CHECK(libre_glossary(names, "健康が一番").empty());
    CHECK(libre_glossary(names, "真っ白な雪").empty());
    CHECK((libre_glossary(names, "真って呼んで") == G{{"真", "Makoto"}}));
    // Part of another word somewhere in the line: left out, as it would be replaced there too.
    CHECK(libre_glossary(names, "麦は小麦が好き").empty());
    CHECK(libre_glossary(names, "六花", 0).empty());
}

TEST(libre_requests_and_answers) {
    LibreSettings s;
    std::string body = libre_request_body(s, "おはよう");
    CHECK(has(body, "\"q\":\"おはよう\"") && has(body, "\"source\":\"ja\"") && has(body, "\"target\":\"en\""));
    CHECK(has(body, "\"format\":\"text\"") && !has(body, "api_key") && !has(body, "glossary"));
    CHECK(has(libre_request_body(s, "六花ちゃん", {{"六花", "Rikka"}}), "\"glossary\":{\"六花\":\"Rikka\"}"));
    s.api_key = "k";
    CHECK(has(libre_request_body(s, "x"), "\"api_key\":\"k\""));

    std::string out, err;
    CHECK(libre_parse_translation(200, "{\"translatedText\":\"Good morning\"}", out, err) && out == "Good morning");
    CHECK(!libre_parse_translation(400, "{\"error\":\"Invalid request: missing q parameter\"}", out, err));
    CHECK(err == "HTTP 400: Invalid request: missing q parameter");
    CHECK(!libre_parse_translation(200, "{}", out, err) && !err.empty());

    // Against a server: a translation, then its language list.
    CHECK(net::startup());
    ScriptedServer srv;
    const uint16_t port = 47197;
    auto ok200 = [](const std::string& b) {
        return "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(b.size()) +
               "\r\n\r\n" + b;
    };
    CHECK(srv.start(port, {ok200("{\"translatedText\":\"Why?\"}"),
                           ok200("[{\"code\":\"en\",\"targets\":[\"ja\"]},{\"code\":\"ja\",\"targets\":[\"en\"]}]")}));
    s.url = "http://127.0.0.1:" + std::to_string(port) + "/";
    bool reached = false;
    const bool translated = libre_translate(s, "どうして？", {}, nullptr, out, err, &reached);
    bool pair = false;
    const bool checked = libre_check(s, pair, err);
    srv.stop();
    CHECK(translated && reached && out == "Why?");
    CHECK(srv.bodies.size() == 2 && has(srv.bodies[0], "どうして？"));
    CHECK(checked && pair);

    // Nothing listening: not reached (a local server still starting, say).
    s.url = "http://127.0.0.1:47196";
    s.timeout_ms = 2000;
    CHECK(!libre_translate(s, "x", {}, nullptr, out, err, &reached) && !reached);
}
