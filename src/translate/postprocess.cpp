#include "postprocess.h"

#include <cctype>
#include <cstring>
#include <vector>

#include "../common/utf.h"

namespace vnhook {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool starts_with(const std::string& s, const char* p) { return s.compare(0, std::strlen(p), p) == 0; }

bool ends_with(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
}

// U+3000 and ASCII whitespace at both ends.
std::string trim_ja(std::string s) {
    for (;;) {
        std::string t = trim(s);
        if (starts_with(t, "\xE3\x80\x80")) t.erase(0, 3);
        else if (ends_with(t, "\xE3\x80\x80")) t.erase(t.size() - 3);
        if (t == s) return t;
        s = t;
    }
}

// 「…」 or 『…』 spanning the whole line.
bool is_pure_dialogue(const std::string& ja) {
    const std::string s = trim_ja(ja);
    return (starts_with(s, "\xE3\x80\x8C") && ends_with(s, "\xE3\x80\x8D")) ||  // 「」
           (starts_with(s, "\xE3\x80\x8E") && ends_with(s, "\xE3\x80\x8F"));    // 『』
}

size_t count(const std::string& s, const char* needle) {
    size_t n = 0;
    for (size_t p = s.find(needle); p != std::string::npos; p = s.find(needle, p + 1)) ++n;
    return n;
}

// `"A" "B" "C"` (only quoted segments and spaces) -> the segments, else empty.
std::vector<std::string> quoted_alternatives(const std::string& s) {
    std::vector<std::string> segs;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') ++i;
        if (i >= s.size()) break;
        const char* close = nullptr;
        size_t open_len = 0;
        if (s[i] == '"') {
            close = "\"";
            open_len = 1;
        } else if (s.compare(i, 3, "\xE2\x80\x9C") == 0) {  // “
            close = "\xE2\x80\x9D";                          // ”
            open_len = 3;
        } else {
            return {};
        }
        const size_t end = s.find(close, i + open_len);
        if (end == std::string::npos) return {};
        const size_t stop = end + std::strlen(close);
        segs.push_back(s.substr(i, stop - i));
        i = stop;
    }
    return segs.size() >= 2 ? segs : std::vector<std::string>();
}

bool has_parentheses(const std::string& ja) {
    return ja.find('(') != std::string::npos || ja.find("\xEF\xBC\x88") != std::string::npos;  // （
}

std::u32string decode(const std::string& s) {
    std::u16string w = utf8_to_utf16(s);
    std::u32string out;
    for (size_t i = 0; i < w.size(); ++i) {
        char32_t c = w[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < w.size()) c = 0x10000 + ((c - 0xD800) << 10) + (w[++i] - 0xDC00);
        out += c;
    }
    return out;
}

bool is_word_char(char32_t c) {
    return (c < 0x80 && std::isalnum(static_cast<int>(c))) ||
           (c >= 0x00C0 && c <= 0x024F) ||                       // Latin letters
           (c >= 0x3041 && c <= 0x3096) ||                       // hiragana
           (c >= 0x30A1 && c <= 0x30FA) ||                       // katakana (not ・ or ー)
           (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||  // kanji
           (c >= 0x20000 && c <= 0x2FFFF) ||
           (c >= 0xFF10 && c <= 0xFF19) || (c >= 0xFF21 && c <= 0xFF3A) ||
           (c >= 0xFF41 && c <= 0xFF5A) ||                       // full-width alphanumerics
           (c >= 0xFF66 && c <= 0xFF9D);                         // half-width katakana
}

} // namespace

std::string clean_translation(const std::string& raw, const std::string& speaker_en, bool single_paragraph) {
    std::string s = raw;
    for (size_t p; (p = s.find("<think>")) != std::string::npos;) {
        size_t e = s.find("</think>", p);
        s.erase(p, e == std::string::npos ? std::string::npos : e + 8 - p);
    }
    s = trim(s);
    // An echoed speaker tag such as 【Rikka】 or 【六花】.
    if (starts_with(s, "\xE3\x80\x90")) {
        size_t close = s.find("\xE3\x80\x91");
        if (close != std::string::npos && close < 64) s = trim(s.substr(close + 3));
    }
    if (!speaker_en.empty() && s.compare(0, speaker_en.size() + 1, speaker_en + ":") == 0) {
        s = trim(s.substr(speaker_en.size() + 1));
    }
    if (single_paragraph) {
        size_t blank = s.find("\n\n");
        if (blank != std::string::npos) s = trim(s.substr(0, blank));
        for (char& c : s) {
            if (c == '\n' || c == '\r') c = ' ';
        }
    }
    // Trailing asides such as ` (or "Okay.")` or ` (Note: ...)`.
    if (!s.empty() && s.back() == ')') {
        for (const char* aside : {" (or ", " (Or ", " (Note", " (note", " (Alternatively", " (Literally", " (lit."}) {
            size_t p = s.rfind(aside);
            if (p != std::string::npos && p > 0) {
                s = trim(s.substr(0, p));
                break;
            }
        }
    }
    return s;
}

std::string match_source_quotes(const std::string& ja, const std::string& en) {
    const std::string src = trim_ja(ja);
    for (const char* open : {"\xE3\x80\x8C", "\xE3\x80\x8E", "\xE2\x80\x9C", "\""}) {  // 「 『 “ "
        if (starts_with(src, open)) return en;
    }
    struct Pair {
        const char* open;
        const char* close;
    };
    for (const Pair& q : {Pair{"\"", "\""}, Pair{"\xE2\x80\x9C", "\xE2\x80\x9D"}}) {  // "..." “...”
        const size_t ol = std::strlen(q.open), cl = std::strlen(q.close);
        if (en.size() < ol + cl || !starts_with(en, q.open) || !ends_with(en, q.close)) continue;
        std::string inner = en.substr(ol, en.size() - ol - cl);
        // Only when the quotes wrap the whole line, not two separate quotes.
        if (inner.find(q.open) == std::string::npos && inner.find(q.close) == std::string::npos) return trim(inner);
    }
    return en;
}

std::string strip_added_asides(const std::string& ja, const std::string& en) {
    std::string s = en;
    // Alternatives listed as separate quotes: "A" "B" "C" -> "A", unless the
    // source itself has several 「」 spans.
    if (count(ja, "\xE3\x80\x8C") <= 1) {
        std::vector<std::string> alts = quoted_alternatives(trim(s));
        if (!alts.empty()) s = alts.front();
    }
    // "…" (Mugi hums) -> "…": nothing may follow the closing quote.
    if (is_pure_dialogue(ja)) {
        const char* close = starts_with(s, "\"") ? "\"" : starts_with(s, "\xE2\x80\x9C") ? "\xE2\x80\x9D" : nullptr;
        if (close) {
            const size_t len = std::strlen(close);
            const size_t last = s.rfind(close);
            if (last != std::string::npos && last > 0 && last + len < s.size()) s = trim(s.substr(0, last + len));
        }
    }
    // Markdown emphasis (*I take a bite.*) when the source has no asterisks.
    if (ja.find('*') == std::string::npos && ja.find("\xEF\xBC\x8A") == std::string::npos) {  // ＊
        std::string plain;
        for (char c : s) {
            if (c != '*') plain += c;
        }
        s = trim(plain);
    }
    if (has_parentheses(ja)) return s;
    std::string t = trim(s);
    if (t.size() >= 2 && t.front() == '(' && t.back() == ')' && t.find(')') == t.size() - 1) {
        return trim(t.substr(1, t.size() - 2));  // wholly parenthesised: unwrap
    }
    std::string out;
    int depth = 0;
    for (char c : s) {
        if (c == '(') {
            ++depth;
            while (!out.empty() && out.back() == ' ') out.pop_back();
            continue;
        }
        if (c == ')' && depth > 0) {
            --depth;
            continue;
        }
        if (depth == 0) out += c;
    }
    if (depth > 0) return trim(s.substr(0, s.rfind('(')));  // unterminated aside in a partial
    return trim(out);
}

std::string finalize_translation(const std::string& ja, const std::string& raw, const std::string& speaker_en) {
    std::string s = clean_translation(raw, speaker_en, ja.find('\n') == std::string::npos);
    s = strip_added_asides(ja, s);
    // Furigana brackets copied from the source: Mugi《Tears Blood》 -> Mugi (Tears Blood)
    for (size_t p; (p = s.find("\xE3\x80\x8A")) != std::string::npos;) {  // 《
        s.replace(p, 3, p > 0 && s[p - 1] != ' ' ? " (" : "(");
    }
    for (size_t p; (p = s.find("\xE3\x80\x8B")) != std::string::npos;) s.replace(p, 3, ")");  // 》
    return match_source_quotes(ja, s);
}

bool translate_without_words(const std::string& ja, std::string& en) {
    const std::u32string cps = decode(ja);
    for (char32_t c : cps) {
        if (is_word_char(c)) return false;
    }
    en.clear();
    char32_t prev = 0;
    for (char32_t c : cps) {
        const char* rep = nullptr;
        switch (c) {
        case U'…': case U'‥': rep = prev == U'…' || prev == U'‥' ? "" : "..."; break;  // … ‥
        case U'。': rep = "."; break;
        case U'、': rep = ","; break;
        case U'！': rep = "!"; break;
        case U'？': rep = "?"; break;
        case U'「': case U'」': rep = "\""; break;  // 「」
        case U'『': case U'』': rep = "'"; break;   // 『』
        case U'（': rep = "("; break;
        case U'）': rep = ")"; break;
        case U'ー': case U'―': case U'—': case U'─':  // ー ― — ─
            rep = prev == U'ー' || prev == U'―' || prev == U'—' || prev == U'─' ? "" : "\xE2\x80\x94";
            break;
        case U'～': case U'〜': rep = "~"; break;
        case U'・': rep = "."; break;
        case U'　': rep = " "; break;
        default: break;
        }
        if (rep) en += rep;
        else append_utf8(en, c);
        prev = c;
    }
    en = trim(en);
    return true;
}

} // namespace vnhook
