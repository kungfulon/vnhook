#include "../src/hook/overlay.h"
#include "check.h"

using namespace vnhook;

TEST(overlay_shows_only_translations_for_current_line) {
    OverlayModel m;
    uint64_t v = 0;
    OverlayContent c;
    m.on_text(5);
    CHECK(m.changed_since(v, c) && c.empty());
    m.on_translation(4, "Old", "stale line");  // superseded line: ignored
    CHECK(!m.changed_since(v, c));
    m.on_translation(5, "Rikka", "\"Hello.\"");
    CHECK(m.changed_since(v, c) && c.name == "Rikka" && c.text == "\"Hello.\"");
    m.on_text(6);  // next line clears the panel
    CHECK(m.changed_since(v, c) && c.empty());
}

TEST(overlay_choices_fill_in_any_order) {
    OverlayModel m;
    uint64_t v = 0;
    OverlayContent c;
    m.on_text(1);
    m.on_choice(2, 0);
    m.on_choice(3, 1);
    m.on_translation(3, "", "Stay");
    CHECK(m.changed_since(v, c) && c.choices.size() == 2 && c.choices[0].empty() && c.choices[1] == "Stay");
    CHECK(!c.empty());
    m.on_choice(4, 0);  // a new menu replaces the old options
    CHECK(m.changed_since(v, c) && c.choices.size() == 1);
}

TEST(overlay_style_parsing) {
    OverlayStyle s = parse_overlay_style("", "", "", "", "", "", "", "");
    CHECK(s.enabled && s.toggle_key == 0x78 && s.anchor_bottom);
    s = parse_overlay_style("0", "Arial", "0.05", "2.5", "top", "0.1", "0.5", "F12");
    CHECK(!s.enabled && s.font == "Arial" && s.font_size == 0.05 && s.width == 0.78);  // 2.5 out of range
    CHECK(!s.anchor_bottom && s.y == 0.1 && s.opacity == 0.5 && s.toggle_key == 0x7B);
    CHECK(parse_overlay_style("", "", "", "", "", "", "", "t").toggle_key == 'T');
    CHECK(parse_overlay_style("", "", "", "", "", "", "", "none").toggle_key == 0);
}
