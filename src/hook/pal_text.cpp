#include "pal_text.h"

#include "../common/utf.h"

namespace vnhook {

std::string pal_clean(const std::u16string& s) {
    std::u16string out;
    std::u16string reading;  // of the open <r…> span, attached when </r> closes it
    bool in_ruby = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char16_t c = s[i];
        if (c == u'%' && i + 1 < s.size() && s[i + 1] >= u'0' && s[i + 1] <= u'9') {
            if (s[i + 1] == u'0') out += u'♥';
            ++i;
            continue;
        }
        if (c != u'<') {
            out += c;
            continue;
        }
        const size_t end = s.find(u'>', i + 1);
        if (end == std::u16string::npos) {
            out += s.substr(i);
            break;
        }
        const std::u16string tag = s.substr(i + 1, end - i - 1);
        i = end;
        if (tag == u"br" || tag == u"BR") {
            out += u'\n';
        } else if (tag == u"/r") {
            if (in_ruby && !reading.empty()) out += u"《" + reading + u"》";
            in_ruby = false;
            reading.clear();
        } else if (!tag.empty() && tag[0] == u'r' && tag != u"reset") {
            in_ruby = true;
            reading = tag.substr(1);
        }
        // Anything else (<sN>, </s>, <c…>, </c>, <center>, <reset>) only styles the text.
    }
    return utf16_to_utf8(out);
}

} // namespace vnhook
