from pathlib import Path

import pytest

from vnlearn.dictionary import Dictionary
from vnlearn.hanviet import HanViet
from vnlearn.nlp import Analyzer, counted_words, furigana, kata_to_hira, strip_game_ruby

DB = Path(__file__).resolve().parent.parent / "data" / "jmdict.db"
KDB = DB.with_name("kanji.db")


@pytest.fixture(scope="module")
def analyzer():
    return Analyzer(Dictionary(DB) if DB.exists() else None, HanViet(KDB) if KDB.exists() else None)


def test_furigana_covers_only_kanji():
    assert furigana("食べ", "たべ") == [["食", "た"], ["べ", None]]
    assert furigana("お手伝い", "おてつだい") == [["お", None], ["手伝", "てつだ"], ["い", None]]
    assert furigana("ひらがな", "ひらがな") == [["ひらがな", None]]
    # Readings that do not align fall back to one ruby over everything.
    assert furigana("今日", "きょう") == [["今日", "きょう"]]
    assert furigana("行く", "おこなう") == [["行く", "おこなう"]]
    assert furigana("明日", "") == [["明日", None]]


def test_kata_to_hira():
    assert kata_to_hira("タベル・ー") == "たべる・ー"


def test_game_ruby_is_stripped_with_spans():
    plain, spans = strip_game_ruby("愛に敗れた男、速川麦《ティアーズブラッド》だ")
    assert plain == "愛に敗れた男、速川麦だ"
    assert spans == [{"start": 7, "end": 10, "reading": "ティアーズブラッド"}]


def test_conjugation_chain(analyzer):
    words = analyzer.analyze("食べさせられたくなかった")["words"]
    assert len(words) == 1
    w = words[0]
    assert w["lemma"] == "食べる"
    assert w["conj"] == ["causative", "passive / potential", "want to", "negative", "past"]


def test_te_iru_and_tari(analyzer):
    words = analyzer.analyze("なめられている")["words"]
    assert words[0]["conj"] == ["passive / potential", "te-form", "-te iru (ongoing / resulting state)"]
    words = analyzer.analyze("見たりする")["words"]
    assert words[0]["surface"] == "見たり" and words[0]["conj"] == ["-tari (doing things like)"]


def test_offsets_and_content_flags(analyzer):
    r = analyzer.analyze("「町の学童保育所」")
    text = r["plain"]
    for w in r["words"]:
        assert text[w["start"]:w["end"]] == w["surface"]
    by_surface = {w["surface"]: w for w in r["words"]}
    assert by_surface["町"]["content"] and not by_surface["の"]["content"]


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_noun_compounds_merge_via_jmdict(analyzer):
    surfaces = [w["surface"] for w in analyzer.analyze("学童保育所")["words"]]
    assert surfaces[0] == "学童保育"


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_lookup_prefers_matching_reading(analyzer):
    entries = analyzer.lookup("敗れる", "やぶれる")
    assert entries and "やぶれる" in entries[0]["kana"]
    assert any("defeat" in g for g in entries[0]["senses"][0]["glosses"])
    assert analyzer.lookup("zzzz-no-such-word") == []


@pytest.mark.skipif(not (DB.exists() and KDB.exists()), reason="dictionaries not built")
def test_lookup_adds_hanviet_for_kanji_entries(analyzer):
    entry = analyzer.lookup("説明", "せつめい")[0]
    assert entry["hanviet"]["text"] == "thuyết minh"
    assert [c["kanji"] for c in entry["hanviet"]["chars"]] == ["説", "明"]
    kana_only = analyzer.lookup("ある", "ある")
    assert all(e["hanviet"] is None for e in kana_only if not e["kanji"])


def test_romaji_to_hiragana():
    from vnlearn.romaji import to_hiragana
    assert to_hiragana("taberu") == "たべる"
    assert to_hiragana("kitte") == "きって"
    assert to_hiragana("matcha") == "まっちゃ"
    assert to_hiragana("shinbun") == "しんぶん"
    assert to_hiragana("onna") == "おんな"
    assert to_hiragana("kan'i") == "かんい"
    assert to_hiragana("hon") == "ほん"
    assert to_hiragana("tōkyō") == "とうきょう"
    assert to_hiragana("ra-men") == "らーめん"
    assert to_hiragana("jisho") == to_hiragana("zisyo") == "じしょ"
    assert to_hiragana("cat") is None  # not romaji: English only
    assert to_hiragana("hello world") is None


def _heads(group):
    return [(e["kanji"] or e["kana"])[0] for e in group["entries"]]


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_search_deinflects_and_finds_longer_words(analyzer):
    groups = analyzer.search("食べさせられた")
    assert groups[0]["kind"] == "deinflected" and _heads(groups[0])[0] == "食べる"
    assert groups[0]["conj"][0] == "causative"
    groups = analyzer.search("勉強")
    assert groups[0]["kind"] == "exact" and _heads(groups[0]) == ["勉強"]
    assert groups[1]["kind"] == "prefix" and "勉強会" in _heads(groups[1])
    assert analyzer.search("げーむ")[0]["entries"][0]["kana"][0] == "ゲーム"  # hiragana finds katakana
    phrase = analyzer.search("猫が好き")
    assert [g["kind"] for g in phrase[:2]] == ["word", "word"]
    assert _heads(phrase[0])[0] == "猫" and _heads(phrase[1])[0] == "好き"


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_search_english_and_romaji(analyzer):
    eng = analyzer.search("eat")
    assert eng[0]["kind"] == "english" and _heads(eng[0])[0] == "食べる"
    assert _heads(analyzer.search("dog")[0])[0] == "犬"  # gloss "dog (Canis (lupus) familiaris)"
    assert _heads(analyzer.search("house")[0])[0] == "家"  # before the loanword ハウス
    neko = analyzer.search("neko")
    exact = next(g for g in neko if g["kind"] == "exact")
    assert exact["title"] == "neko → ねこ" and _heads(exact)[0] == "猫"
    ids = [e["id"] for g in neko for e in g["entries"]]
    assert len(ids) == len(set(ids))  # each entry appears once
    assert analyzer.search("zzqqxx") == [] and analyzer.search("  ") == []


@pytest.mark.skipif(not (DB.exists() and KDB.exists()), reason="dictionaries not built")
def test_search_by_hanviet(analyzer):
    def hanviet(q):
        return next((_heads(g) for g in analyzer.search(q) if g["kind"] == "hanviet"), [])
    assert hanviet("thuyết minh") == ["説明"]
    assert hanviet("thuyet minh") == ["説明"]  # without diacritics
    assert hanviet("Âm nhạc") == ["音楽"]
    assert hanviet("ngân hàng") == ["銀行"]  # a word-level reading, not 言行 ngôn hành
    assert hanviet("sự vụ sở") == ["事務所"]
    assert "道" in hanviet("đạo") and "机" not in hanviet("an")  # 机 only through its spelling 案
    groups = analyzer.search("thuyết minh")
    assert [g["kind"] for g in groups] == ["hanviet"]  # Vietnamese letters: no English or romaji search
    assert hanviet("xyzzy") == []


def test_counted_words_are_content_words(analyzer):
    words = analyzer.analyze("「俺は３回、町にある店へ行った」")["words"]
    # No particles, auxiliaries, punctuation or numbers (３回); ある is written in kana.
    assert counted_words(words) == [("俺", "おれ", "pronoun", False), ("町", "まち", "noun", False),
                                    ("有る", "ある", "verb", True), ("店", "みせ", "noun", False),
                                    ("行く", "いく", "verb", False)]


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_meaning_follows_the_part_of_speech(analyzer):
    assert analyzer.meaning("で", "で", "conjunction").startswith("so, therefore")  # not 出, nor the particle
    assert analyzer.meaning("そう", "そう", "adverb").startswith("in that way")  # 然う, the 37th entry
    assert analyzer.meaning("そう", "そう", "na-adjective").startswith("appearing that")
    assert analyzer.meaning("為る", "する", "verb").startswith("to do")
    assert analyzer.meaning("ニッタ", "にった", "noun") == ""
