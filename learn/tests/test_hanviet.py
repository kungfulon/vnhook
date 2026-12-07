from pathlib import Path

import pytest

from vnlearn.hanviet import HanViet, align, choose, ja_parts, vi_parts

DB = Path(__file__).resolve().parent.parent / "data" / "kanji.db"


def test_vietnamese_syllable_parts():
    assert vi_parts("thuyết") == ("th", "uyê", "t")
    assert vi_parts("nhạc") == ("nh", "a", "c")
    assert vi_parts("quốc") == ("qu", "uô", "c")
    assert vi_parts("hội") == ("h", "ô", "i")
    assert vi_parts("giác") == ("gi", "a", "c")
    assert vi_parts("ái") == ("", "a", "i")
    assert vi_parts("nguy") == ("ng", "uy", "")


def test_japanese_on_parts():
    assert ja_parts("セツ") == ("s", "e", "t")
    assert ja_parts("ガク") == ("g", "a", "k")
    assert ja_parts("きょう") == ("k", "o", "long")
    assert ja_parts("ヘン") == ("h", "e", "n")
    assert ja_parts("カ") == ("k", "a", "open")


def test_choose_by_sound_correspondence():
    assert choose(["lạc", "nhạc"], "ガク") == "nhạc"
    assert choose(["lạc", "nhạc"], "ラク") == "lạc"
    assert choose(["duyệt", "thoát", "thuế", "thuyết", "thót"], "セツ") == "thuyết"
    assert choose(["duyệt", "thoát", "thuế", "thuyết", "thót"], "ゼイ") == "thuế"
    assert choose(["dịch", "dị"], "イ") == "dị"
    assert choose(["dịch", "dị"], "エキ") == "dịch"
    assert choose(["hành", "hàng"], None) == "hành"
    assert choose([], "カ") == ""
    # A curated reading wins when its consonants fit, even if the vowel check would drop it.
    assert choose(["đan", "đơn"], "タン", preferred="đơn") == "đơn"
    assert choose(["thuế", "thuyết"], "ゼイ", preferred="thuyết") == "thuế"


def test_align_handles_gemination_voicing_and_kun():
    ons = {"学": ["ガク"], "校": ["コウ"], "三": ["サン"], "杯": ["ハイ"], "毎": ["マイ"], "朝": ["チョウ"]}
    on_of = lambda ch: ons.get(ch, [])
    assert align("学校", "がっこう", on_of) == ["ガク", "コウ"]
    assert align("三杯", "さんばい", on_of) == ["サン", "ハイ"]
    assert align("毎朝", "まいあさ", on_of) == ["マイ", None]          # 朝 read あさ (kun)
    assert align("敗れる", "やぶれる", lambda ch: ["ハイ"]) == [None, None, None]


@pytest.mark.skipif(not DB.exists(), reason="kanji data not built (python -m vnlearn setup)")
@pytest.mark.parametrize("word,reading,expected", [
    ("説明", "せつめい", "thuyết minh"), ("小説", "しょうせつ", "tiểu thuyết"),
    ("音楽", "おんがく", "âm nhạc"), ("快楽", "かいらく", "khoái lạc"),
    ("危険", "きけん", "nguy hiểm"), ("国語", "こくご", "quốc ngữ"), ("変化", "へんか", "biến hóa"),
    ("日本", "にほん", "nhật bản"), ("学生", "がくせい", "học sinh"), ("時間", "じかん", "thời gian"),
    ("社会", "しゃかい", "xã hội"), ("学校", "がっこう", "học hiệu"), ("発展", "はってん", "phát triển"),
    ("出発", "しゅっぱつ", "xuất phát"), ("天文台", "てんもんだい", "thiên văn đài"),
    ("学童保育", "がくどうほいく", "học đồng bảo dục"), ("図書館", "としょかん", "đồ thư quán"),
    ("地図", "ちず", "địa đồ"), ("銀行", "ぎんこう", "ngân hàng"), ("社長", "しゃちょう", "xã trưởng"),
    ("予定", "よてい", "dự định"), ("選択", "せんたく", "tuyển trạch"), ("桜", "さくら", "anh"),
    ("町", "まち", "đinh"), ("今日", "きょう", "kim nhật"),
    # simplified kanji read through their traditional form (畫, 傳, 單, 會)
    ("映画", "えいが", "ánh họa"), ("計画", "けいかく", "kế hoạch"), ("手伝い", "てつだい", "thủ truyền"),
    ("単語", "たんご", "đơn ngữ"), ("会話", "かいわ", "hội thoại"), ("勉強", "べんきょう", "miễn cưỡng"),
    ("少女", "しょうじょ", "thiếu nữ"), ("女性", "じょせい", "nữ tính"), ("少数", "しょうすう", "thiểu số"),
    ("台詞", "せりふ", "đài từ"), ("事務所", "じむしょ", "sự vụ sở"), ("人間", "にんげん", "nhân gian"),
])
def test_word_readings(word, reading, expected):
    hv = HanViet(DB)
    assert hv.word(word, reading)["text"] == expected


@pytest.mark.skipif(not DB.exists(), reason="kanji data not built (python -m vnlearn setup)")
def test_word_details_and_kana_only():
    hv = HanViet(DB)
    r = hv.word("敗れる", "やぶれる")
    assert r["text"] == "bại" and r["chars"][0]["kanji"] == "敗"
    assert "nhạc" in hv.word("音楽", "おんがく")["chars"][1]["all"]
    assert hv.word("ひらがな", "ひらがな") is None
