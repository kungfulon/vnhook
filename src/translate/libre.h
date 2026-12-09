// LibreTranslate client (https://libretranslate.com): free, open-source
// machine translation that runs on the player's computer (or any server).
// Rougher than a good LLM, but needs no GPU, account or key.
//
//   POST {url}/translate  {"q", "source", "target", "format", "api_key"}
//                         -> {"translatedText"} or {"error"}
//   GET  {url}/languages  -> [{"code", "name", "targets": [...]}, ...]
#pragma once

#include <functional>
#include <string>

namespace vnhook {

struct LibreSettings {
    std::string url = "http://127.0.0.1:5000";  // the server, without /translate
    std::string api_key;                         // for servers that require one
    std::string source = "ja", target = "en";
    int timeout_ms = 30000;
};

// The request body for `text`. (LibreTranslate also takes a glossary, but
// with one it drops words around the names: 六花ちゃん、待って！ -> "Rikka".)
std::string libre_request_body(const LibreSettings& s, const std::string& text);

// Reads a /translate response: the translation, or why there is none.
bool libre_parse_translation(int status, const std::string& body, std::string& out, std::string& err);

// Translates one text. `reached` tells whether the server answered at all
// (false: not running, or still starting). err is "aborted" when
// `should_abort` cancelled the request.
bool libre_translate(const LibreSettings& s, const std::string& text, const std::function<bool()>& should_abort,
                     std::string& out, std::string& err, bool* reached = nullptr);

// GET {url}/languages: whether the server translates source -> target.
bool libre_check(const LibreSettings& s, bool& has_pair, std::string& err, bool* reached = nullptr);

} // namespace vnhook
