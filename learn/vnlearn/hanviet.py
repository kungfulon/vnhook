"""Sino-Vietnamese (Hán-Việt) readings for kanji words.

Per-kanji Vietnamese readings come from KANJIDIC2. Many kanji have several
(楽: lạc / nhạc; 説: duyệt / thoát / thuế / thuyết ...), and the right one
depends on the word. Japanese on'yomi and Hán-Việt both descend from Middle
Chinese, so they correspond systematically: a final -ツ/チ is Vietnamese -t,
-ク/キ is -c/-ch, -ン is -n/-m; a ラ-row initial is l-, a ガ-row initial is
ng-/nh-/..., and so on. To pick a reading, the word's kana are aligned with
each kanji's on'yomi, and the Vietnamese candidates are filtered by final,
initial and vowel compatibility, keeping KANJIDIC2's order as the tie-break.
Kun'yomi kanji (町 まち) get the kanji's main reading.
"""
from __future__ import annotations

import io
import json
import sqlite3
import unicodedata
import zipfile
from pathlib import Path

from .nlp import KANJI_RE, kata_to_hira

# The usual Hán-Việt reading where KANJIDIC2 lists a Nôm or archaic one first,
# or lacks it (Japanese simplified forms read like their traditional form:
# 予 = 豫 dự, 択 = 擇 trạch, 桜 = 櫻 anh). Moved or added to the front.
PREFERRED = {
    "会": "hội", "本": "bản", "時": "thời", "生": "sinh", "発": "phát", "内": "nội", "場": "trường",
    "当": "đương", "治": "trị", "機": "cơ", "山": "sơn", "区": "khu", "正": "chính", "数": "số", "予": "dự",
    "参": "tham", "任": "nhiệm", "示": "thị", "台": "đài", "税": "thuế", "校": "hiệu", "料": "liệu",
    "営": "doanh", "援": "viện", "説": "thuyết", "比": "tỉ", "収": "thu", "訪": "phỏng", "乗": "thừa",
    "監": "giám", "担": "đảm", "退": "thoái", "医": "y", "差": "sai", "単": "đơn", "降": "giáng",
    "採": "thái", "読": "độc", "将": "tương", "般": "ban", "創": "sáng", "継": "kế", "帯": "đới",
    "豊": "phong", "脱": "thoát", "載": "tải", "択": "trạch", "徴": "trưng", "弾": "đạn", "刊": "san",
    "属": "thuộc", "沖": "xung", "探": "thám", "併": "tính", "飲": "ẩm", "浦": "phố", "挑": "khiêu",
    "盗": "đạo", "縄": "thằng", "斎": "trai", "較": "giảo", "斉": "tề", "尽": "tận", "桜": "anh",
    "彩": "thái", "伝": "truyền",
}
# Whole words whose reading the per-kanji choice gets wrong.
WORDS = {"銀行": "ngân hàng", "王朝": "vương triều", "朝廷": "triều đình", "朝鮮": "triều tiên",
         "延長": "diên trường", "長期": "trường kỳ", "長所": "trường sở",
         "勉強": "miễn cưỡng", "少女": "thiếu nữ", "少年": "thiếu niên"}

# Japanese initial (romanised row of the first kana) -> compatible Vietnamese initials.
JA_INITIALS = {
    "": {"", "d", "v", "h", "gi", "y", "qu", "u", "o"},
    "k": {"c", "k", "q", "qu", "kh", "h", "g", "gi", "ng", "ngh"},
    "g": {"ng", "ngh", "nh", "c", "k", "q", "qu", "kh", "h", "g", "gi"},
    "s": {"t", "th", "s", "x", "ch", "tr"},
    "z": {"t", "th", "s", "x", "ch", "tr", "nh", "n", "đ", "d", "gi"},  # 女 ジョ nữ: old n-
    "t": {"đ", "t", "th", "tr", "ch"},
    "d": {"đ", "n", "t", "th", "tr"},
    "n": {"n", "nh", "ng", "ngh"},
    "h": {"b", "ph", "p"},
    "b": {"b", "ph", "m", "v"},
    "p": {"b", "ph", "p"},
    "m": {"m", "v"},
    "r": {"l"},
}
# Japanese on'yomi ending -> compatible Vietnamese finals.
JA_FINALS = {
    "n": {"n", "m"},
    "t": {"t"},
    "k": {"c", "ch"},
    "long": {"ng", "nh", "p", "u", "o", "i", "y", ""},  # -ウ/-イ: old -ng, -w, -p, -j
    "open": {"", "i", "y", "u", "o"},
}
# Main Japanese vowel -> compatible Vietnamese nuclei (tie-break only).
JA_VOWELS = {
    "a": {"a", "ă", "â", "oa", "oă", "o", "ơ", "ươ", "ưa", "uâ"},
    "i": {"i", "y", "ư", "ê", "e", "ơ", "ia", "iê", "yê", "uy", "uyê", "ây"},
    "u": {"u", "ư", "ô", "o", "uô", "ươ", "ưu", "ơ"},
    "e": {"ê", "e", "iê", "yê", "uyê", "i", "y", "a", "ơ"},
    "o": {"o", "ô", "ơ", "u", "a", "uô", "ươ", "ao", "oa"},
}

ROWS = {}
for row, kana in {
    "": "あいうえおやゆよわゐゑを", "k": "かきくけこ", "g": "がぎぐげご", "s": "さしすせそ", "z": "ざじずぜぞ",
    "t": "たちつてと", "d": "だぢづでど", "n": "なにぬねの", "h": "はひふへほ", "b": "ばびぶべぼ",
    "p": "ぱぴぷぺぽ", "m": "まみむめも", "r": "らりるれろ",
}.items():
    for ch in kana:
        ROWS[ch] = row
VOWEL_OF = {}
for v, kana in {"a": "あかがさざただなはばぱまやらわ", "i": "いきぎしじちぢにひびぴみりゐ",
                "u": "うくぐすずつづぬふぶぷむゆる", "e": "えけげせぜてでねへべぺめれゑ",
                "o": "おこごそぞとどのほぼぽもよろを"}.items():
    for ch in kana:
        VOWEL_OF[ch] = v

VI_INITIALS = sorted(["ngh", "ng", "nh", "gh", "gi", "kh", "ph", "th", "tr", "ch", "qu", "b", "c", "d", "đ", "g",
                      "h", "k", "l", "m", "n", "p", "r", "s", "t", "v", "x"], key=len, reverse=True)
VI_FINALS = ["ng", "nh", "ch", "c", "m", "n", "p", "t"]


def _strip_tone(s: str) -> str:
    """Removes Vietnamese tone marks, keeping vowel shapes (ă â ê ô ơ ư đ)."""
    out = []
    for ch in unicodedata.normalize("NFD", s.lower()):
        if ch in "̣̀́̃̉":  # grave, acute, tilde, hook, dot below
            continue
        out.append(ch)
    return unicodedata.normalize("NFC", "".join(out))


def vi_parts(syllable: str) -> tuple[str, str, str]:
    """(initial, nucleus, final) of a toneless Vietnamese syllable."""
    s = _strip_tone(syllable)
    init = next((i for i in VI_INITIALS if s.startswith(i)), "")
    if init == "gi" and len(s) > 2 and s[2] not in "aăâeêoôơuưy":
        init = "g"  # "gì", "gìn": the i is the vowel
    rest = s[len(init):]
    if init == "qu":
        rest = "u" + rest if not rest.startswith("u") else rest
    fin = next((f for f in VI_FINALS if rest.endswith(f) and len(rest) > len(f)), "")
    nucleus = rest[: len(rest) - len(fin)] if fin else rest
    if not fin and len(nucleus) > 1 and nucleus[-1] in "iyuo" and nucleus not in ("uy", "ia", "ua", "ưa"):
        fin, nucleus = nucleus[-1], nucleus[:-1]  # glide endings: "ai", "ao", "au"
    return init, nucleus, fin


def ja_parts(on: str) -> tuple[str, str, str]:
    """(initial row, main vowel, final class) of an on'yomi in hiragana."""
    on = kata_to_hira(on)
    init = ROWS.get(on[0], "")
    vowel = VOWEL_OF.get(on[0], "")
    if len(on) > 1 and on[1] in "ゃゅょ":
        vowel = VOWEL_OF[{"ゃ": "や", "ゅ": "ゆ", "ょ": "よ"}[on[1]]]
    last = on[-1]
    if len(on) == 1:
        fin = "open"
    elif last == "ん":
        fin = "n"
    elif last in "つち" and len(on) >= 2:
        fin = "t"
    elif last in "くき" and len(on) >= 2:
        fin = "k"
    elif last in "うい":
        fin = "long"
    else:
        fin = "open"
    return init, vowel, fin


def choose(candidates: list[str], on: str | None, preferred: str | None = None) -> str:
    """The Vietnamese reading that fits the on'yomi used in the word. A
    curated `preferred` reading wins whenever its consonants fit."""
    if not candidates:
        return ""
    if not on:
        return candidates[0]
    j_init, j_vowel, j_fin = ja_parts(on)
    pool = [(c, vi_parts(c)) for c in candidates]
    for keep in (
        lambda p: p[2] in JA_FINALS[j_fin],
        lambda p: p[0] in JA_INITIALS.get(j_init, {p[0]}),
    ):
        narrowed = [x for x in pool if keep(x[1])]
        if narrowed:
            pool = narrowed
    if preferred and any(c == preferred for c, _ in pool):
        return preferred
    # Modern コウ/ヨウ merge old au/ou/eu, so only short syllables say much by vowel.
    if j_fin != "long":
        narrowed = [x for x in pool if x[1][1] in JA_VOWELS.get(j_vowel, {x[1][1]})]
        if narrowed:
            pool = narrowed
    return pool[0][0]


def _on_variants(on: str) -> list[str]:
    """How an on'yomi can surface inside a word: as is, with a geminate
    (学校 がっこう), or voiced (三杯 さんばい)."""
    on = kata_to_hira(on.replace("-", "").replace(".", ""))
    forms = {on}
    if len(on) >= 2 and on[-1] in "つくちき":
        forms.add(on[:-1] + "っ")
    voiced = {"か": "が", "き": "ぎ", "く": "ぐ", "け": "げ", "こ": "ご", "さ": "ざ", "し": "じ", "す": "ず",
              "せ": "ぜ", "そ": "ぞ", "た": "だ", "ち": "ぢ", "つ": "づ", "て": "で", "と": "ど", "は": "ば",
              "ひ": "び", "ふ": "ぶ", "へ": "べ", "ほ": "ぼ"}
    half = {"は": "ぱ", "ひ": "ぴ", "ふ": "ぷ", "へ": "ぺ", "ほ": "ぽ"}
    for f in list(forms):
        for table in (voiced, half):
            if f[0] in table:
                forms.add(table[f[0]] + f[1:])
    return sorted(forms, key=len, reverse=True)


def align(word: str, reading: str, on_of) -> list[str | None]:
    """For each character of `word`, the on'yomi it is read with in `reading`
    (None for kana and kun'yomi kanji). Maximises on'yomi matches."""
    reading = kata_to_hira(reading)
    chars = list(word)
    best: list = [None, -1]
    memo = set()

    def walk(i: int, p: int, used: list, score: int) -> None:
        if (i, p, score) in memo:
            return
        memo.add((i, p, score))
        if i == len(chars):
            if p == len(reading) and score > best[1]:
                best[0], best[1] = list(used), score
            return
        ch = chars[i]
        if not KANJI_RE.match(ch):
            h = kata_to_hira(ch)
            if reading.startswith(h, p):
                walk(i + 1, p + len(h), used + [None], score)
            return
        for on in on_of(ch):
            for form in _on_variants(on):
                if reading.startswith(form, p):
                    walk(i + 1, p + len(form), used + [on], score + 1)
        for n in range(1, 5):  # kun'yomi: any 1-4 kana
            if p + n <= len(reading):
                walk(i + 1, p + n, used + [None], score)

    walk(0, 0, [], 0)
    return best[0] or [None] * len(chars)


def build(zip_bytes: bytes, db_path: Path) -> int:
    """Builds the kanji table from a jmdict-simplified KANJIDIC2 zip."""
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as zf:
        data = json.loads(zf.read(next(n for n in zf.namelist() if n.endswith(".json"))))
    tmp = db_path.with_suffix(".tmp")
    tmp.unlink(missing_ok=True)
    con = sqlite3.connect(tmp)
    con.execute("CREATE TABLE kanji(literal TEXT PRIMARY KEY, vi TEXT, ja_on TEXT)")

    def readings(c: dict, kind: str) -> list[str]:
        groups = (c.get("readingMeaning") or {}).get("groups", [])
        return [unicodedata.normalize("NFC", r["value"].lower()) if kind == "vietnam" else r["value"]
                for g in groups for r in g["readings"] if r["type"] == kind]

    by_jis = {cp["value"]: c for c in data["characters"] for cp in c.get("codepoints", []) if cp["type"] == "jis208"}
    rows = []
    for c in data["characters"]:
        vi = readings(c, "vietnam")
        # A Japanese simplified form often has only part of its readings; the
        # traditional form it stands for (its first JIS X 0208 variant:
        # 会 -> 會, 画 -> 畫, 伝 -> 傳) has the full list, in a better order.
        old = next((by_jis.get(v["value"]) for v in c.get("misc", {}).get("variants", [])
                    if v["type"] == "jis208"), None)
        if old:
            old_vi = readings(old, "vietnam")
            vi = old_vi + [v for v in vi if v not in old_vi]
        on = readings(c, "ja_on")
        if vi:
            rows.append((c["literal"], json.dumps(vi, ensure_ascii=False), json.dumps(on, ensure_ascii=False)))
    con.executemany("INSERT INTO kanji VALUES(?,?,?)", rows)
    con.commit()
    con.close()
    tmp.replace(db_path)  # fails while a running vnlearn has the old file open
    return len(rows)


def fold(s: str) -> str:
    """Vietnamese without any diacritics: "thuyết" -> "thuyet", "đạo" -> "dao"."""
    s = unicodedata.normalize("NFD", s.lower().replace("đ", "d"))
    return "".join(ch for ch in s if not unicodedata.combining(ch))


def _match_level(syllable: str):
    """How to compare a typed syllable with a reading: as typed when it has
    tone marks, ignoring tones when it has only vowel marks (thuyêt), and
    ignoring every mark when it is plain ASCII (thuyet)."""
    s = unicodedata.normalize("NFC", syllable.lower())
    if s == fold(s):
        return fold
    if s == _strip_tone(s):
        return _strip_tone
    return lambda x: x


class HanViet:
    def __init__(self, db_path: Path):
        self._con = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True, check_same_thread=False)
        self._cache: dict[str, tuple[list[str], list[str]]] = {}
        self._by_reading: dict[str, set[str]] | None = None

    def _kanji(self, ch: str) -> tuple[list[str], list[str]]:
        if ch not in self._cache:
            row = self._con.execute("SELECT vi, ja_on FROM kanji WHERE literal=?", (ch,)).fetchone()
            vi, on = (json.loads(row[0]), json.loads(row[1])) if row else ([], [])
            pref = PREFERRED.get(ch)
            if pref:
                vi = [pref] + [v for v in vi if v != pref]
            self._cache[ch] = (vi, on)
        return self._cache[ch]

    def word(self, text: str, reading: str = "") -> dict | None:
        """{"text": "thuyết minh", "chars": [{"kanji", "vi", "all", "on"}]}, or
        None when the word has no kanji with a known reading."""
        kanji = [ch for ch in text if KANJI_RE.match(ch)]
        if not kanji:
            return None
        ons = align(text, reading, lambda ch: self._kanji(ch)[1]) if reading else [None] * len(text)
        chars = []
        for ch, on in zip(text, ons):
            if not KANJI_RE.match(ch):
                continue
            candidates = self._kanji(ch)[0]
            vi = choose(candidates, on, PREFERRED.get(ch))
            chars.append({"kanji": ch, "vi": vi, "all": candidates, "on": on})
        if not any(c["vi"] for c in chars):
            return None
        fixed = WORDS.get(text)
        if fixed and len(fixed.split()) == len(chars):
            for c, v in zip(chars, fixed.split()):
                c["vi"] = v
        elif len(chars) >= 2 and chars[-1]["kanji"] == "長" and chars[-1]["on"]:
            chars[-1]["vi"] = "trưởng"  # 社長, 校長, 部長: the head of something
        return {"text": " ".join(c["vi"] or "?" for c in chars), "chars": chars}

    def _readings_index(self) -> dict[str, set[str]]:
        """Hán-Việt reading (with tones) -> kanji that have it. Built on first use."""
        if self._by_reading is None:
            index: dict[str, set[str]] = {}
            for literal, vi in self._con.execute("SELECT literal, vi FROM kanji"):
                for r in json.loads(vi):
                    index.setdefault(r, set()).add(literal)
            for literal, r in PREFERRED.items():
                index.setdefault(r, set()).add(literal)
            self._by_reading = index
        return self._by_reading

    def kanji_for(self, syllable: str) -> set[str]:
        """Kanji read `syllable`; see _match_level for how marks are compared."""
        key = _match_level(syllable)
        target = key(unicodedata.normalize("NFC", syllable.lower()))
        return {k for r, ks in self._readings_index().items() if key(r) == target for k in ks}

    def matches(self, query: str, reading: dict | None) -> bool:
        """Whether a word's computed reading (from word()) is the typed query."""
        if not reading:
            return False
        parts = query.split()
        chosen = [c["vi"] or "" for c in reading["chars"]]
        return len(parts) == len(chosen) and all(
            _match_level(p)(unicodedata.normalize("NFC", p.lower())) == _match_level(p)(c)
            for p, c in zip(parts, chosen))
