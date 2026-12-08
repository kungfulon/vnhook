#include "overlay.h"

#include <cctype>
#include <cstdlib>

namespace vnhook {

bool OverlayContent::empty() const {
    if (!text.empty()) return false;
    for (const auto& c : choices) {
        if (!c.empty()) return false;
    }
    return true;
}

namespace {

double fraction(const std::string& s, double def, double lo, double hi) {
    if (s.empty()) return def;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return (*end || v < lo || v > hi) ? def : v;
}

// "F9", "F12", "T", "0x78", "none".
int parse_key(std::string s, int def) {
    if (s.empty()) return def;
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (s == "NONE" || s == "0") return 0;
    if (s.size() >= 2 && s[0] == 'F' && std::isdigit(static_cast<unsigned char>(s[1]))) {
        int n = std::atoi(s.c_str() + 1);
        return n >= 1 && n <= 24 ? 0x70 + n - 1 : def;
    }
    if (s.size() == 1 && std::isalnum(static_cast<unsigned char>(s[0]))) return s[0];
    if (s.compare(0, 2, "0X") == 0) return static_cast<int>(std::strtol(s.c_str() + 2, nullptr, 16));
    return def;
}

} // namespace

OfficialOverlay parse_official_overlay(const std::string& value) {
    if (value == "en" || value == "english") return OfficialOverlay::English;
    if (value == "ja" || value == "jp" || value == "japanese") return OfficialOverlay::Japanese;
    return OfficialOverlay::Auto;
}

OverlayStyle parse_overlay_style(const std::string& enabled, const std::string& font, const std::string& font_ja,
                                 const std::string& font_size, const std::string& width, const std::string& anchor,
                                 const std::string& y, const std::string& opacity, const std::string& key) {
    OverlayStyle s;
    s.enabled = !(enabled == "0" || enabled == "false" || enabled == "off" || enabled == "no");
    if (!font.empty()) s.font = font;
    if (!font_ja.empty()) s.font_ja = font_ja;
    s.font_size = fraction(font_size, s.font_size, 0.005, 0.2);
    s.width = fraction(width, s.width, 0.1, 1.0);
    if (!anchor.empty()) s.anchor_bottom = anchor != "top";
    s.y = fraction(y, s.y, 0.0, 1.0);
    s.opacity = fraction(opacity, s.opacity, 0.0, 1.0);
    s.toggle_key = parse_key(key, s.toggle_key);
    return s;
}

void OverlayModel::on_text(int64_t seq) {
    std::lock_guard<std::mutex> lock(mu_);
    text_seq_ = seq;
    content_ = OverlayContent();
    choice_seqs_.clear();
    ++version_;
}

void OverlayModel::on_choice(int64_t seq, int64_t index) {
    std::lock_guard<std::mutex> lock(mu_);
    if (index == 0) {
        choice_seqs_.clear();
        content_.choices.clear();
    }
    choice_seqs_.push_back(seq);
    content_.choices.emplace_back();
    ++version_;
}

void OverlayModel::on_translation(int64_t seq, const std::string& name, const std::string& text) {
    std::lock_guard<std::mutex> lock(mu_);
    if (seq == text_seq_) {
        content_.name = name;
        content_.text = text;
        ++version_;
        return;
    }
    for (size_t i = 0; i < choice_seqs_.size(); ++i) {
        if (choice_seqs_[i] == seq) {
            content_.choices[i] = text;
            ++version_;
            return;
        }
    }
}

bool OverlayModel::changed_since(uint64_t& version, OverlayContent& out) {
    std::lock_guard<std::mutex> lock(mu_);
    if (version == version_) return false;
    version = version_;
    out = content_;
    return true;
}

OverlayModel& overlay_model() {
    static OverlayModel* m = new OverlayModel();  // never destroyed: hooks may fire at exit
    return *m;
}

} // namespace vnhook
