#include "../src/hook/aokana_text.h"
#include "check.h"

using namespace vnhook;

TEST(aokana_part_picks_one_language) {
    const std::u16string line = u"...I need to go now.␂「……そろそろ、行かなきゃ」␂「……我差不多该走了」␂「……我差不多該走了」";
    CHECK(aokana_part(line, AokanaLang::English) == u"...I need to go now.");
    CHECK(aokana_part(line, AokanaLang::Japanese) == u"「……そろそろ、行かなきゃ」");
    CHECK(aokana_part(line, AokanaLang::ChineseSimplified) == u"「……我差不多该走了」");
    CHECK(aokana_part(line, AokanaLang::ChineseTraditional) == u"「……我差不多該走了」");

    // Narration has an empty speaker in every language.
    CHECK(aokana_part(u"␂␂␂", AokanaLang::Japanese).empty());
    // Without separators a string is the same in every language.
    CHECK(aokana_part(u"BGM", AokanaLang::Japanese) == u"BGM");
    CHECK(aokana_part(u"", AokanaLang::English).empty());
    // Too few parts: nothing for the missing languages.
    CHECK(aokana_part(u"Girl␂女の子", AokanaLang::Japanese) == u"女の子");
    CHECK(aokana_part(u"Girl␂女の子", AokanaLang::ChineseTraditional).empty());
}

TEST(aokana_clean_undoes_markup_and_escapes) {
    // Two speakers at once: a hidden <T 0> tag and an escaped line break.
    CHECK(aokana_clean(u"「……はい？」<T 0>\\n「……え？」") == "「……はい？」\n「……え？」");
    CHECK(aokana_clean(u"「窓果は<color=#FF0000>煉獄味噌煮込みうどん</color>にするとして」") ==
          "「窓果は煉獄味噌煮込みうどんにするとして」");
    CHECK(aokana_clean(u"<i>Hic</i>... <I>Ow!</I>") == "Hic... Ow!");
    CHECK(aokana_clean(u"Wait--what?") == "Wait—what?");
    // English narration starts with an ideographic space.
    CHECK(aokana_clean(u"　When I was a kid, I thought myself invincible.") ==
          "When I was a kid, I thought myself invincible.");
    // Not tags.
    CHECK(aokana_clean(u"a < b, <3, x<y") == "a < b, <3, x<y");
    CHECK(aokana_clean(u"<unterminated") == "<unterminated");
}

TEST(aokana_clean_treats_history_lines_like_script_lines) {
    // UIAdv.prepTextTags, which the message history and saves keep.
    const std::u16string script = u"<i>Hic</i>... Wait--a well-known\\nplace.";
    const std::u16string shown = u"<i>Hic</i><size=10> </size>... Wait—a well‑known\nplace.";
    CHECK(aokana_clean(script) == "Hic... Wait—a well-known\nplace.");
    CHECK(aokana_clean(shown) == aokana_clean(script));
}
