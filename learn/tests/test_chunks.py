from pathlib import Path

import pytest

from vnlearn.chunks import GRAMMAR_MEANING, PATTERNS, find_chunks
from vnlearn.dictionary import Dictionary
from vnlearn.nlp import Analyzer

DB = Path(__file__).resolve().parent.parent / "data" / "jmdict.db"
needs_dict = pytest.mark.skipif(not DB.exists(), reason="dictionary not built")


@pytest.fixture(scope="module")
def analyzer():
    return Analyzer(Dictionary(DB) if DB.exists() else None)


def chunks(analyzer, text, kind):
    return [c.text for c in find_chunks(analyzer.analyze(text), analyzer.dict) if c.kind == kind]


def test_pattern_names_are_unique():
    assert len(GRAMMAR_MEANING) == len(PATTERNS)


@pytest.mark.parametrize("text, expected", [
    ("宿題を忘れてしまった。", "～てしまう・～ちゃう"),
    ("全部飲んじゃった。", "～てしまう・～ちゃう"),
    ("もう帰ったほうがいいよ。", "～たほうがいい"),
    ("明日は雨が降るかもしれない。", "～かもしれない"),
    ("早く行かなきゃ！", "～なければならない・～なきゃ"),
    ("ここで寝てはいけない。", "～てはいけない・～ちゃだめ"),
    ("手伝ってくれてありがとう。", "～てくれてありがとう"),
    ("もっと早く言えばよかった。", "～ばよかった・～たらよかった"),
    ("日本に行ったことがある。", "～ことがある"),
    ("この漢字は読みにくい。", "～やすい・～にくい"),
])
def test_grammar_patterns(analyzer, text, expected):
    assert expected in chunks(analyzer, text, "grammar")


def test_grammar_does_not_match_inside_words(analyzer):
    assert chunks(analyzer, "とても楽しい。しかし、なるほど。", "grammar") == []
    assert "～ても" not in chunks(analyzer, "何でも食べる。", "grammar")
    assert "～てある" not in chunks(analyzer, "彼は学生である。", "grammar")


def test_collocations_in_any_conjugation(analyzer):
    assert "傘をさす" in chunks(analyzer, "少女が傘をさして歩く。", "collocation")
    assert "魔法を唱える" in chunks(analyzer, "魔法をちゃんと唱えられなかった。", "collocation")
    assert "赤い帽子" in chunks(analyzer, "赤い帽子の子。", "collocation")
    found = {c.key for t in ("手紙を書いた", "手紙を書かない") for c in find_chunks(analyzer.analyze(t)) if c.kind == "collocation"}
    assert len(found) == 1


def test_collocations_leave_out_grammar_and_names(analyzer):
    for text in ("夢のような目だった。", "顔を赤くする。", "その件について話す。", "先生に怒られた。", "今日は東京に行く。", "そんなことを言う。"):
        assert chunks(analyzer, text, "collocation") == [], text


@needs_dict
def test_set_phrases_are_found_in_their_dictionary_form(analyzer):
    assert chunks(analyzer, "嫌な予感、いや、そんな気がした。", "phrase") == ["気がする"]
    assert "話にならない" in chunks(analyzer, "全然話にならなかった。", "phrase")
    # A phrase isn't listed as a collocation as well.
    assert "気がする" not in chunks(analyzer, "そんな気がした。", "collocation")
    assert chunks(analyzer, "まもなく到着します。", "phrase") == []
