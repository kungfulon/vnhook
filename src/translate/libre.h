// LibreTranslate client (https://libretranslate.com): free, open-source
// machine translation that runs on the player's computer (or any server).
// Rougher than a good LLM, but needs no GPU, account or key.
//
//   POST {url}/translate  {"q", "source", "target", "format", "glossary", "api_key"}
//                         -> {"translatedText"} or {"error"}
//   GET  {url}/languages  -> [{"code", "name", "targets": [...]}, ...]
#pragma once

#include <functional>
#include <map>
#include <string>

namespace vnhook {

struct LibreSettings {
    std::string url = "http://127.0.0.1:5000";  // the server, without /translate
    std::string api_key;                         // for servers that require one
    std::string source = "ja", target = "en";
    int timeout_ms = 30000;
};

// The game's names (the profile's glossary, Japanese -> English) to send with
// `text`: those in it, at most `limit`, so that LibreTranslate keeps them
// instead of translating them by their meaning (六花 -> "six flowers").
// It replaces them wherever they occur, so a one-kanji name is left out when
// it is part of another word: next to another kanji (健康, 小麦), or followed
// by kana other than an honorific or particle (真っ白).
std::map<std::string, std::string> libre_glossary(const std::map<std::string, std::string>& names,
                                                  const std::string& text, size_t limit = 200);

// The request body for `text`, with `glossary` when it isn't empty.
std::string libre_request_body(const LibreSettings& s, const std::string& text,
                               const std::map<std::string, std::string>& glossary = {});

// Reads a /translate response: the translation, or why there is none.
bool libre_parse_translation(int status, const std::string& body, std::string& out, std::string& err);

// Translates one text. `reached` tells whether the server answered at all
// (false: not running, or still starting). err is "aborted" when
// `should_abort` cancelled the request.
bool libre_translate(const LibreSettings& s, const std::string& text,
                     const std::map<std::string, std::string>& glossary, const std::function<bool()>& should_abort,
                     std::string& out, std::string& err, bool* reached = nullptr);

// GET {url}/languages: whether the server translates source -> target.
bool libre_check(const LibreSettings& s, bool& has_pair, std::string& err, bool* reached = nullptr);

} // namespace vnhook
