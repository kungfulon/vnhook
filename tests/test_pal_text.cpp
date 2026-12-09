#include "../src/hook/pal_text.h"
#include "check.h"

using namespace vnhook;

// Lines from Koi x Shin Ai Kanojo's TEXT.DAT.
TEST(pal_clean_keeps_plain_lines) {
    CHECK(pal_clean(u"昔から、無口な子供だった。") == "昔から、無口な子供だった。");
    CHECK(pal_clean(u"「「うん！？」」") == "「「うん！？」」");
    CHECK(pal_clean(u"星奏＆彩音") == "星奏＆彩音");
    CHECK(pal_clean(u"").empty());
}

TEST(pal_clean_puts_readings_inline) {
    CHECK(pal_clean(u"何かの<rかいぎゃく>諧謔</r>というわけでもないらしい。") == "何かの諧謔《かいぎゃく》というわけでもないらしい。");
    CHECK(pal_clean(u"「どうも、うち、<rきさらぎ>如月</r><rなつこ>奈津子</r>って言います」") ==
          "「どうも、うち、如月《きさらぎ》奈津子《なつこ》って言います」");
    CHECK(pal_clean(u"<rみかげがおか>『御影ヶ丘学園』</r>、") == "『御影ヶ丘学園』《みかげがおか》、");
    // A span the engine can't close draws no reading.
    CHECK(pal_clean(u"<rよみ>本文") == "本文");
    CHECK(pal_clean(u"本文</r>") == "本文");
}

TEST(pal_clean_drops_style_tags) {
    CHECK(pal_clean(u"<s36>「新堂ですが！！！」</s>") == "「新堂ですが！！！」");
    CHECK(pal_clean(u"<c#ff0000#000000>赤</c>と<reset>普通") == "赤と普通");
    CHECK(pal_clean(u"<center>タイトル") == "タイトル");
    CHECK(pal_clean(u"ウィンドウの<br>濃さを調整") == "ウィンドウの\n濃さを調整");
    CHECK(pal_clean(u"a < b") == "a < b");
}

TEST(pal_clean_turns_extra_glyphs_into_text) {
    CHECK(pal_clean(u"「あっくん%0」") == "「あっくん♥」");
    CHECK(pal_clean(u"汗%2") == "汗");
    CHECK(pal_clean(u"100%") == "100%");
    CHECK(pal_clean(u"％0") == "％0");
}
