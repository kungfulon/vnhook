"""Instant, offline analysis of a line: words, readings, furigana, dictionary
hits and conjugation chains, using MeCab (fugashi) with UniDic.

UniDic splits text into short units (食べ|させ|られ|たく|なかっ|た). For
studying, those are regrouped into words: a verb or adjective keeps its
auxiliaries (with a label for each, e.g. causative, passive, past), and runs
of nouns that JMdict knows as one word (学童保育) are merged.
"""
from __future__ import annotations

import re
import unicodedata
from dataclasses import dataclass, field

import fugashi

from . import romaji
from .dictionary import Dictionary, Entry

KANJI = "㐀-䶿一-鿿豈-﫿々〆ヶ"  # incl. 々 〆 ヶ
KANJI_RE = re.compile(f"[{KANJI}]")
RUN_RE = re.compile(f"[{KANJI}]+|[^{KANJI}]+")
# Game furigana as delivered by vnhook: 速川麦《ティアーズブラッド》
GAME_RUBY_RE = re.compile(f"([{KANJI}ー]+)《([^》]+)》")

POS_EN = {
    "名詞": "noun", "代名詞": "pronoun", "動詞": "verb", "形容詞": "i-adjective", "形状詞": "na-adjective",
    "副詞": "adverb", "連体詞": "pre-noun adjectival", "接続詞": "conjunction", "感動詞": "interjection",
    "助詞": "particle", "助動詞": "auxiliary", "接頭辞": "prefix", "接尾辞": "suffix",
    "補助記号": "symbol", "記号": "symbol", "空白": "space",
}
CONTENT_POS = {"名詞", "代名詞", "動詞", "形容詞", "形状詞", "副詞", "連体詞", "接続詞", "感動詞"}
INFLECTING = {"動詞", "形容詞", "形状詞"}

# Auxiliaries (UniDic lemma) -> what they add.
AUX_LABELS = {
    "せる": "causative", "させる": "causative",
    "れる": "passive / potential", "られる": "passive / potential",
    "たい": "want to", "たがる": "seems to want",
    "ない": "negative", "ぬ": "negative", "ず": "negative", "ん": "negative",
    "た": "past", "ます": "polite", "です": "polite", "だ": "copula",
    "う": "volitional (let's / I'll)", "よう": "volitional (let's / I'll)", "まい": "negative volition",
    "らしい": "apparently", "べし": "should", "ちゃう": "-te shimau (completely / regrettably)",
}
# Helper verbs after て/で (UniDic lemma).
TE_VERB_LABELS = {
    "居る": "-te iru (ongoing / resulting state)", "いる": "-te iru (ongoing / resulting state)",
    "有る": "-te aru (done and left that way)", "ある": "-te aru (done and left that way)",
    "仕舞う": "-te shimau (completely / regrettably)", "しまう": "-te shimau (completely / regrettably)",
    "置く": "-te oku (in advance)", "おく": "-te oku (in advance)",
    "見る": "-te miru (try doing)", "みる": "-te miru (try doing)",
    "来る": "-te kuru (toward now / start to)", "くる": "-te kuru (toward now / start to)",
    "行く": "-te iku (onward from now)", "いく": "-te iku (onward from now)",
    "上げる": "-te ageru (do for someone)", "あげる": "-te ageru (do for someone)",
    "呉れる": "-te kureru (do for me)", "くれる": "-te kureru (do for me)",
    "貰う": "-te morau (get someone to)", "もらう": "-te morau (get someone to)",
    "下さる": "-te kudasaru (kindly do)", "くださる": "-te kudasaru (kindly do)",
}
# A word's part of speech (Word.pos) -> the start of the JMdict part-of-speech
# codes that fit it (v5r, adj-i, n-adv...).
JMDICT_POS = {
    "noun": ("n",), "pronoun": ("pn",), "verb": ("v",), "i-adjective": ("adj-i",), "na-adjective": ("adj-na",),
    "adverb": ("adv",), "pre-noun adjectival": ("adj-pn",), "conjunction": ("conj",), "interjection": ("int",),
}
# Auxiliary-like stems that UniDic tags 形状詞-助動詞語幹 (美味しそう, 来るみたい).
STEM_LABELS = {"そう": "looks like / I hear", "みたい": "seems like", "よう": "like / as if"}


def kata_to_hira(s: str) -> str:
    return "".join(chr(ord(c) - 0x60) if "ァ" <= c <= "ヶ" else c for c in s)


def hira_to_kata(s: str) -> str:
    return "".join(chr(ord(c) + 0x60) if "ぁ" <= c <= "ゖ" else c for c in s)


JAPANESE_RE = re.compile(f"[ぁ-ゟ゠-ヿ{KANJI}]")
# Letters and tone marks only Vietnamese uses (after NFKC, so precomposed).
VIETNAMESE_RE = re.compile("[đăâêôơưàáảãạằắẳẵặầấẩẫậèéẻẽẹềếểễệìíỉĩịòóỏõọồốổỗộờớởỡợùúủũụừứửữựỳýỷỹỵ]", re.I)


def has_kanji(s: str) -> bool:
    return bool(KANJI_RE.search(s))


def furigana(surface: str, reading: str) -> list[list]:
    """[[text, ruby_or_None], ...] aligning a hiragana reading over the kanji
    runs only: 食べ + たべ -> [["食", "た"], ["べ", None]]."""
    if not reading or not has_kanji(surface):
        return [[surface, None]]
    runs = RUN_RE.findall(surface)
    pattern = "".join("(.+?)" if has_kanji(r) else f"({re.escape(kata_to_hira(r))})" for r in runs)
    m = re.fullmatch(pattern, reading)
    if not m:
        return [[surface, reading]]
    return [[r, g if has_kanji(r) else None] for r, g in zip(runs, m.groups())]


# Bump when the analysis changes which words or chunks (chunks.py) a line has:
# every stored line is then counted again (see Store.lines_to_count).
COUNT_VERSION = 2


def counted_words(words: list[dict]) -> list[tuple[str, str, str, bool]]:
    """The words of an analyzed line that the word counter counts: content
    words (no particles, auxiliaries or punctuation) without digits (numbers,
    and numbers with a counter like ３回, would each be a word of their own),
    as (lemma, lemma reading, part of speech, written in kana)."""
    return [(w["lemma"], w["lemma_reading"], w["pos"], not has_kanji(w["surface"]))
            for w in words if w["content"] and any(c.isalpha() for c in w["lemma"])
            and not any(c.isdigit() for c in w["lemma"])]


def strip_game_ruby(text: str) -> tuple[str, list[dict]]:
    """Removes 《reading》 annotations; returns the plain text and the spans
    (character offsets in the plain text) the readings belong to."""
    plain, spans, last = [], [], 0
    pos = 0
    for m in GAME_RUBY_RE.finditer(text):
        chunk = text[last:m.start()]
        plain.append(chunk)
        pos += len(chunk)
        base = m.group(1)
        spans.append({"start": pos, "end": pos + len(base), "reading": m.group(2)})
        plain.append(base)
        pos += len(base)
        last = m.end()
    plain.append(text[last:])
    return "".join(plain), spans


@dataclass
class Token:
    surface: str
    pos1: str
    pos2: str
    lemma: str
    lemma_reading: str  # hiragana
    reading: str        # hiragana, of the surface form
    ctype: str
    cform: str
    base: str           # dictionary form, spelled as the surface is (する, where the lemma is 為る)

    @classmethod
    def from_mecab(cls, w) -> "Token":
        f = w.feature

        def get(name: str) -> str:
            v = getattr(f, name, None)
            return "" if v in (None, "*") else str(v)

        lemma = get("lemma") or w.surface
        lemma = lemma.split("-", 1)[0] if "-" in lemma and not lemma.startswith("-") else lemma  # ビール-beer
        return cls(
            surface=w.surface,
            pos1=get("pos1"),
            pos2="-".join(p for p in (get("pos2"), get("pos3")) if p),
            lemma=lemma,
            lemma_reading=kata_to_hira(get("lForm")),
            reading=kata_to_hira(get("kana")),
            ctype=get("cType"),
            cform=get("cForm"),
            base=get("orthBase") or w.surface,
        )


@dataclass
class Word:
    surface: str
    start: int
    end: int
    lemma: str
    lemma_reading: str
    reading: str
    pos: str
    pos_ja: str
    content: bool
    base: str = ""
    pos2: str = ""
    conj: list[str] = field(default_factory=list)
    parts: list[str] = field(default_factory=list)
    furigana: list[list] = field(default_factory=list)

    def to_json(self) -> dict:
        return self.__dict__.copy()


def _aux_label(t: Token) -> str:
    if t.lemma == "た" and t.cform.startswith("仮定形"):
        return "conditional (-tara)"
    if t.lemma == "だ":
        if t.cform.startswith("連体形"):
            return "attributive (な)"
        if t.cform.startswith("連用形-ニ"):
            return "adverbial (に)"
        if t.cform.startswith("仮定形"):
            return "conditional (なら)"
    return AUX_LABELS.get(t.lemma, t.lemma)


class Analyzer:
    def __init__(self, dictionary: Dictionary | None, hanviet=None):
        self.tagger = fugashi.Tagger()
        self.dict = dictionary
        self.hanviet = hanviet  # vnlearn.hanviet.HanViet, optional

    def tokens(self, text: str) -> list[Token]:
        return [Token.from_mecab(w) for w in self.tagger(text)]

    def analyze(self, text: str) -> dict:
        plain, ruby = strip_game_ruby(text)
        toks = self.tokens(plain)
        words: list[Word] = []
        pos = 0
        i = 0
        while i < len(toks):
            t = toks[i]
            start = plain.find(t.surface, pos)
            if start < 0:
                start = pos
            n = self._compound_length(toks, i)
            group = toks[i:i + n]
            i += n
            surface = "".join(g.surface for g in group)
            head = group[0]
            w = Word(
                surface=surface,
                start=start,
                end=start + len(surface),
                lemma=surface if n > 1 else head.lemma,
                lemma_reading="".join(g.reading for g in group) if n > 1 else head.lemma_reading,
                reading="".join(g.reading for g in group),
                pos=POS_EN.get(head.pos1, head.pos1),
                pos_ja=head.pos1,
                content=head.pos1 in CONTENT_POS,
                base=surface if n > 1 else head.base,
                pos2="普通名詞" if n > 1 else head.pos2,
                parts=[g.surface for g in group],
            )
            if n == 1 and head.pos1 in INFLECTING:
                i = self._attach_chain(toks, i, w)
            pos = w.end
            w.furigana = self._furigana(w)
            words.append(w)
        return {"plain": plain, "words": [w.to_json() for w in words], "ruby": ruby}

    def _compound_length(self, toks: list[Token], i: int) -> int:
        """Longest run of noun-like tokens from i that JMdict lists as one word."""
        if not self.dict or toks[i].pos1 not in ("名詞", "接頭辞"):
            return 1
        best = 1
        surface = toks[i].surface
        for j in range(i + 1, min(i + 5, len(toks))):
            if toks[j].pos1 not in ("名詞", "接尾辞"):
                break
            surface += toks[j].surface
            if self.dict.has(surface):
                best = j - i + 1
        return best

    def _attach_chain(self, toks: list[Token], i: int, w: Word) -> int:
        """Absorbs auxiliaries, て/で plus helper verbs, and similar endings
        into the inflecting word `w`. Returns the next token index."""
        after_te = False
        while i < len(toks):
            t = toks[i]
            if t.pos1 == "助動詞":
                label = _aux_label(t)
            elif t.pos1 == "助詞" and t.pos2 == "接続助詞" and t.surface in ("て", "で"):
                label = "te-form"
            elif t.pos1 == "助詞" and t.pos2 == "接続助詞" and t.surface == "ば":
                label = "conditional (-ba)"
            elif t.pos1 == "助詞" and t.surface in ("たり", "だり"):
                label = "-tari (doing things like)"
            elif t.pos1 == "助詞" and t.pos2 == "接続助詞" and t.surface == "ながら":
                label = "while (-nagara)"
            elif t.pos1 == "動詞" and t.pos2 == "非自立可能" and after_te:
                label = TE_VERB_LABELS.get(t.lemma, f"-te {t.lemma}")
            elif t.pos1 == "形容詞" and t.pos2 == "非自立可能" and t.lemma in ("無い", "ない"):
                label = "negative"
            elif t.pos1 == "形状詞" and t.pos2 == "助動詞語幹" and t.lemma in STEM_LABELS:
                label = STEM_LABELS[t.lemma]
            else:
                break
            w.conj.append(label)
            w.parts.append(t.surface)
            w.surface += t.surface
            w.reading += t.reading
            w.end += len(t.surface)
            after_te = label == "te-form"
            i += 1
        return i

    def _furigana(self, w: Word) -> list[list]:
        if not w.content and not has_kanji(w.surface):
            return [[w.surface, None]]
        return furigana(w.surface, w.reading)

    def lookup(self, lemma: str, lemma_reading: str = "", surface: str = "", limit: int = 4) -> list[dict]:
        if not self.dict:
            return []
        for form, reading in ((lemma, lemma_reading), (surface, ""), (lemma_reading, lemma_reading)):
            if not form:
                continue
            entries = self.dict.lookup(form, reading or None, limit)
            if entries:
                return self._json(entries)
        return []

    def meaning(self, lemma: str, reading: str = "", pos: str = "") -> str:
        """A short gloss for a list of words: the first two meanings of the
        word's JMdict entry. Entries and senses of the word's part of speech
        (Word.pos) come first, so the conjunction で is "so, therefore", not
        出 "coming out" or the particle's "at, in"."""
        if not self.dict:
            return ""
        # Every entry with the spelling: the adverb そう (然う) comes after 36 others.
        entries = self.dict.lookup(lemma, reading or None, 100)
        if not entries and reading:
            entries = self.dict.lookup(reading, reading, 100)
        if not entries:
            return ""
        codes = JMDICT_POS.get(pos, ())
        fitting = [[s for s in e.senses if any(p.startswith(codes) for p in s.pos)] for e in entries]
        senses = next((f for f in fitting if f), entries[0].senses)
        return "; ".join(", ".join(s.glosses[:3]) for s in senses[:2])

    def _json(self, entries: list[Entry]) -> list[dict]:
        out = [e.to_json(self.dict.tags) for e in entries]
        for e in out:
            e["hanviet"] = self.hanviet.word(e["kanji"][0], e["kana"][0] if e["kana"] else "") \
                if self.hanviet and e["kanji"] else None
        return out

    def search(self, query: str) -> list[dict]:
        """Dictionary search for the Dictionary page. Japanese is looked up as
        typed, then as its dictionary form (食べさせられた -> 食べる) or, for a
        phrase, word by word, then as the start of longer words. Latin text is
        searched as English glosses and, if it reads as romaji, as kana.
        Returns groups: [{"kind", "title", "entries"}], best first."""
        q = unicodedata.normalize("NFKC", query).strip()
        if not self.dict or not q:
            return []
        seen: set[int] = set()
        groups: list[dict] = []

        def add(kind: str, title: str, entries: list[Entry], **extra) -> None:
            fresh = []
            for e in entries:
                if e.id not in seen:
                    seen.add(e.id)
                    fresh.append(e)
            if fresh:
                groups.append({"kind": kind, "title": title, "entries": self._json(fresh), **extra})

        if JAPANESE_RE.search(q):
            self._search_japanese(q, add)
        elif VIETNAMESE_RE.search(q):  # thuyết minh: only Vietnamese has these letters
            add("hanviet", f"Hán Việt “{q}”", self._search_hanviet(q))
        else:
            add("english", f"English “{q}”", self.dict.english(q))
            kana = romaji.to_hiragana(q)
            if kana:
                self._search_japanese(kana, add, via=f"{q} → {kana}")
            add("hanviet", f"Hán Việt “{q}”", self._search_hanviet(q))  # thuyet minh, without marks
        return groups

    def _search_hanviet(self, q: str, limit: int = 30) -> list[Entry]:
        """Words whose kanji are read, one syllable each, as the query's
        Sino-Vietnamese syllables: words whose usual reading is the query
        (説明 for "thuyết minh"), or, when there are none, words that match
        only through another reading of a kanji (説 is also "duyệt")."""
        syllables = q.lower().split()
        if not self.hanviet or not 1 <= len(syllables) <= 6 or not all(s.isalpha() for s in syllables):
            return []
        chars = [self.hanviet.kanji_for(s) for s in syllables]
        if not all(chars):
            return []
        ranked: dict[int, tuple] = {}
        for form, entry in self.dict.spelled_with(chars):
            reading = self.hanviet.word(form, entry.kana[0] if entry.kana else "")
            # An alternate spelling (机 is also written 案) only counts as a near match.
            usual = self.hanviet.matches(q, reading) and form == entry.kanji[0]
            key = (not usual, not entry.common, form != entry.kanji[0], entry.id)
            if entry.id not in ranked or key < ranked[entry.id][0]:
                ranked[entry.id] = (key, entry)
        best = sorted(ranked.values(), key=lambda x: x[0])
        usual = [e for key, e in best if not key[0]]
        return (usual or [e for _, e in best])[:limit]

    def _search_japanese(self, q: str, add, via: str = "") -> None:
        exact = self.dict.lookup(q, kata_to_hira(q), limit=10)
        kata = hira_to_kata(q)
        if kata != q:
            exact += self.dict.lookup(kata, None, limit=5)  # げーむ finds ゲーム
        add("exact", via or q, exact)
        if not exact and len(q) > 1:
            words = [w for w in self.analyze(q)["words"] if w["pos_ja"] not in ("補助記号", "記号", "空白")]
            if len(words) == 1:
                w = words[0]
                hits = self.dict.lookup(w["lemma"], w["lemma_reading"] or None, limit=5)
                if not hits and w["surface"] != q:
                    hits = self.dict.lookup(w["surface"], None, limit=5)
                add("deinflected", f"{q} → {w['lemma']}", hits, conj=w["conj"])
            else:
                for w in words:
                    if w["content"]:
                        add("word", f"{w['surface']} → {w['lemma']}" if w["lemma"] != w["surface"] else w["surface"],
                            self.dict.lookup(w["lemma"], w["lemma_reading"] or None, limit=3), conj=w["conj"])
        add("prefix", f"Starting with {q}", self.dict.starting_with(q, limit=20))
        if kata != q:
            add("prefix", f"Starting with {kata}", self.dict.starting_with(kata, limit=10))
