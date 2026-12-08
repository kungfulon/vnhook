// Text of "Aokana - Four Rhythms Across the Blue" (Steam, NekoNyan's Unity
// engine). Every line of its script holds all of the game's languages,
// separated by U+2402 (␂), in the order of the engine's language setting:
// English, Japanese, Simplified and Traditional Chinese. Speaker names come
// the same way. The game picks one part to display.
#pragma once

#include <string>

namespace vnhook {

enum class AokanaLang { English = 0, Japanese = 1, ChineseSimplified = 2, ChineseTraditional = 3 };

// One language of a multilingual string. A string without separators is the
// same in every language.
std::u16string aokana_part(const std::u16string& s, AokanaLang lang);

// UTF-8 text as a reader sees it: the script's \n escapes become line breaks,
// rich-text tags (<i>, <color=…>, <T 0>) are dropped, and the game's display
// tweaks (non-breaking hyphens, -- as a dash, spacing after italics) are
// applied the same way whether the line came from the script or from the
// game's message history.
std::string aokana_clean(const std::u16string& s);

} // namespace vnhook
