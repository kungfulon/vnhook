#include <filesystem>
#include <fstream>
#include <thread>

#include "../src/common/http.h"
#include "../src/common/net.h"
#include "../src/translate/cache.h"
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
    CHECK(!parse_http_url("https://example.com", u, err));
    CHECK(!parse_http_url("http://host:99999/", u, err));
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
