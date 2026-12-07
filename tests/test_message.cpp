#include "../src/hook/message.h"
#include "check.h"

using namespace vnhook;

namespace {
const std::u16string kEmpty;
}

// 愛に敗れてさすらう男、速川麦 with ティアーズブラッド over 速川麦, as the engine prints it.
TEST(message_joins_pieces_and_furigana) {
    MessageAssembler a;
    MessageAssembler::Message m;
    const std::u16string first = u"愛に敗れてさすらう男、";
    a.add_text(first, &kEmpty, 4, 251, 1000);
    a.set_ruby(u"ティアーズブラッド");
    a.add_text(u"速川麦", &first, 4, 252, 1001);
    CHECK(!a.take_ready(1020, 40, m));  // still within the quiet period
    CHECK(a.take_ready(1041, 40, m));
    CHECK(m.text ==
          "\xE6\x84\x9B\xE3\x81\xAB\xE6\x95\x97\xE3\x82\x8C\xE3\x81\xA6\xE3\x81\x95\xE3\x81\x99\xE3\x82\x89\xE3\x81\x86"
          "\xE7\x94\xB7\xE3\x80\x81\xE9\x80\x9F\xE5\xB7\x9D\xE9\xBA\xA6\xE3\x80\x8A\xE3\x83\x86\xE3\x82\xA3\xE3\x82\xA2"
          "\xE3\x83\xBC\xE3\x82\xBA\xE3\x83\x96\xE3\x83\xA9\xE3\x83\x83\xE3\x83\x89\xE3\x80\x8B");
    CHECK(m.scene == 4 && m.line == 251 && !m.update && m.name.empty());
    CHECK(!a.take_ready(5000, 40, m));  // handed out once
}

TEST(message_names_updates_and_new_pages) {
    MessageAssembler a;
    MessageAssembler::Message m;
    a.set_name(u"Rikka");
    a.add_text(u"A", &kEmpty, 1, 1, 0);
    CHECK(a.take_ready(100, 40, m) && m.name == "Rikka" && m.text == "A" && !m.update);
    // A piece after an inline pause continues the same message.
    const std::u16string before = u"A";
    a.add_text(u"B", &before, 1, 2, 2000);
    CHECK(a.take_ready(2100, 40, m) && m.name == "Rikka" && m.text == "AB" && m.update);
    // The engine cleared its buffer: a new message, narration this time.
    a.add_text(u"C", &kEmpty, 1, 3, 3000);
    CHECK(a.take_ready(3000, 0, m) && m.name.empty() && m.text == "C" && !m.update);
}

TEST(message_resyncs_with_engine_copy) {
    MessageAssembler a;
    MessageAssembler::Message m;
    // Joined mid-message: the engine already shows text we never saw.
    const std::u16string shown = u"X";
    a.add_text(u"Y", &shown, -1, -1, 0);
    CHECK(a.take_ready(0, 0, m) && m.text == "XY");
    // Without the engine copy every piece is its own message.
    a.add_text(u"P", nullptr, -1, -1, 10);
    a.add_text(u"Q", nullptr, -1, -1, 11);
    CHECK(a.take_ready(100, 40, m) && m.text == "Q");
}
