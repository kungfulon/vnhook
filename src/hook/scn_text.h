// Text of Yuzusoft's scene files (.scn, KiriKiri Z with KAGEX), e.g.
// "Senren＊Banka" (Steam). Lines carry a little inline markup:
//
//   [し]志[な]那[つ]都荘   a reading for the one character after it
//   [りゅうせい,1]龍成     ... or for that many more
//   %138;……%;            a text size, then back to normal
//   %i1……%r              italics (Milk Factory's OPPAI Academy; %r also occurs alone)
//   \n  \%               a line break, a literal %
//
// Neighbouring readings belong to one word, and are sometimes split
// across its characters to fit them ([　げんじ　]玄[　ゅう]十[　ろう]郎 is
// げんじゅうろう). Readings made of dots mark emphasis (傍点).
#pragma once

#include <string>

namespace vnhook {

// UTF-8 text as a reader sees it, with readings inline as 志那都《しなつ》荘.
std::string scn_clean(const std::u16string& s);

} // namespace vnhook
