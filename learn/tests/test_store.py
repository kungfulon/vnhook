import sqlite3

import pytest

from vnlearn.store import Store, read_export, text_key


def test_lines_context_and_updates(tmp_path):
    s = Store(tmp_path / "t.db")
    a = s.add_line("text", "六花", "おはよう", seq=1)
    b = s.add_line("choice", "", "家に帰る", seq=2)
    c = s.add_line("text", "", "風が強い", seq=3)
    s.update_line_text(c, "風が強い日だった", 4)
    assert s.line(c)["text"] == "風が強い日だった"
    assert [l["id"] for l in s.recent_lines(10)] == [a, b, c]
    assert [l["id"] for l in s.recent_lines(10, before_id=c)] == [a, b]
    assert [l["id"] for l in s.context_before(c, 5)] == [a]  # choices are not context


def test_explanations_chat_known(tmp_path):
    s = Store(tmp_path / "t.db")
    k = text_key("line", "", "x")
    assert s.explanation(k) is None
    s.save_explanation(k, "line", "Fake", {"translation": "X"})
    assert s.explanation(k)["result"] == {"translation": "X"}
    s.add_chat(1, "user", "why?")
    s.add_chat(1, "assistant", "because", "Fake")
    assert [m["role"] for m in s.chat(1)] == ["user", "assistant"]
    s.clear_chat(1)
    assert s.chat(1) == []
    s.set_known(["猫", "犬"], True)
    s.set_known(["犬"], False)
    assert s.known() == {"猫"}


def test_deck_upsert_and_tsv(tmp_path):
    s = Store(tmp_path / "t.db")
    s.add_card("学童", "がくどう", "schoolchild", "町の学童保育所", "the town's daycare", "", 1)
    s.add_card("学童", "がくどう", "pupil", "町の学童保育所", "the town's daycare", "N1", 1)  # same sentence: update
    s.add_card("風", "かぜ", "wind", "風が強い")
    deck = s.deck()
    assert len(deck) == 2
    tsv = s.deck_tsv().splitlines()
    assert tsv[0].split("\t") == ["学童", "がくどう", "pupil", "町の<b>学童</b>保育所", "the town's daycare", "N1"]
    assert tsv[1].startswith("風\tかぜ\twind\t<b>風</b>が強い")
    s.delete_card(deck[0]["id"])
    assert len(s.deck()) == 1


def test_official_translation_and_older_databases(tmp_path):
    import sqlite3
    path = tmp_path / "old.db"
    con = sqlite3.connect(path)  # the line table as the first release made it
    con.execute("CREATE TABLE line(id INTEGER PRIMARY KEY, seq INTEGER, kind TEXT, name TEXT, text TEXT, "
                "scene INTEGER, line_no INTEGER, created REAL)")
    con.execute("INSERT INTO line(seq, kind, name, text) VALUES(1, 'text', '', '風が強い')")
    con.commit()
    con.close()
    s = Store(path)
    assert s.line(1)["official"] == "" and s.line(1)["official_name"] == ""
    assert s.line(1)["game"] == "" and s.lines_to_count(1) == [{"id": 1, "text": "風が強い"}]
    i = s.add_line("text", "葵", "「はい、そこまで！！」", seq=2, official="And that's it!", official_name="Aoi")
    assert s.line(i)["official"] == "And that's it!" and s.line(i)["official_name"] == "Aoi"
    Store(path)  # opening it again changes nothing


def test_word_counts(tmp_path):
    s = Store(tmp_path / "t.db")
    cat, dog, dog_kana = ("猫", "ねこ", "noun", False), ("犬", "いぬ", "noun", False), ("犬", "いぬ", "noun", True)
    a = s.add_line("text", "", "猫と犬", game="g1")
    b = s.add_line("text", "", "猫だ", game="g1")
    c = s.add_line("text", "", "猫と犬", game="g1")  # shown again: counted once
    d = s.add_line("choice", "", "いぬといぬ", game="g2")
    assert [l["id"] for l in s.lines_to_count(1)] == [a, b, c, d]
    s.save_words({a: [cat, dog], b: [cat], c: [cat, dog], d: [dog_kana, dog_kana]}, 1)
    assert s.lines_to_count(1) == []

    g1 = s.word_frequency("g1")
    assert [(w["lemma"], w["count"], w["rank"], w["running"], w["first_line"]) for w in g1] == [
        ("猫", 2, 1, 2, a), ("犬", 1, 2, 3, a)]
    every = s.word_frequency(None)
    assert [(w["lemma"], w["count"], w["kana"]) for w in every] == [("犬", 3, 2), ("猫", 2, 0)]
    assert s.word_frequency(None, limit=1, offset=1)[0]["lemma"] == "猫"
    assert s.word_games() == [{"id": "g2", "lines": 1}, {"id": "g1", "lines": 2}]

    s.set_known(["猫"], True)
    hidden = s.word_frequency("g1", hide_known=True)
    assert [(w["lemma"], w["rank"], w["known"]) for w in hidden] == [("犬", 2, 0)]  # ranked among all words
    assert s.word_frequency("g1")[0]["known"] == 1
    assert s.word_stats("g1") == {"lines": 2, "words": 3, "distinct_words": 2, "known_words": 2, "known_distinct": 1}
    assert s.word_stats("nope") == {"lines": 0, "words": 0, "distinct_words": 0, "known_words": 0, "known_distinct": 0}

    s.update_line_text(b, "だよ", 5)  # a longer message: counted again
    assert [l["id"] for l in s.lines_to_count(1)] == [b]
    s.save_words({b: []}, 1)
    assert s.word_stats("g1")["words"] == 2
    assert [l["id"] for l in s.lines_to_count(2)] == [a, b, c, d]  # a new analysis counts every line again


def test_export_and_import(tmp_path):
    a = Store(tmp_path / "a.db")
    line = a.add_line("text", "六花", "おはよう", game="anemoi")
    a.add_chat(line, "user", "why?")
    a.add_card("お早う", "おはよう", "good morning", "おはよう", line_id=line)
    a.set_known(["早い"], True)
    a.set_chunk_known("phrase", "気がする", True)
    a.save_explanation("k", "line", "Fake", {"translation": "Good morning."})
    a.export(tmp_path / "out" / "a.db")

    b = Store(tmp_path / "b.db")
    b.add_line("text", "", "gone")
    new = read_export(tmp_path / "out" / "a.db", tmp_path / "new.db")
    b.replace_with(new)
    new.close()
    assert b.recent_lines() == a.recent_lines() and b.deck() == a.deck() and b.known() == {"早い"}
    assert b.chat(line)[0]["content"] == "why?" and b.explanation("k") == a.explanation("k")
    b.add_line("text", "", "still works")
    b.close()
    assert [l["text"] for l in Store(tmp_path / "b.db").recent_lines()] == ["おはよう", "still works"]


def test_import_older_and_foreign_files(tmp_path):
    old = sqlite3.connect(tmp_path / "old.db")
    old.executescript("""
        CREATE TABLE line(id INTEGER PRIMARY KEY, seq INTEGER, kind TEXT, name TEXT, text TEXT, scene INTEGER,
                          line_no INTEGER, created REAL);
        CREATE TABLE explanation(key TEXT PRIMARY KEY, kind TEXT, backend TEXT, result TEXT, created REAL);
        CREATE TABLE chat(id INTEGER PRIMARY KEY, line_id INTEGER, role TEXT, content TEXT, backend TEXT, created REAL);
        CREATE TABLE deck(id INTEGER PRIMARY KEY, word TEXT, reading TEXT, meaning TEXT, sentence TEXT,
                          translation TEXT, note TEXT, line_id INTEGER, created REAL);
        CREATE TABLE known(lemma TEXT PRIMARY KEY, created REAL);
        CREATE TABLE extra(x);
        CREATE TRIGGER t AFTER INSERT ON line BEGIN DELETE FROM deck; END;
        INSERT INTO line VALUES(7, 1, 'text', '', '古い', -1, -1, 0);""")
    old.commit()
    old.close()
    s = read_export(tmp_path / "old.db", tmp_path / "n1.db")
    assert s.line(7)["text"] == "古い" and s.line(7)["game"] == "" and s.lines_to_count(1)
    assert not s._all("SELECT name FROM sqlite_master WHERE type='trigger' OR name='extra'")

    (tmp_path / "text.db").write_text("hello")
    other = sqlite3.connect(tmp_path / "other.db")
    other.execute("CREATE TABLE line(x)")
    other.close()
    Store(tmp_path / "full.db").close()
    whole = (tmp_path / "full.db").read_bytes()
    (tmp_path / "cut.db").write_bytes(whole[:len(whole) // 2])
    for i, name in enumerate(("text.db", "other.db", "cut.db")):
        with pytest.raises(ValueError):
            read_export(tmp_path / name, tmp_path / f"bad{i}.db")
