// Text of Prototype's LUCA System engine as Summer Pockets REFLECTION BLUE
// (Steam) stores it. Every MESSAGE of its script holds the line in Japanese,
// English and Simplified Chinese; the engine shows one of them. A line opens
// with the speaker between at signs and carries the engine's $ codes:
//
//   @羽依里@「さすがに$[下拵$/した_ごしら$]えとか難しそうだし」
//   @Shiroha@$S056 ❝Dosukoi!❞ $S000
//
// A choice menu holds one string per language with the options separated by
// $d, each maybe headed by the condition that shows it: [(#6046),]Smile at her
#pragma once

#include <string>
#include <vector>

namespace vnhook {

struct LucaLine {
    std::string name;  // UTF-8 speaker, "" for narration
    std::string text;  // UTF-8, readings inline as 鳥白島《とりしろじま》
};

// Splits off the speaker and undoes the markup: readings ($[base$/reading$],
// one _ between the readings of each character) go inline as base《reading》,
// emphasis dots and emphasis ($[$b...$]) leave the plain text, size, colour,
// alignment and indent codes and script variables ($(110)) are dropped, $n is
// a line break, and a line two speakers say together ("$d$w" and the line
// again) is kept once. The English quotes ❝❞ and ❛❜ become “” and ‘’, and its
// small hyphen ﹣ a plain one.
LucaLine luca_line(const std::u16string& s);

// The options of one language of a choice menu, cleaned like lines.
std::vector<std::string> luca_options(const std::u16string& s);

} // namespace vnhook
