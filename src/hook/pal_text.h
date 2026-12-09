// Text of AMUSE CRAFT's PAL engine as Koi x Shin Ai Kanojo stores it in
// TEXT.DAT (Shift-JIS, decoded by the caller). Lines carry a little markup:
//
//   けれど、このたび三校の統廃合が行われ、<rみかげがおか>『御影ヶ丘学園』</r>、…
//   <s36>「新堂ですが！！！」</s>
//   「あっくん%0」
//
// <rREADING>base</r> is a reading over its base text, <sN>…</s> a font size,
// <c#RRGGBB#RRGGBB>…</c> a colour, and %0 to %9 glyphs of the engine's extra
// font (FONT_EX.TGA: %0 is a heart).
#pragma once

#include <string>

namespace vnhook {

// Undoes the markup: readings go inline as base《reading》, size, colour,
// <center> and <reset> tags and any other <…> tag are dropped, <br> is a line
// break, %0 becomes ♥ and the other extra glyphs (unused in the script) go.
// Returns UTF-8.
std::string pal_clean(const std::u16string& s);

} // namespace vnhook
