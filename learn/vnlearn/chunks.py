"""Finds the multi-word chunks of an analyzed line (nlp.Analyzer.analyze) that
are worth learning whole, offline:

* "grammar": sentence patterns such as ～てしまう or ～たほうがいい, from PATTERNS;
* "phrase": expressions JMdict lists (気がする, 仕方がない), in any conjugation;
* "collocation": words that go together (約束を守る, じっと見る, 強い風), by part of
  speech. A single one proves little; how often it comes up ranks it.
"""
from __future__ import annotations

import re
from dataclasses import dataclass

KINDS = ("collocation", "phrase", "grammar")


@dataclass(frozen=True)
class Chunk:
    kind: str
    key: str      # the same for every spelling and conjugation
    text: str     # dictionary form, as this line writes it
    surface: str  # the part of the line


# --- grammar -----------------------------------------------------------------------
# て/で of a verb: not the で of 何で, ないで or a noun.
TE = r"(?:て|(?<=[^な][んい])で)"
END = r"(?=[。、…！？!?」』）♪ー〜～\s]|$)"

# (pattern, meaning, regex). A match has to start where a token starts, and
# each part of a line belongs to one pattern: the earlier in this list wins,
# so longer patterns come before the ones they contain.
PATTERNS: list[tuple[str, str, str]] = [
    ("～てくれてありがとう", "thank you for doing", TE + r"くれてありがと(?:う)?"),
    ("～てくれない？・～てくれる？", "will you do … (for me)?", TE + r"くれ(?:ない|る|ません|ます)(?:か)?(?=[？?])"),
    ("～させてください・～させてもらう", "please let me do; I'll take the liberty of doing",
     r"させて(?:ください|下さい|もら[わいうえおっ]|いただ[かきくけこい]|くれ)"),
    ("～てはいけない・～ちゃだめ", "must not do",
     r"(?:" + TE + r"は|ちゃ|(?<=ん)じゃ)(?:いけ(?:ない|ません)|だめ|ダメ|駄目|なら(?:ない|ぬ))"),
    ("～てもいい", "may do; it's fine to", TE + r"も(?:いい|良い|よい|よかっ|良かっ|構わ|かまわ)"),
    ("～なくてもいい", "don't have to", r"なくて(?:も)?(?:いい|良い|よい|構わ|かまわ)"),
    ("～なければならない・～なきゃ", "have to",
     r"(?:なければ|なけりゃ)(?:なら|いけ)(?:ない|ません)?|なくては(?:なら|いけ)(?:ない|ません)?|なくちゃ|なきゃ|"
     r"ないと(?:いけ(?:ない|ません)|だめ|ダメ|駄目)|ねばなら(?:ない|ぬ)?"),
    ("～ばよかった・～たらよかった", "should have done; I wish I had", r"(?:ば|たら)(?:よか|良か)った"),
    ("～ばいい・～たらいい", "should do; all you have to do is", r"(?:ば|たら)(?:いい|良い|よい)"),
    ("～たらどう", "why don't you", r"(?:たら|(?<=ん)だら)どう"),
    ("～たほうがいい", "had better; it's better to", r"(?:ほう|方)が(?:いい|良い|よい|よかった|良かった|まし|マシ)"),
    ("～てよかった", "I'm glad that", TE + r"(?:よか|良か)った"),
    ("～てほしい", "want someone to do", TE + r"(?:ほし|欲し)(?:い|かった|く)"),
    ("～てください", "please do", TE + r"(?:ください|下さい)"),
    ("～ないで(ください)", "don't do; without doing", r"ないで(?:ください|下さい|くれ|よ|ね|" + END + r")"),
    ("～てしまう・～ちゃう", "end up doing; do completely",
     TE + r"(?:しま|仕舞)(?:う|った|って|い|わ|え|お)|(?:ちゃ|(?<=[んい])じゃ)(?:う|った|って|います|いました|わない|えば|おう)"),
    ("～ておく", "do in advance; leave as it is", TE + r"(?:お|置)(?:く|きます|きたい|いた|いて|け|こう)"),
    ("～てみる", "try doing", TE + r"(?:み|見)(?:る|た|て|よう|ます|ません|ましょう|れば|ろ|な)"),
    ("～てくれる", "do for me; be kind enough to", TE + r"くれ(?:る|た|て|ない|なかった|ます|ません|よ|れば)?"),
    ("～てもらう", "have someone do; get someone to", TE + r"(?:もら|貰)(?:う|った|って|い|わ|え|お)"),
    ("～てあげる", "do for someone", TE + r"(?:あげ|上げ)(?:る|た|て|ない|ます|よう|れば)"),
    ("～てくる", "come to; start to; go and do", TE + r"(?:く(?:る|れば)|き(?:た|て|ます|ました)|来(?:る|た|て|ます|ました))"),
    ("～ていく", "go on doing; do and go", TE + r"(?:い|行)(?:く|った|って|こう|きます|けば|きたい)"),
    ("～てから", "after doing; since", TE + r"から"),
    ("～ても", "even if; even though", TE + r"も(?!ら)"),
    ("～わけがない・～はずがない", "there's no way that", r"(?:わけ|訳|はず|筈)(?:が|は|も)?な(?:い|かった|かろう)|(?:わけ|はず)が(?:ありません|あるか)"),
    ("～わけではない", "it doesn't mean that; not exactly", r"(?:わけ|訳)(?:では|じゃ|でも)(?:な(?:い|かった|く)|ありません)"),
    ("～わけにはいかない", "can't (in good conscience)", r"(?:わけ|訳)には(?:いか|行か)"),
    ("～わけだ", "so that's why; it means that", r"(?:わけ|訳)(?:だ|です|か)"),
    ("～はずだ", "should be; is supposed to", r"(?:はず|筈)(?:だ|です|な|の)"),
    ("～かもしれない", "might; maybe", r"かも(?:しれ|知れ)(?:ない|ません|ん|ず|なかった)?|かも(?:な|ね|よ|" + END + r")"),
    ("～に違いない", "must be; no doubt", r"に(?:違い|ちがい)な(?:い|かった)"),
    ("～(よ)うとする", "try to; be about to", r"(?<=[うよ])と(?:する|した|して|します|しない)"),
    ("～ようにする", "make sure to; try to (regularly)", r"(?:よう|様)に(?:する|した|して|します|しよう|しない)"),
    ("～ようになる", "come to; reach the point where", r"(?:よう|様)に(?:なる|なった|なって|なり|なれ)"),
    ("～ことができる", "can; be able to", r"(?:こと|事)が(?:でき|出来)(?:る|た|ない|ます|なかった)?"),
    ("～ことがある", "have (done); sometimes", r"(?:こと|事)が(?:ある|あった|ない|なかった|あり)"),
    ("～ことにする", "decide to", r"(?:こと|事)に(?:する|した|して|します|しよう)"),
    ("～ことになる", "it's been decided that; end up", r"(?:こと|事)に(?:なる|なった|なって|なり)"),
    ("～たばかり", "have just done", r"(?:た|(?<=ん)だ)ばかり"),
    ("～ばかり", "nothing but; only", r"(?:ばかり|ばっかり)"),
    ("～ところだ", "be just about to; be in the middle of; have just", r"(?<=[るた])ところ(?:だ|です|なの|なん)"),
    ("～しかない", "have no choice but; there's only", r"しか(?:ない|なかった|ありません|なさそう)"),
    ("～しか…ない", "only; nothing but", r"しか(?![しも])"),
    ("～つもり", "intend to; believe oneself to be", r"(?:つもり|積もり)"),
    ("～ために", "in order to; for the sake of; because of", r"(?:ため|為)(?:に|の|なら)"),
    ("～せいで", "because of (something bad)", r"(?:せい|所為)(?:で|だ|か)"),
    ("～おかげで", "thanks to", r"(?:おかげ|お陰)(?:で|だ|です)"),
    ("～くせに", "even though (reproachful)", r"(?:くせ|癖)に"),
    ("～うちに", "while; before", r"(?<=[るい])うちに"),
    ("～たびに", "every time", r"(?<=[るの])(?:たび|度)に"),
    ("～まま", "still in the state of; as it is", r"(?<=[たのい])まま"),
    ("～ながら", "while doing", r"(?<![念然])ながら"),
    ("～ずに", "without doing", r"ずに"),
    ("～すぎる", "too much", r"(?:すぎ|過ぎ)(?:る|た|て|だ|です|な|ます|よ|" + END + r")"),
    ("～やすい・～にくい", "easy to; hard to", r"(?<=[いきしちにみりぎじびけせてねめれえげべ])(?:やす|にく)(?:い|く|かった)"),
    ("～みたい", "like; it seems", r"みたい(?:な|に|だ|です|" + END + r")"),
    ("～ような・～ように", "like; as if; so that", r"(?:よう|様)(?:な|に)(?!い)"),
    ("～らしい", "apparently; I hear; typical of", r"らしい"),
    ("～っぽい", "-ish; tends to", r"っぽ(?:い|く|かった)"),
    ("～として", "as (a role); in the capacity of", r"として(?!い|る)"),
    ("～について", "about; concerning", r"について(?![いくき])"),
    ("～に対して", "toward; against; in contrast to", r"に(?:対し|たいし)て?"),
    ("～にとって", "for; from the point of view of", r"にとって"),
    ("～によって・～によると", "by; depending on; according to", r"に(?:よって|よると|よれば)"),
    ("～さえ", "even; if only", r"さえ"),
    ("～くらい・～ぐらい", "about; to the extent that; at least", r"[くぐ]らい"),
    ("～ほど", "to the extent that; the more", r"(?:ほど|程)"),
    ("～んだけど", "it's just that; so … (leading up to something)", r"(?:ん|の)(?:だ|です)(?:けど|けれど|が)"),
    ("～というか・～っていうか", "or rather; I mean", r"(?:と|って)(?:いう|言う|ゆう)か"),
    ("～という", "called; the fact that", r"という"),
    ("～なんて", "such a thing as; how …!", r"なんて"),
    ("～とか", "things like; or something", r"とか(?!い)"),
    ("～のに", "even though; if only", r"のに" + END),
    ("～じゃないか・～じゃん", "isn't it?; see?", r"じゃない(?:か|です|の|" + END + r")|じゃん(?=[。、…！？!?」』かよね]|$)"),
    ("～かな", "I wonder", r"かな(?:ぁ|あ|" + END + r")"),
    ("～っけ", "what was it again?", r"っけ" + END),
    ("～よね", "right?; isn't it", r"よね"),
]
_COMPILED = [(p, re.compile(rx)) for p, _, rx in PATTERNS]
GRAMMAR_MEANING = {p: meaning for p, meaning, _ in PATTERNS}


def _free(start: int, end: int, taken: list[tuple[int, int]]) -> bool:
    return all(end <= a or start >= b for a, b in taken)


def _grammar(plain: str, words: list[dict]) -> list[tuple[int, int, Chunk]]:
    starts = set()
    for w in words:
        pos = w["start"]
        for part in w["parts"]:
            starts.add(pos)
            pos += len(part)
    found: list[tuple[int, int, Chunk]] = []
    for pattern, rx in _COMPILED:
        for m in rx.finditer(plain):
            if m.end() > m.start() and m.start() in starts and _free(*m.span(), [f[:2] for f in found]):
                found.append((m.start(), m.end(), Chunk("grammar", pattern, pattern, m.group())))
    return found


# --- set phrases ---------------------------------------------------------------------
MAX_PHRASE_WORDS = 7
# Listed as expressions, but grammar (PATTERNS has what matters) or not worth a card.
GRAMMAR_HEADS = {"事", "様", "訳", "為", "筈", "所為"}
NOT_PHRASES = {"誰が", "何も", "探しに", "中でも", "上では", "そうです", "しようとする", "どうしたん"}
SYMBOLS = {"補助記号", "記号", "空白"}


def _forms(words: list[dict]) -> list[str]:
    """How a dictionary may list these words: as they stand (お願いします), or
    with the last one in its dictionary form (気がした -> 気がする) or plain
    negative (話にならなかった -> 話にならない)."""
    head, last = "".join(w["surface"] for w in words[:-1]), words[-1]
    forms = [head + last["surface"], head + last["base"]]
    if "negative" in last["conj"][:1]:
        forms.insert(1, head + last["parts"][0] + "ない")
    return list(dict.fromkeys(forms))


def _phrases(words: list[dict], dictionary) -> list[tuple[int, int, Chunk]]:
    found = []
    i = 0
    while i < len(words):
        step = 1
        w = words[i]
        if (w["content"] or w["pos_ja"] == "接頭辞") and (w["lemma"] not in GRAMMAR_HEADS or "な" in w["surface"]):
            for n in range(min(MAX_PHRASE_WORDS, len(words) - i), 1, -1):
                group = words[i:i + n]
                if any(w["pos_ja"] in SYMBOLS for w in group):
                    continue
                # まもなく is a word of its own, not a form of まもない.
                surface = "".join(g["surface"] for g in group)
                if surface in NOT_PHRASES or (dictionary.has(surface) and not dictionary.expression(surface)):
                    continue
                hit = next(((f, e) for f in _forms(group) if len(f) > 3 or any("一" <= c <= "鿿" for c in f)
                            if (e := dictionary.expression(f))), None)
                if hit and hit[0] not in NOT_PHRASES:
                    form, entry = hit
                    found.append((group[0]["start"], group[-1]["end"],
                                  Chunk("phrase", (entry.kanji or entry.kana)[0], form, surface)))
                    step = n
                    break
        i += step
    return found


# --- collocations ----------------------------------------------------------------------
PARTICLES = {"を", "が", "に", "で", "と", "へ", "から", "まで"}
# UniDic lemmas. Nouns that only carry grammar, and words that go with anything.
FORMAL_NOUNS = {"事", "物", "者", "為", "訳", "所", "時", "方", "様", "筈", "積もり", "積り", "儘", "内", "中", "上", "奴", "人",
                "本当", "感じ", "何", "皆", "自分", "一つ", "二人", "一人", "今", "前", "後", "側", "辺り", "風", "程", "位"}
# に関する, による and the like are grammar.
GENERIC_VERBS = {"因る", "関する", "対する", "居る", "言う", "思う", "御座る", "呉れる", "仰る", "下さる"}
GENERIC_ADVERBS = {"然う", "そう", "如何", "どう", "もう", "未だ", "まだ", "斯う", "こう", "ああ", "又", "また", "とても", "一寸",
                   "ちょっと", "矢張り", "やはり", "多分", "きっと", "全く", "もっと", "何故", "なぜ", "余り", "本当", "もし",
                   "例えば", "既に", "結局", "実は", "寧ろ", "一体", "まさか", "兎に角", "取り敢えず", "流石", "先ず", "何で",
                   "初めて", "全然", "今更", "丸で", "折角", "是非", "やっと", "何と", "ずっと"}


def _plain_noun(w: dict) -> bool:
    """A common noun that means something on its own: no name, number, time word (今日) or 事."""
    return (w["pos_ja"] == "名詞" and w["pos2"].startswith("普通名詞") and "副詞可能" not in w["pos2"]
            and w["lemma"] not in FORMAL_NOUNS and not any(c.isdigit() for c in w["lemma"])
            and any(c.isalpha() for c in w["surface"]))


def _predicate(words: list[dict], i: int) -> tuple[str, str, int, dict] | None:
    """The verb or adjective at i as (lemma, dictionary form as written, next
    index, its inflecting word); a noun with する counts as one verb."""
    if i >= len(words):
        return None
    w = words[i]
    if w["pos_ja"] in ("動詞", "形容詞"):
        return w["lemma"], w["base"], i + 1, w
    if w["pos_ja"] == "形状詞" and not w["pos2"].startswith("助動詞語幹"):
        return w["lemma"], w["base"], i + 1, w
    if w["pos_ja"] == "名詞" and i + 1 < len(words) and words[i + 1]["lemma"] == "為る" \
            and words[i + 1]["pos_ja"] == "動詞":
        return w["lemma"] + "為る", w["surface"] + "する", i + 2, words[i + 1]
    return None


def _voiced(w: dict) -> bool:
    """Passive, causative and て + receiving verbs move the particles around: 先生に怒られる isn't に怒る."""
    return any(c.startswith(("passive", "causative", "-te morau", "-te kureru", "-te ageru")) for c in w["conj"])


def _collocations(words: list[dict]) -> list[tuple[int, int, Chunk]]:
    found = []

    def add(first: dict, last: int, key: list[str], text: str) -> None:
        span = words[words.index(first):last]
        found.append((span[0]["start"], span[-1]["end"],
                      Chunk("collocation", "|".join(key), text, "".join(w["surface"] for w in span))))

    for i, w in enumerate(words):
        nxt = words[i + 1] if i + 1 < len(words) else None
        if nxt is None:
            break
        if _plain_noun(w) and nxt["pos_ja"] == "助詞" and nxt["surface"] in PARTICLES:
            particle, j = nxt["surface"], i + 2
            if j < len(words) and words[j]["pos_ja"] == "副詞":  # 約束をちゃんと守る
                j += 1
            hit = _predicate(words, j)
            if not hit:
                continue
            lemma, base, end, verb = hit
            if (particle == "を" and verb["pos_ja"] != "動詞") or (j > i + 2 and lemma == "為る"):
                continue  # 顔を赤くする, 目をキラキラさせる: the adjective or adverb is what matters
            if lemma in GENERIC_VERBS or (particle in ("に", "と") and lemma in ("成る", "為る")) \
                    or (particle == "で" and lemma in ("有る", "無い", "良い")) or (particle != "を" and _voiced(verb)):
                continue
            add(w, end, [w["lemma"], particle, lemma], w["surface"] + particle + base)
        elif w["pos_ja"] == "副詞" and not {w["lemma"], w["surface"]} & GENERIC_ADVERBS:
            j = i + 1
            if nxt["pos_ja"] == "助詞" and nxt["surface"] == "と":  # ゆっくりと歩く
                j += 1
            hit = _predicate(words, j)
            if hit and hit[0] not in GENERIC_VERBS and words[j]["pos_ja"] != "形状詞" and hit[0] != "無い":
                add(w, hit[2], [w["lemma"], "", hit[0]], w["surface"] + hit[1])
        elif _plain_noun(nxt) and w["lemma"] not in ("無い", "良い") and (
                (w["pos_ja"] == "形容詞" and w["surface"] == w["base"])
                or (w["pos_ja"] == "形状詞" and not w["pos2"].startswith("助動詞語幹") and w["conj"] == ["attributive (な)"])):
            add(w, i + 2, [w["lemma"], "", nxt["lemma"]], w["surface"] + nxt["surface"])
    return found


def find_chunks(analysis: dict, dictionary=None) -> list[Chunk]:
    """The chunks of an analyzed line, each once. A collocation that is also a
    set phrase is only the phrase."""
    words = analysis["words"]
    grammar = _grammar(analysis["plain"], words)
    phrases = [p for p in (_phrases(words, dictionary) if dictionary else [])
               if not any(a <= p[0] and p[1] <= b for a, b, _ in grammar)]
    particles = [g[:2] for g in grammar if g[2].key.startswith("～に")]  # 件について isn't 件につく
    collocations = [c for c in _collocations(words) if _free(c[0], c[1], [p[:2] for p in phrases] + particles)]
    out: dict[tuple[str, str], Chunk] = {}
    for _, _, c in sorted(grammar + phrases + collocations, key=lambda f: f[0]):
        out.setdefault((c.kind, c.key), c)
    return list(out.values())
