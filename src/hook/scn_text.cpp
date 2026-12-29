#include "scn_text.h"

#include "../common/utf.h"

namespace vnhook {

namespace {

constexpr size_t kMaxStyleCode = 8;  // %138; and the like

bool is_space(char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\r' || c == u'\n' || c == u'　';
}

bool is_emphasis(const std::u16string& reading) {
    for (char16_t c : reading) {
        if (c != u'・' && c != u'･' && c != u'﹅' && c != u'•') return false;
    }
    return true;
}

bool is_high_surrogate(char16_t c) { return c >= 0xD800 && c <= 0xDBFF; }

// [reading] or [reading,N]: the reading without its padding, and how many
// characters it covers (N more than one).
std::u16string parse_reading(const std::u16string& s, size_t& chars) {
    const size_t comma = s.find(u',');
    chars = 1;
    if (comma != std::u16string::npos) {
        size_t more = 0;
        for (size_t i = comma + 1; i < s.size() && s[i] >= u'0' && s[i] <= u'9' && more < 10; ++i) {
            more = more * 10 + (s[i] - u'0');
        }
        chars += more;
    }
    std::u16string out;
    for (char16_t c : s.substr(0, comma)) {
        if (!is_space(c)) out += c;
    }
    return out;
}

// The length in code units of `chars` characters at s[i].
size_t span_length(const std::u16string& s, size_t i, size_t chars) {
    size_t p = i;
    for (; chars > 0 && p < s.size(); --chars) p += is_high_surrogate(s[p]) && p + 1 < s.size() ? 2 : 1;
    return p - i;
}

// %;, %138;, and italics (%i1 ... %r, which take no semicolon): the length of
// the code at s[i] == '%', or 0 if it isn't one.
size_t style_code_length(const std::u16string& s, size_t i) {
    if (s.compare(i, 3, u"%i0") == 0 || s.compare(i, 3, u"%i1") == 0) return 3;
    if (s.compare(i, 2, u"%r") == 0) return 2;
    for (size_t p = i + 1; p < s.size() && p - i <= kMaxStyleCode; ++p) {
        if (s[p] == u';') return p - i + 1;
        if (!(s[p] >= u'0' && s[p] <= u'9') && !(s[p] >= u'a' && s[p] <= u'z') && !(s[p] >= u'A' && s[p] <= u'Z')) {
            return 0;
        }
    }
    return 0;
}

} // namespace

std::string scn_clean(const std::u16string& s) {
    std::u16string out, base, reading;  // base and reading: the word being read
    auto close_word = [&] {
        if (base.empty()) return;
        out += base;
        if (!reading.empty()) out += u"《" + reading + u"》";
        base.clear();
        reading.clear();
    };
    for (size_t i = 0; i < s.size(); ++i) {
        const char16_t c = s[i];
        if (c == u'[') {
            const size_t close = s.find(u']', i + 1);
            if (close != std::u16string::npos && close + 1 < s.size()) {
                size_t chars = 1;
                const std::u16string r = parse_reading(s.substr(i + 1, close - i - 1), chars);
                const size_t len = span_length(s, close + 1, chars);
                if (r.empty() || is_emphasis(r)) {
                    close_word();
                    out += s.substr(close + 1, len);
                } else {
                    base += s.substr(close + 1, len);
                    reading += r;
                }
                i = close + len;
                continue;
            }
        }
        close_word();
        if (c == u'\\' && i + 1 < s.size()) {
            ++i;
            out += s[i] == u'n' ? u'\n' : s[i];
        } else if (const size_t n = c == u'%' ? style_code_length(s, i) : 0) {
            i += n - 1;
        } else {
            out += c;
        }
    }
    close_word();
    size_t b = 0, e = out.size();
    while (b < e && is_space(out[b])) ++b;
    while (e > b && is_space(out[e - 1])) --e;
    return utf16_to_utf8(out.substr(b, e - b));
}

} // namespace vnhook
