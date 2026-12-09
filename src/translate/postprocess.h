// Deterministic clean-up of model output. Small models add things the
// source line does not have (speech tags, stage directions, alternatives,
// notes); everything here removes additions by comparing with the Japanese.
#pragma once

#include <string>

namespace vnhook {

// Strips <think> and <thought> blocks, an echoed 【speaker】 tag or "Name:" prefix, and
// anything after the first blank line when `single_paragraph` is set, and
// trailing asides such as ` (or "Okay.")` or ` (Note: ...)`.
std::string clean_translation(const std::string& raw, const std::string& speaker_en, bool single_paragraph);

// Removes quotation marks wrapping the whole translation when the Japanese
// line is not quoted (models copy the quoting of nearby dialogue).
std::string match_source_quotes(const std::string& ja, const std::string& en);

// Removes stage directions the source does not contain: text after the
// closing quote of a pure 「…」 line, markdown asterisks, and (…) groups when
// the Japanese has no parentheses (a translation wholly in parentheses is
// unwrapped instead).
std::string strip_added_asides(const std::string& ja, const std::string& en);

// The full pipeline for a model answer (also safe on partial streamed output).
std::string finalize_translation(const std::string& ja, const std::string& raw, const std::string& speaker_en);

// Machine translation (LibreTranslate) mangles the brackets around a line, so
// it gets the line without them: 「…」, 『…』 or （…） spanning the whole line
// are taken off (and put back by finalize_machine_translation).
std::string machine_translation_input(const std::string& ja);

// Clean-up of a machine translation of `ja`: Japanese punctuation left in it
// (。、！？「」), runs of dots, the ? or ! the engine dropped at the end, a
// lowercase start; then the line's quotes or parentheses around it again.
std::string finalize_machine_translation(const std::string& ja, const std::string& mt);

// Lines without any words (……, ！？, a lone space) are converted directly so
// the model is never asked to "translate" punctuation. Returns false for
// lines that need the model. `en` may come back empty for blank lines.
bool translate_without_words(const std::string& ja, std::string& en);

} // namespace vnhook
