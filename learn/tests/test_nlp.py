from pathlib import Path

import pytest

from vnlearn.dictionary import Dictionary
from vnlearn.hanviet import HanViet
from vnlearn.nlp import Analyzer, furigana, kata_to_hira, strip_game_ruby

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
