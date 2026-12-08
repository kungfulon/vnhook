#include "luca_text.h"

#include "../common/utf.h"

namespace vnhook {

namespace {

constexpr char16_t kIdeographicSpace = u'　';
constexpr char16_t kEmphasisDot = u'・';

bool is_space(char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\r' || c == u'\n' || c == kIdeographicSpace;
}

bool is_digit(char16_t c) {
    return c >= u'0' && c <= u'9';
}

std::u16string trim(const std::u16string& s) {
    size_t b = 0, e = s.size();
    while (b < e && is_space(s[b])) ++b;
    while (e > b && is_space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// The index just past a group such as "(060)" that starts at `i`, or `i` if
// there is none.
size_t skip_group(const std::u16string& s, size_t i, char16_t open, char16_t close) {
    if (i >= s.size() || s[i] != open) return i;
    const size_t end = s.find(close, i + 1);
    return end == std::u16string::npos ? i : end + 1;
}

size_t skip_digits(const std::u16string& s, size_t i) {
    while (i < s.size() && is_digit(s[i])) ++i;
    return i;
}

char16_t plain(char16_t c) {
    switch (c) {
    case u'❝': return u'“';
    case u'❞': return u'”';
    case u'❛': return u'‘';
    case u'❜': return u'’';
    case u'﹣': return u'-';
    default: return c;
    }
}

std::u16string clean(const std::u16string& s);

// The reading of a $[base$/reading$] span, or "" for emphasis dots.
std::u16string reading(const std::u16string& r) {
    if (r.compare(0, 2, u"$A") == 0) return {};
    std::u16string out;
    bool dots_only = true;
    for (char16_t c : clean(r)) {
        if (c == u'_' || is_space(c)) continue;
        if (c != kEmphasisDot) dots_only = false;
        out += c;
    }
    return dots_only ? std::u16string() : out;
}

std::u16string clean(const std::u16string& s) {
    std::u16string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] != u'$' || i + 1 >= s.size()) {
            out += plain(s[i++]);
            continue;
        }
        const size_t code = i + 2;  // just past "$x"
        switch (s[i + 1]) {
        case u'[': {
            const size_t close = s.find(u"$]", code);
            if (close == std::u16string::npos) {
                i = code;
                break;
            }
            const std::u16string inner = s.substr(code, close - code);
            const size_t slash = inner.find(u"$/");
            if (slash == std::u16string::npos) {
                out += clean(inner);  // emphasis: $[$bって$]
            } else {
                out += clean(inner.substr(0, slash));
                const std::u16string r = reading(inner.substr(slash + 2));
                if (!r.empty()) out += u'《' + r + u'》';
            }
            i = close + 2;
            break;
        }
        case u'S': {  // size: $S(060) ... $S, $S056 ... $S000, $SU(24)
            size_t j = code;
            while (j < s.size() && s[j] >= u'A' && s[j] <= u'Z') ++j;
            i = j < s.size() && s[j] == u'(' ? skip_group(s, j, u'(', u')') : skip_digits(s, code);
            break;
        }
        case u'C':  // colour: $C[ffff00] ... $C[]
            i = skip_group(s, code, u'[', u']');
            break;
        case u'A':  // alignment: $A(2), $A4
            i = s.size() > code && s[code] == u'(' ? skip_group(s, code, u'(', u')') : skip_digits(s, code);
            break;
        case u'I':  // indent: $I0{1}
            i = skip_group(s, skip_digits(s, code), u'{', u'}');
            break;
        case u'(': {  // a script variable, such as a name the player set
            const size_t end = skip_group(s, i + 1, u'(', u')');
            if (end == i + 1) {
                out += s[i++];
            } else {
                i = end;
            }
            break;
        }
        case u'n':
            out += u'\n';
            i = code;
            break;
        case u'd':  // the same line again for a second speaker's voice
            return out;
        case u']':
        case u'/':
        case u'b':  // emphasis
        case u'w':
            i = code;
            break;
        default:
            out += s[i++];
            break;
        }
    }
    return out;
}

} // namespace

LucaLine luca_line(const std::u16string& s) {
    std::u16string body = s;
    LucaLine line;
    if (!s.empty() && s[0] == u'@') {
        const size_t end = s.find(u'@', 1);
        if (end != std::u16string::npos) {
            line.name = utf16_to_utf8(trim(clean(s.substr(1, end - 1))));
            body = s.substr(end + 1);
        }
    }
    line.text = utf16_to_utf8(trim(clean(body)));
    return line;
}

std::vector<std::string> luca_options(const std::u16string& s) {
    std::vector<std::string> out;
    if (s.empty()) return out;
    size_t begin = 0;
    for (;;) {
        const size_t sep = s.find(u"$d", begin);
        std::u16string option = s.substr(begin, sep == std::u16string::npos ? std::u16string::npos : sep - begin);
        if (option.compare(0, 2, u"[(") == 0) {
            // The condition for showing the option: [(#6046),]
            const size_t close = option.find(u']');
            if (close != std::u16string::npos) option.erase(0, close + 1);
        }
        out.push_back(utf16_to_utf8(trim(clean(option))));
        if (sep == std::u16string::npos) break;
        begin = sep + 2;
    }
    return out;
}

} // namespace vnhook
