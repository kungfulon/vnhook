#include "../src/hook/luca_text.h"
#include "check.h"

using namespace vnhook;

// Lines from Summer Pockets REFLECTION BLUE's SCRIPT.PAK.
TEST(luca_line_splits_off_the_speaker) {
    LucaLine ja = luca_line(u"@船内アナウンス@「まもなく鳥白町漁港に到着します」");
    CHECK(ja.name == "船内アナウンス");
    CHECK(ja.text == "「まもなく鳥白町漁港に到着します」");
    LucaLine en = luca_line(u"@Ferry Announcement@❝We will be arriving at Torishiro Fishing Port shortly.❞");
    CHECK(en.name == "Ferry Announcement");
    CHECK(en.text == "“We will be arriving at Torishiro Fishing Port shortly.”");

    LucaLine narration = luca_line(u"島の輪郭がはっきりと目にでき始めたころ。");
    CHECK(narration.name.empty());
    CHECK(narration.text == "島の輪郭がはっきりと目にでき始めたころ。");
    CHECK(luca_line(u"@Hairi & Ao@❝The hell we are!❞").name == "Hairi & Ao");
    CHECK(luca_line(u"@Half﹣Naked Guy@❝Hm?❞").name == "Half-Naked Guy");
    // A speaker the script fills in (a name variable), and an unclosed one.
    CHECK(luca_line(u"@$(110)@「えいっ」").name.empty());
    CHECK(luca_line(u"@$(110)@「えいっ」").text == "「えいっ」");
    CHECK(luca_line(u"@no end").text == "@no end");
    CHECK(luca_line(u"").text.empty());
}

TEST(luca_line_puts_readings_inline) {
    CHECK(luca_line(u"$[鳥白島$/とり_しろ_じま$]、か。").text == "鳥白島《とりしろじま》、か。");
    CHECK(luca_line(u"@羽依里@「さすがに$[下拵$/した_ごしら$]えとか難しそうだし」").text ==
          "「さすがに下拵《したごしら》えとか難しそうだし」");
    // Emphasis dots and emphasis are not readings.
    CHECK(luca_line(u"――昨夜、$[鏡子さん$/$A4・・・・$]が作ったおむすびだ。").text == "――昨夜、鏡子さんが作ったおむすびだ。");
    CHECK(luca_line(u"子供たちに混じって$[$b1人で$]ラジオ体操なんかしてるんだろう。").text ==
          "子供たちに混じって1人でラジオ体操なんかしてるんだろう。");
    CHECK(luca_line(u"@Hairi@❝This is called something like a ❛black $[$bdiamond❜...❞$]").text ==
          "“This is called something like a ‘black diamond’...”");
}

TEST(luca_line_drops_style_codes) {
    CHECK(luca_line(u"@しろは@$S(060)「どすこいっ」$S").text == "「どすこいっ」");
    CHECK(luca_line(u"@Shiroha@$S056 ❝Dosukoi!❞ $S000").text == "“Dosukoi!”");
    CHECK(luca_line(u"$S(044,1)青い海原を、フライアウェー♪\n（ハモリ：フライアウェ～♪）").text ==
          "青い海原を、フライアウェー♪\n（ハモリ：フライアウェ～♪）");
    CHECK(luca_line(u"「じゃあ、チームπr$SU(24)2$Sはどうかしら？」").text == "「じゃあ、チームπr2はどうかしら？」");
    CHECK(luca_line(u"You caught $C[ffff00]$(101)$(102)$C[]!").text == "You caught !");
    CHECK(luca_line(u"・$I0{1}Don't accept the kids' demands.\n").text == "・Don't accept the kids' demands.");
    CHECK(luca_line(u"In NORMAL, you have full control.$nIn EASY, the cursor moves.").text ==
          "In NORMAL, you have full control.\nIn EASY, the cursor moves.");
    CHECK(luca_line(u"$n$A(2)Shizuku❞＿").text == "Shizuku”＿");
    // Two speakers at once: the line follows again for the second voice.
    CHECK(luca_line(u"@羽依里・蒼@「だから、ちっがーーーう！」$d$w「だから、ちっがーーーう！」").text ==
          "「だから、ちっがーーーう！」");
    // Not markup.
    CHECK(luca_line(u"It costs $5, or $ 10.").text == "It costs $5, or $ 10.");
    CHECK(luca_line(u"unclosed $[ruby").text == "unclosed ruby");
    CHECK(luca_line(u"ends with $").text == "ends with $");
}

TEST(luca_options_split_menus_and_drop_conditions) {
    const std::vector<std::string> ja = luca_options(u"傷ついた渡り鳥$d歌を忘れたカナリア$d拳を壊したボクサー");
    CHECK(ja.size() == 3);
    CHECK(ja.size() == 3 && ja[0] == "傷ついた渡り鳥" && ja[2] == "拳を壊したボクサー");
    const std::vector<std::string> en =
        luca_options(u"Introduce yourself$d[(#6046),]Explain that you're not a bad person$d[(#6047),]Smile at her");
    CHECK(en.size() == 3);
    CHECK(en.size() == 3 && en[0] == "Introduce yourself" && en[1] == "Explain that you're not a bad person" &&
          en[2] == "Smile at her");
    CHECK(luca_options(u"[(@is_RB_table_tennis_free_match_release),]Free match")[0] == "Free match");
    CHECK(luca_options(u"Kyoko﹣san")[0] == "Kyoko-san");
    CHECK(luca_options(u"").empty());
}
