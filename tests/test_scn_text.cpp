#include "../src/hook/scn_text.h"
#include "check.h"

using namespace vnhook;

// Lines from Senren＊Banka's scene files.
TEST(scn_clean_joins_readings_into_words) {
    CHECK(scn_clean(u"「[し]志[な]那[つ]都荘まで行って欲しいんですけど」") == "「志那都《しなつ》荘まで行って欲しいんですけど」");
    CHECK(scn_clean(u"この人は、[ま]馬[にわ]庭[ろ]芦[か]花。") == "この人は、馬庭芦花《まにわろか》。");
    // Readings spread over the characters with padding, or covering more.
    CHECK(scn_clean(u"[くら]鞍[ま]馬[　げんじ　]玄[　ゅう]十[　ろう]郎") == "鞍馬玄十郎《くらまげんじゅうろう》");
    CHECK(scn_clean(u"「名前は、[りゅうせい,1]龍成君。") == "「名前は、龍成《りゅうせい》君。");
    CHECK(scn_clean(u"[x,3]ab") == "ab《x》");
    CHECK(scn_clean(u"「ぅっ……く……[ひは]痛[い]い……」") == "「ぅっ……く……痛い《ひはい》……」");
    // Emphasis dots are not readings.
    CHECK(scn_clean(u"[・]当[・]た[・]っ[・]て[・]る感触") == "当たってる感触");
    CHECK(scn_clean(u"[・]当[・]た[ひと]人") == "当た人《ひと》");
}

TEST(scn_clean_drops_style_codes_and_undoes_escapes) {
    CHECK(scn_clean(u"%138;なんじゃこりゃあ！？") == "なんじゃこりゃあ！？");
    CHECK(scn_clean(u"こだわっていて%84;……ぶつぶつ……%;」") == "こだわっていて……ぶつぶつ……」");
    CHECK(scn_clean(u"路線バスが\\n１時間に一本。") == "路線バスが\n１時間に一本。");
    CHECK(scn_clean(u"There's enough to cover... 70\\% of the mountain?") ==
          "There's enough to cover... 70% of the mountain?");
    CHECK(scn_clean(u"I'm busy this year. ") == "I'm busy this year.");
    // Italics (OPPAI Academy), also right before a semicolon.
    CHECK(scn_clean(u"\"But, that's not the point! You're pushing %i1me%r to open that chest\"") ==
          "\"But, that's not the point! You're pushing me to open that chest\"");
    CHECK(scn_clean(u"Not %i1that%r; %i1this;") == "Not that; this;");
    CHECK(scn_clean(u"I can't%r ride. 300\\% rate-up") == "I can't ride. 300% rate-up");
    // Not markup.
    CHECK(scn_clean(u"<Koharu> I can come right away!") == "<Koharu> I can come right away!");
    CHECK(scn_clean(u"50% off; [unclosed") == "50% off; [unclosed");
    CHECK(scn_clean(u"ends with [x]") == "ends with [x]");
    CHECK(scn_clean(u"").empty());
}
