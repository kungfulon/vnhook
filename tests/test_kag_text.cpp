#include "../src/common/utf.h"
#include "../src/hook/kag_text.h"
#include "check.h"

using namespace vnhook;

namespace {

std::u16string u16(const std::string& s) { return utf8_to_utf16(s); }

// Feeds a line the way the TJS side does: every drawn character, the first
// with the rest of its scenario line (the text after it, then `tags`).
bool draw(KagText& k, const std::u16string& text, KagText::Message& out, const std::u16string& tags = u"") {
    bool early = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const std::u16string rest = text.substr(i + 1) + tags;
        KagText::Message m;
        if (k.add_text(text.substr(i, 1), i == 0 ? &rest : nullptr, "script/1_1.ks", 7, m)) {
            out = m;
            early = true;
        }
    }
    return early;
}

} // namespace

TEST(kag_line_text_keeps_text_and_readings) {
    CHECK(kag_line_text(u"うーん……かな？」[endvoice]") == u"うーん……かな？」");
    CHECK(kag_line_text(u"[rb text=\"トライ\"]審[rb text=\"メント\"]判の日") == u"審《トライ》判《メント》の日");
    CHECK(kag_line_text(u"[ruby text=はやかわ]速川") == u"速《はやかわ》川");
    // Emphasis dots are not readings.
    CHECK(kag_line_text(u"[rb text=\"・\"]白[rb text=\"・\"]い子") == u"白い子");
    CHECK(kag_line_text(u"一行目[r]二行目") == u"一行目\n二行目");
    CHECK(kag_line_text(u"a[[b]") == u"a[b]");
    CHECK(kag_line_text(u"[FONT size=20]x[RESETFONT]y") == u"xy");
    CHECK(kag_line_text(u"[font face = 'A B' ]z") == u"z");
}

TEST(kag_line_text_stops_at_waits) {
    CHECK(kag_line_text(u"前半[l]後半") == u"前半");
    CHECK(kag_line_text(u"前半[p][cm]後半") == u"前半");
    CHECK(kag_line_text(u"閉じない[tag") == u"閉じない");
    CHECK(kag_line_text(u"") == u"");
}

TEST(kag_text_hands_out_the_line_at_its_first_character) {
    KagText k;
    KagText::Message m;
    k.set_name(u"日向子");
    CHECK(draw(k, u"「うーん……ちょっと恥ずかしい、かな？」", m, u"[endvoice]"));
    CHECK(u16(m.text) == u"「うーん……ちょっと恥ずかしい、かな？」");
    CHECK(u16(m.name) == u"日向子" && m.storage == "script/1_1.ks" && m.line == 7 && !m.update);
    // The click wait finds the same text: nothing more to send.
    CHECK(!k.click_wait(m));
}

TEST(kag_text_corrects_a_wrong_prediction_at_the_click_wait) {
    KagText k;
    KagText::Message m;
    // The engine draws more than the line predicted (e.g. text from [emb]).
    CHECK(k.add_text(u"A", nullptr, "s.ks", 1, m) == false);
    const std::u16string rest = u"B";
    CHECK(k.add_text(u"x", &rest, "s.ks", 1, m) == false);  // not the first character: no prediction
    k.clear();
    CHECK(k.add_text(u"A", &rest, "s.ks", 2, m) && u16(m.text) == u"AB");
    k.add_text(u"B", nullptr, "s.ks", 2, m);
    k.add_text(u"C", nullptr, "s.ks", 2, m);
    CHECK(k.click_wait(m) && u16(m.text) == u"ABC" && m.update && m.line == 2);
}

TEST(kag_text_without_a_line_waits_for_the_click) {
    KagText k;
    KagText::Message m;
    CHECK(!k.add_text(u"あ", nullptr, "", -1, m));
    CHECK(!k.add_text(u"い", nullptr, "", -1, m));
    CHECK(k.click_wait(m) && u16(m.text) == u"あい" && !m.update && m.name.empty());
    CHECK(!k.click_wait(m));
}

TEST(kag_text_splits_messages_at_click_wait_and_line_break) {
    KagText k;
    KagText::Message m;
    k.set_name(u"司");
    CHECK(draw(k, u"一つ目", m) && u16(m.text) == u"一つ目");
    CHECK(!k.click_wait(m));
    k.line_break();  // [l][r]
    k.set_name(u"");
    CHECK(draw(k, u"二つ目", m) && u16(m.text) == u"二つ目" && m.name.empty() && !m.update);
}

TEST(kag_text_continues_after_an_inline_wait) {
    KagText k;
    KagText::Message m;
    const std::u16string line = u"前半[l]後半";
    const std::u16string rest = line.substr(1);
    CHECK(k.add_text(u"前", &rest, "s.ks", 3, m) && u16(m.text) == u"前半");
    k.add_text(u"半", nullptr, "s.ks", 3, m);
    CHECK(!k.click_wait(m));
    // No line break: the text goes on in the same message.
    const std::u16string rest2 = u"半";
    CHECK(k.add_text(u"後", &rest2, "s.ks", 3, m) && u16(m.text) == u"前半後半" && m.update);
    k.add_text(u"半", nullptr, "s.ks", 3, m);
    CHECK(!k.click_wait(m));
}

TEST(kag_text_attaches_readings_like_the_prediction) {
    KagText k;
    KagText::Message early, at_wait;
    const std::u16string rest = u"[rb text=\"メント\"]判";
    k.set_ruby(u"トライ");
    CHECK(k.add_text(u"審", &rest, "s.ks", 1, early) && u16(early.text) == u"審《トライ》判《メント》");
    k.set_ruby(u"メント");
    k.add_text(u"判", nullptr, "s.ks", 1, at_wait);
    k.set_ruby(u"・");
    CHECK(!k.click_wait(at_wait));  // drawn text matches what was handed out
}

TEST(kag_text_line_breaks_inside_a_message) {
    KagText k;
    KagText::Message m;
    k.line_break();  // before any text: ignored
    k.add_text(u"上", nullptr, "", -1, m);
    k.line_break();
    k.add_text(u"下", nullptr, "", -1, m);
    k.line_break();
    CHECK(k.click_wait(m) && u16(m.text) == u"上\n下");
}
