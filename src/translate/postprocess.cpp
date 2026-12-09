#include "postprocess.h"

#include <algorithm>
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
    // Reasoning in the answer: <think> (Qwen3 and others), <thought> (Gemma 4
    // on the Gemini API, when it thinks).
    for (const char* tag : {"think", "thought"}) {
        const std::string open = std::string("<") + tag + ">", close = std::string("</") + tag + ">";
        for (size_t p; (p = s.find(open)) != std::string::npos;) {
            size_t e = s.find(close, p);
            s.erase(p, e == std::string::npos ? std::string::npos : e + close.size() - p);
        }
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

namespace {

struct Wrap {
    const char* open_ja;
    const char* close_ja;
    const char* open_en;
    const char* close_en;
};

// The brackets spanning the whole line, if any.
const Wrap* line_wrap(const std::string& src) {
    static const Wrap wraps[] = {
        {"\xE3\x80\x8C", "\xE3\x80\x8D", "\"", "\""},  // 「」
        {"\xE3\x80\x8E", "\xE3\x80\x8F", "\"", "\""},  // 『』
        {"\xEF\xBC\x88", "\xEF\xBC\x89", "(", ")"},    // （）
    };
    for (const Wrap& w : wraps) {
        const size_t ol = std::strlen(w.open_ja), cl = std::strlen(w.close_ja);
        if (src.size() <= ol + cl || !starts_with(src, w.open_ja) || !ends_with(src, w.close_ja)) continue;
        // One span: 「A」「B」 is two quotes, not one.
        const std::string inner = src.substr(ol, src.size() - ol - cl);
        if (inner.find(w.open_ja) == std::string::npos && inner.find(w.close_ja) == std::string::npos) return &w;
    }
    return nullptr;
}

bool is_ascii_word(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }

const char* const kEllipses[] = {"\xE2\x80\xA6", "\xE2\x80\xA5"};  // … ‥
const char* const kMarks[] = {"\xEF\xBC\x81", "\xEF\xBC\x9F", "!", "?"};  // ！ ？ ! ?

bool strip_prefix(std::string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (starts_with(s, list[i])) {
            s.erase(0, std::strlen(list[i]));
            return true;
        }
    }
    return false;
}

bool strip_suffix(std::string& s, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (ends_with(s, list[i])) {
            s.erase(s.size() - std::strlen(list[i]));
            return true;
        }
    }
    return false;
}

// The line without its enclosing brackets.
std::string unwrapped(const std::string& ja) {
    const std::string src = trim_ja(ja);
    const Wrap* w = line_wrap(src);
    if (!w) return src;
    const size_t ol = std::strlen(w->open_ja), cl = std::strlen(w->close_ja);
    return trim_ja(src.substr(ol, src.size() - ol - cl));
}

// How the line ends: "...", "!", "?", "!?", "...!" or ".", or "".
std::string line_ending(std::string inner) {
    std::string marks;
    for (std::string m = inner; strip_suffix(m, kMarks, 4);) {
        const std::string tail = inner.substr(m.size());
        marks = (tail[0] == '!' || starts_with(tail, "\xEF\xBC\x81") ? "!" : "?") + marks;
        inner = m;
    }
    if (marks.size() > 2) marks = marks.substr(0, 2);
    bool dots = false;
    while (strip_suffix(inner, kEllipses, 2)) dots = true;
    if (!dots && marks.empty() && ends_with(inner, "\xE3\x80\x82")) return ".";  // 。
    return (dots ? "..." : "") + marks;
}

} // namespace

std::string machine_translation_input(const std::string& ja) {
    // Ellipses at either end confuse the engine ("待って……！" comes back as
    // "I'm looking forward to it"); finalize_machine_translation puts them back.
    // Those inside the line stay: without them it does worse.
    std::string s = unwrapped(ja);
    // Ruby: 総羽愛乃《ふさばあいの》 -> 総羽愛乃 (the reading only confuses it).
    for (size_t open = s.find("《"); open != std::string::npos; open = s.find("《", open)) {
        const size_t close = s.find("》", open);
        const std::u32string before = decode(s.substr(0, open));
        const char32_t base = before.empty() ? 0 : before.back();
        if (close == std::string::npos || !((base >= 0x4E00 && base <= 0x9FFF) || base == 0x3005)) {
            open += 3;
            continue;
        }
        s.erase(open, close + 3 - open);
    }
    std::string marks;
    for (std::string m = s; strip_suffix(m, kMarks, 4); s = m) marks = s.substr(m.size()) + marks;
    while (strip_suffix(s, kEllipses, 2)) {}
    while (strip_prefix(s, kEllipses, 2)) {}
    s = trim_ja(s);
    return s.empty() ? unwrapped(ja) : s + marks;
}

namespace {

// Phrases the ja->en model learned from web pages and gives for short lines
// it can't translate (うん -> "Home", 待って！ -> "Contact Us"), with the
// words that would make them a translation after all (近い -> "Close").
struct WebJunk {
    const char* en;
    std::vector<const char*> unless;
};
const WebJunk kWebJunk[] = {
    {"home", {"ホーム", "家", "帰", "実家", "故郷"}},
    {"close", {"近", "閉", "クローズ", "接戦", "惜し"}},
    {"comment", {"コメント", "感想"}},
    {"others", {"他", "ほか", "別"}},
    {"contact us", {"連絡", "問い合わせ", "コンタクト"}},
};

// Whether the engine translated nothing: no English came back ("お" for
// おはよう, as it copies what it can't translate), or a web phrase.
bool machine_translation_failed(const std::string& inner, const std::string& en) {
    if (std::none_of(en.begin(), en.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); }))
        return true;
    std::string bare;
    for (char c : en) {
        if (std::isalpha(static_cast<unsigned char>(c)) || c == ' ')
            bare += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    bare = trim(bare);
    for (const WebJunk& j : kWebJunk) {
        if (bare != j.en) continue;
        return std::none_of(j.unless.begin(), j.unless.end(),
                            [&](const char* w) { return inner.find(w) != std::string::npos; });
    }
    return false;
}

} // namespace

std::string finalize_machine_translation(const std::string& ja, const std::string& mt) {
    // Japanese punctuation the engine copied; Japanese words it left
    // untranslated stand apart from the English ("theテント" -> "the テント").
    std::string s;
    auto japanese = [](char32_t c) { return (c >= 0x3041 && c <= 0x30FF) || (c >= 0x4E00 && c <= 0x9FFF) || c == 0x3005; };
    auto latin = [](char32_t c) { return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z'); };
    char32_t prev = 0;
    for (char32_t c : decode(trim(mt))) {
        if ((japanese(c) && latin(prev)) || (latin(c) && japanese(prev))) s += ' ';
        prev = c;
        switch (c) {
        case U'。': s += "."; break;
        case U'、': s += ", "; break;
        case U'！': s += "!"; break;
        case U'？': s += "?"; break;
        case U'：': s += ": "; break;
        case U'；': s += "; "; break;
        case U'「': case U'」': case U'『': case U'』': s += "\""; break;
        case U'（': s += "("; break;
        case U'）': s += ")"; break;
        case U'～': case U'〜': s += "~"; break;
        case U'…': case U'‥': s += "..."; break;
        case U'　': s += " "; break;
        case U'’': s += "'"; break;  // ’
        default: append_utf8(s, c); break;
        }
    }
    // "......" (from ……) -> "...", "  " -> " ", no space before , . ! ?
    std::string t;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s.compare(i, 4, "....") == 0) {
            size_t j = i;
            while (j < s.size() && s[j] == '.') ++j;
            t += "...";
            i = j - 1;
            continue;
        }
        if (s[i] == ' ' && (t.empty() || t.back() == ' ')) continue;
        if ((s[i] == ',' || s[i] == '.' || s[i] == '!' || s[i] == '?') && !t.empty() && t.back() == ' ') t.pop_back();
        t += s[i];
    }
    s = trim(t);
    // "Miyu...Where" -> "Miyu... Where"
    for (size_t p = s.find("..."); p != std::string::npos; p = s.find("...", p + 3)) {
        if (p > 0 && is_ascii_word(s[p - 1]) && p + 3 < s.size() && is_ascii_word(s[p + 3])) s.insert(p + 3, " ");
    }

    const Wrap* w = line_wrap(trim_ja(ja));
    const std::string inner = unwrapped(ja);
    // Quotes the engine put around the whole line itself.
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"' && s.find('"', 1) == s.size() - 1)
        s = trim(s.substr(1, s.size() - 2));
    // Dots left alone ("....." for どうしよう……) say nothing.
    if (s.find_first_not_of(". ") == std::string::npos) s.clear();
    if (s.empty()) return s;
    // Nothing translated: the line itself says more than a fragment of it, or
    // a phrase that isn't in it.
    if (machine_translation_failed(inner, s)) return w ? w->open_en + inner + w->close_en : inner;

    // The end of the line: the engine drops ? and ! and the ellipses that
    // machine_translation_input took off, or ends with "." instead.
    const std::string end = line_ending(inner);
    if (!end.empty()) {
        std::string body = s;
        while (!body.empty() && (body.back() == '.' || body.back() == '!' || body.back() == '?')) body.pop_back();
        const std::string had = s.substr(body.size());
        // Keep the engine's own ending when it says as much; else the source's.
        if (!body.empty() && (had.empty() || had == "." || (end.find("...") == 0 && had.find("...") != 0))) s = body + end;
    }
    // "……はい" -> "...Yes"
    std::string lead = inner;
    if (strip_prefix(lead, kEllipses, 2) && s.compare(0, 1, ".") != 0) s = "..." + s;
    const size_t first = s.find_first_not_of(".");
    if (first != std::string::npos && s[first] >= 'a' && s[first] <= 'z') s[first] = static_cast<char>(s[first] - 32);
    return w ? w->open_en + s + w->close_en : s;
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
