// What the in-game overlay should show. Platform independent: the hooks feed
// it game events, the server feeds it translations, and a renderer polls it.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace vnhook {

struct OverlayContent {
    std::string name;                  // speaker label, may be empty
    std::string text;                  // translation of the current line
    std::vector<std::string> choices;  // translated options; "" while pending
    bool empty() const;
};

struct OverlayStyle {
    bool enabled = true;
    std::string font = "Segoe UI";
    std::string font_ja = "Meiryo UI";  // for Japanese text: its …… sits mid-line, not on the baseline
    double font_size = 0.034;   // text height as a fraction of the screen height
    double width = 0.78;        // panel width as a fraction of the screen width
    bool anchor_bottom = true;  // `y` positions the panel's bottom (true) or top edge
    double y = 0.70;            // fraction of the screen height
    double opacity = 0.75;      // panel background opacity
    int toggle_key = 0x78;      // virtual-key code (F9); 0 disables the hotkey
};

// For games that ship an official translation (Aokana, Summer Pockets
// REFLECTION BLUE), what the overlay shows. Auto: English while the game shows
// Japanese, and the Japanese original while it shows another language.
enum class OfficialOverlay { Auto, English, Japanese };

// The overlay_language value of vnhook.ini: auto (or empty), en, ja.
OfficialOverlay parse_official_overlay(const std::string& value);

// Reads overlay_* keys from vnhook.ini values.
OverlayStyle parse_overlay_style(const std::string& enabled, const std::string& font, const std::string& font_ja,
                                 const std::string& font_size, const std::string& width, const std::string& anchor,
                                 const std::string& y, const std::string& opacity, const std::string& key);

class OverlayModel {
public:
    // Game events (game thread). A new line clears the panel until its
    // translation arrives; options with index 0 start a new choice list.
    void on_text(int64_t seq);
    void on_choice(int64_t seq, int64_t index);
    // A translation for a line or option still on screen (server thread).
    void on_translation(int64_t seq, const std::string& name, const std::string& text);

    // Copies the content if it changed since `version` (renderer thread).
    bool changed_since(uint64_t& version, OverlayContent& out);

private:
    std::mutex mu_;
    uint64_t version_ = 1;
    int64_t text_seq_ = -1;
    OverlayContent content_;
    std::vector<int64_t> choice_seqs_;
};

OverlayModel& overlay_model();

} // namespace vnhook
