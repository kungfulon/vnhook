"""Romaji to hiragana, for typing dictionary searches without a Japanese IME.

Accepts Hepburn and Kunrei spellings (shi/si, tsu/tu, chi/ti, ja/zya),
doubled consonants (kitte), n / nn / n' for ん, and long vowels written as
macrons (tōkyō), circumflexes (tôkyô) or a dash (ra-men).
"""
from __future__ import annotations

import unicodedata

_VOWELS = {"a": "あ", "i": "い", "u": "う", "e": "え", "o": "お"}
_ROWS = {
    "k": "かきくけこ", "g": "がぎぐげご", "s": "さしすせそ", "z": "ざじずぜぞ", "t": "たちつてと",
    "d": "だぢづでど", "n": "なにぬねの", "h": "はひふへほ", "b": "ばびぶべぼ", "p": "ぱぴぷぺぽ",
    "m": "まみむめも", "r": "らりるれろ", "l": "らりるれろ",
}
_YOON = {
    "ky": "き", "gy": "ぎ", "sy": "し", "sh": "し", "zy": "じ", "j": "じ", "jy": "じ", "ty": "ち", "ch": "ち",
    "cy": "ち", "dy": "ぢ", "ny": "に", "hy": "ひ", "by": "び", "py": "ぴ", "my": "み", "ry": "り", "ly": "り",
}
_SMALL = {"a": "ゃ", "u": "ゅ", "o": "ょ", "e": "ぇ", "i": "ぃ"}

TABLE: dict[str, str] = dict(_VOWELS)
for _c, _kana in _ROWS.items():
    for _v, _k in zip("aiueo", _kana):
        TABLE[_c + _v] = _k
for _c, _base in _YOON.items():
    for _v, _s in _SMALL.items():
        TABLE[_c + _v] = _base + _s
TABLE.update({
    "shi": "し", "chi": "ち", "tsu": "つ", "tu": "つ", "fu": "ふ", "ji": "じ", "zi": "じ", "di": "ぢ", "du": "づ",
    "si": "し", "ti": "ち", "hu": "ふ", "sha": "しゃ", "shu": "しゅ", "sho": "しょ", "she": "しぇ",
    "ja": "じゃ", "ju": "じゅ", "jo": "じょ", "je": "じぇ", "cha": "ちゃ", "chu": "ちゅ", "cho": "ちょ", "che": "ちぇ",
    "fa": "ふぁ", "fi": "ふぃ", "fe": "ふぇ", "fo": "ふぉ", "va": "ゔぁ", "vi": "ゔぃ", "vu": "ゔ",
    "ve": "ゔぇ", "vo": "ゔぉ", "wa": "わ", "wo": "を", "we": "うぇ", "wi": "うぃ", "ya": "や", "yu": "ゆ",
    "yo": "よ", "ye": "いぇ", "tsa": "つぁ", "xtu": "っ", "xtsu": "っ", "ltu": "っ", "xa": "ぁ", "xi": "ぃ",
    "xu": "ぅ", "xe": "ぇ", "xo": "ぉ", "xya": "ゃ", "xyu": "ゅ", "xyo": "ょ", "-": "ー",
})
_LONGEST = max(map(len, TABLE))
_MACRONS = {"ā": "aa", "ī": "ii", "ū": "uu", "ē": "ee", "ō": "ou", "â": "aa", "î": "ii", "û": "uu", "ê": "ee", "ô": "ou"}


def to_hiragana(text: str) -> str | None:
    """Hiragana for `text`, or None when it isn't romaji (letters left over)."""
    s = unicodedata.normalize("NFC", text.strip().lower())
    s = "".join(_MACRONS.get(c, c) for c in s).replace(" ", "")
    if not s or not any(c in "aiueo" for c in s):
        return None
    out, i = [], 0
    while i < len(s):
        c = s[i]
        if c == "n":
            nxt, after = s[i + 1:i + 2], s[i + 2:i + 3]
            if nxt == "'" or (nxt == "n" and after not in tuple("aiueoy")):
                out.append("ん")  # n' and a final or pre-consonant nn
                i += 2
                continue
            if nxt not in tuple("aiueoy") or not nxt:
                out.append("ん")
                i += 1
                continue
        if i + 1 < len(s) and c == s[i + 1] and c not in "aiueon-" and c.isalpha():
            out.append("っ")  # kitte, matcha (tch) handled below
            i += 1
            continue
        if c == "t" and s[i + 1:i + 3] == "ch":
            out.append("っ")
            i += 1
            continue
        for n in range(min(_LONGEST, len(s) - i), 0, -1):
            kana = TABLE.get(s[i:i + n])
            if kana:
                out.append(kana)
                i += n
                break
        else:
            return None
    return "".join(out)
