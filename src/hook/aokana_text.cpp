#include "aokana_text.h"

#include "../common/utf.h"

namespace vnhook {

namespace {

constexpr char16_t kSeparator = u'␂';
constexpr char16_t kNoBreakHyphen = u'‑';
constexpr char16_t kEmDash = u'—';
constexpr char16_t kIdeographicSpace = u'　';

void replace_all(std::u16string& s, const std::u16string& from, const std::u16string& to) {
    for (size_t i = s.find(from); i != std::u16string::npos; i = s.find(from, i + to.size())) {
        s.replace(i, from.size(), to);
    }
}

bool is_tag_start(char16_t c) {
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || c == u'/';
}

bool is_space(char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\r' || c == u'\n' || c == kIdeographicSpace;
}

} // namespace

std::u16string aokana_part(const std::u16string& s, AokanaLang lang) {
    size_t begin = 0;
    for (int i = 0; i < static_cast<int>(lang); ++i) {
        const size_t sep = s.find(kSeparator, begin);
        if (sep == std::u16string::npos) return i == 0 ? s : std::u16string();
        begin = sep + 1;
    }
    const size_t end = s.find(kSeparator, begin);
    return s.substr(begin, end == std::u16string::npos ? std::u16string::npos : end - begin);
}

std::string aokana_clean(const std::u16string& in) {
    std::u16string s = in;
    // What UIAdv.prepTextTags adds for display; history entries keep it.
    replace_all(s, u"<size=10> </size>", u"");
    replace_all(s, u"\\n", u"\n");
    replace_all(s, u"--", std::u16string(1, kEmDash));

    std::u16string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char16_t c = s[i];
        if (c == u'<' && i + 1 < s.size() && is_tag_start(s[i + 1])) {
            const size_t close = s.find_first_of(u"<>", i + 1);
            if (close != std::u16string::npos && s[close] == u'>') {
                i = close;
                continue;
            }
        }
        out += c == kNoBreakHyphen ? u'-' : c;
    }
    size_t b = 0, e = out.size();
    while (b < e && is_space(out[b])) ++b;
    while (e > b && is_space(out[e - 1])) --e;
    return utf16_to_utf8(out.substr(b, e - b));
}

} // namespace vnhook
