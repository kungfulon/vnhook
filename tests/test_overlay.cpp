#include <cmath>

#include "../src/hook/frame_limit.h"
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
    OverlayStyle s = parse_overlay_style("", "", "", "", "", "", "", "", "");
    CHECK(s.enabled && s.toggle_key == 0x78 && s.anchor_bottom);
    s = parse_overlay_style("0", "Arial", "Meiryo", "0.05", "2.5", "top", "0.1", "0.5", "F12");
    CHECK(!s.enabled && s.font == "Arial" && s.font_size == 0.05 && s.width == 0.78);  // 2.5 out of range
    CHECK(!s.anchor_bottom && s.y == 0.1 && s.opacity == 0.5 && s.toggle_key == 0x7B);
    CHECK(parse_overlay_style("", "", "", "", "", "", "", "", "t").toggle_key == 'T');
    CHECK(parse_overlay_style("", "", "", "", "", "", "", "", "none").toggle_key == 0);
}

TEST(frame_pacer_schedule) {
    using namespace std::chrono;
    using clock = FramePacer::clock;
    const auto ms = [](double v) { return duration_cast<clock::duration>(duration<double, std::milli>(v)); };
    const auto near = [&](clock::duration d, double expect_ms) {
        return std::abs(duration<double, std::milli>(d).count() - expect_ms) < 0.01;
    };

    FramePacer off;
    CHECK(!off.enabled());
    CHECK(off.before_present(clock::now()) == clock::duration::zero());

    FramePacer p(60);
    const clock::time_point t0{};
    // First frame goes out at once; a game rendering at 120 fps then waits
    // for the rest of each 16.7 ms frame.
    CHECK(near(p.before_present(t0), 0));
    CHECK(near(p.before_present(t0 + ms(8.33)), 16.667 - 8.33));
    CHECK(near(p.before_present(t0 + ms(16.667 + 8.33)), 16.667 - 8.33));
    // A slow frame (20 ms late into the next slot) is not waited for, and the
    // schedule keeps its phase: the following frame waits less.
    CHECK(near(p.before_present(t0 + ms(3 * 16.667 + 5)), 0));
    CHECK(near(p.before_present(t0 + ms(3 * 16.667 + 5 + 8.33)), 16.667 - 5 - 8.33));
    // After a long stall (loading), it restarts instead of rushing frames out.
    CHECK(near(p.before_present(t0 + ms(1000)), 0));
    CHECK(near(p.before_present(t0 + ms(1001)), 15.667));
}

TEST(frame_limit_parsing) {
    CHECK(parse_frame_limit("") == 0);
    CHECK(parse_frame_limit("off") == 0);
    CHECK(parse_frame_limit("0") == 0);
    CHECK(parse_frame_limit("60") == 60);
    CHECK(parse_frame_limit("3") == 10);
    CHECK(parse_frame_limit("100000") == 1000);
}
