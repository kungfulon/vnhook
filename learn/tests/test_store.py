from vnlearn.store import Store, text_key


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
    i = s.add_line("text", "葵", "「はい、そこまで！！」", seq=2, official="And that's it!", official_name="Aoi")
    assert s.line(i)["official"] == "And that's it!" and s.line(i)["official_name"] == "Aoi"
    Store(path)  # opening it again changes nothing
