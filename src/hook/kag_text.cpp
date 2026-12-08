#include "kag_text.h"

#include "../common/utf.h"

namespace vnhook {

namespace {

// Readings made only of dots mark emphasis (傍点), not pronunciation.
bool is_emphasis(const std::u16string& reading) {
    for (char16_t c : reading) {
        if (c != u'・' && c != u'･' && c != u'﹅' && c != u'•') return false;
    }
    return true;
}

std::u16string ascii_lower(std::u16string s) {
    for (auto& c : s) {
        if (c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c - u'A' + u'a');
    }
    return s;
}

bool is_space(char16_t c) { return c == u' ' || c == u'\t' || c == u'　'; }

struct Tag {
    std::u16string name;
    std::u16string text;  // the `text` attribute
};

// Parses the tag starting at s[i] == '['. Returns the index after its ']',
// or npos if the tag is not closed on this line.
size_t parse_tag(const std::u16string& s, size_t i, Tag& tag) {
    size_t p = i + 1;
    auto skip_space = [&] {
        while (p < s.size() && is_space(s[p])) ++p;
    };
    skip_space();
    const size_t name_start = p;
    while (p < s.size() && !is_space(s[p]) && s[p] != u']') ++p;
    tag.name = ascii_lower(s.substr(name_start, p - name_start));
    for (;;) {
        skip_space();
        if (p >= s.size()) return std::u16string::npos;
        if (s[p] == u']') return p + 1;
        const size_t key_start = p;
        while (p < s.size() && s[p] != u'=' && !is_space(s[p]) && s[p] != u']') ++p;
        const std::u16string key = s.substr(key_start, p - key_start);
        skip_space();
        std::u16string value;
        if (p < s.size() && s[p] == u'=') {
            ++p;
            skip_space();
            if (p < s.size() && (s[p] == u'"' || s[p] == u'\'')) {
                const char16_t quote = s[p++];
                const size_t start = p;
                while (p < s.size() && s[p] != quote) ++p;
                value = s.substr(start, p - start);
                if (p < s.size()) ++p;
            } else {
                const size_t start = p;
                while (p < s.size() && !is_space(s[p]) && s[p] != u']') ++p;
                value = s.substr(start, p - start);
            }
        }
        if (key == u"text") tag.text = value;
    }
}

std::u16string trim_lines(const std::u16string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == u'\n' || s[b] == u'\r')) ++b;
    while (e > b && (s[e - 1] == u'\n' || s[e - 1] == u'\r')) --e;
    return s.substr(b, e - b);
}

} // namespace

std::u16string kag_line_text(const std::u16string& rest) {
    std::u16string out, ruby;
    auto put = [&](char16_t c) {
        out += c;
        if (!ruby.empty()) out += u"《" + ruby + u"》";
        ruby.clear();
    };
    for (size_t i = 0; i < rest.size();) {
        if (rest[i] != u'[') {
            put(rest[i++]);
            continue;
        }
        if (i + 1 < rest.size() && rest[i + 1] == u'[') {  // "[[" is a literal '['
            put(u'[');
            i += 2;
            continue;
        }
        Tag tag;
        const size_t next = parse_tag(rest, i, tag);
        if (next == std::u16string::npos) break;
        i = next;
        const std::u16string& n = tag.name;
        if (n == u"l" || n == u"p" || n == u"s" || n == u"cm" || n == u"ct" || n == u"er") break;
        if (n == u"r") {
            out += u'\n';
        } else if (n == u"ruby" || n == u"rb") {  // rb: the usual name of a ruby macro
            ruby = is_emphasis(tag.text) ? std::u16string() : tag.text;
        }
    }
    return out;
}

void KagText::set_ruby(const std::u16string& reading) {
    ruby_ = is_emphasis(reading) ? std::u16string() : reading;
}

void KagText::append(const std::u16string& piece) {
    text_ += piece;
    if (!ruby_.empty()) text_ += u"《" + ruby_ + u"》";
    ruby_.clear();
}

bool KagText::hand_out(const std::u16string& text, Message& out) {
    const std::u16string t = trim_lines(text);
    if (t.empty() || t == shown_) return false;
    out.name = utf16_to_utf8(msg_name_);
    out.text = utf16_to_utf8(t);
    out.storage = storage_;
    out.line = line_;
    out.update = !shown_.empty();
    shown_ = t;
    return true;
}

bool KagText::add_text(const std::u16string& piece, const std::u16string* rest, const std::string& storage,
                       int64_t line, Message& out) {
    if (piece.empty()) return false;
    if (!open_) {
        open_ = true;
        waited_ = false;
        text_.clear();
        shown_.clear();
        msg_name_ = name_;
        storage_ = storage;
        line_ = line;
    }
    // Predict at the start of the message and when it goes on after an
    // inline click wait.
    const bool predict = text_.empty() || waited_;
    waited_ = false;
    append(piece);
    return predict && rest && hand_out(text_ + kag_line_text(*rest), out);
}

void KagText::line_break() {
    if (!open_) return;
    if (waited_) {
        open_ = false;  // [l][r]: the next text is a new message
        return;
    }
    text_ += u'\n';
}

bool KagText::click_wait(Message& out) {
    if (!open_ || waited_) return false;
    waited_ = true;
    return hand_out(text_, out);
}

void KagText::clear() {
    open_ = false;
    waited_ = false;
    ruby_.clear();
}

} // namespace vnhook
