import asyncio
from pathlib import Path

import pytest
from fastapi.testclient import TestClient

from vnlearn import config
from vnlearn.dictionary import Dictionary
from vnlearn.feed import run_feed
from vnlearn.hanviet import HanViet
from vnlearn.llm import LLMResult
from vnlearn.nlp import Analyzer
from vnlearn.server import create_app
from vnlearn.store import Store

DB = Path(__file__).resolve().parent.parent / "data" / "jmdict.db"
KDB = DB.with_name("kanji.db")


class FakeBackend:
    label = "Fake"

    def __init__(self):
        self.calls = []

    async def complete(self, system, prompt, schema=None):
        self.calls.append((system, prompt, schema))
        if schema is None:
            return LLMResult("Because **は** marks the topic.", "Fake · 0.1 s")
        props = schema["properties"]
        if "literal" in props:
            return LLMResult({"translation": "Good morning.", "literal": "early", "breakdown": [], "grammar": [],
                              "vocabulary": [{"word": "お早う", "reading": "おはよう", "meaning": "good morning", "note": ""}],
                              "nuance": ""}, "Fake · 0.1 s")
        if "real_life" in props:
            return LLMResult({"meaning": "to put up an umbrella", "usage": [], "real_life": ["yes"], "variations": [],
                              "examples": [], "mistakes": [], "related": []}, "Fake")
        if "verdict" in props:
            return LLMResult({"verdict": "natural", "corrected": "傘をさします。", "reading": "", "translation": "",
                              "feedback": "Good."}, "Fake")
        if "meaning_here" in props:
            return LLMResult({"meaning_here": "town", "explanation": "", "examples": [], "related": []}, "Fake")
        return LLMResult({"meaning": "cat"}, "Fake")


@pytest.fixture
def env(tmp_path, monkeypatch):
    monkeypatch.setattr(config, "DATA_DIR", tmp_path)
    backend = FakeBackend()
    settings = config.Settings()
    app = create_app(settings=settings, store=Store(tmp_path / "v.db"),
                     analyzer=Analyzer(Dictionary(DB) if DB.exists() else None, HanViet(KDB) if KDB.exists() else None),
                     backend_factory=lambda: backend, start_feed=False)
    with TestClient(app) as client:
        yield client, app, backend, settings


def feed(client, app, event):
    client.portal.call(app.state.on_event, event)


def test_feed_lines_updates_and_replay(env):
    client, app, _, _ = env
    feed(client, app, {"type": "hello", "module": "SiglusEngine.exe"})
    feed(client, app, {"type": "text", "seq": 1, "name": "六花", "text": "おはようございます"})
    feed(client, app, {"type": "text", "seq": 2, "name": "", "text": "愛に敗れた"})
    feed(client, app, {"type": "text", "seq": 3, "name": "", "text": "愛に敗れた男、速川麦《ティアーズブラッド》", "update": True})
    feed(client, app, {"type": "text", "seq": 4, "name": "", "text": "愛に敗れた男、速川麦《ティアーズブラッド》"})  # replay
    feed(client, app, {"type": "choice", "seq": 5, "index": 0, "text": "家に帰る"})
    lines = client.get("/api/lines").json()
    assert [l["kind"] for l in lines] == ["text", "text", "choice"]
    second = lines[1]
    assert second["plain"] == "愛に敗れた男、速川麦"
    assert second["ruby"] == [{"start": 7, "end": 10, "reading": "ティアーズブラッド"}]
    assert all("known" in w for w in second["words"])
    assert client.get("/api/state").json()["hook"]["message"] == "connected to SiglusEngine.exe"


def test_explain_is_cached_and_uses_context(env):
    client, app, backend, _ = env
    feed(client, app, {"type": "text", "name": "麦", "text": "よかったな"})
    feed(client, app, {"type": "text", "name": "六花", "text": "おはようございます"})
    line_id = client.get("/api/lines").json()[-1]["id"]
    r = client.post(f"/api/lines/{line_id}/explain", json={}).json()
    assert r["translation"] == "Good morning." and r["_cached"] is False
    system, prompt, schema = backend.calls[-1]
    assert "【麦】 よかったな" in prompt and "【六花】 おはようございます" in prompt and "JLPT N4" in system
    r = client.post(f"/api/lines/{line_id}/explain", json={}).json()
    assert r["_cached"] is True and len(backend.calls) == 1
    detail = client.get(f"/api/lines/{line_id}").json()
    assert detail["explanation"]["translation"] == "Good morning." and detail["explained"] is True
    client.post(f"/api/lines/{line_id}/explain", json={"force": True})
    assert len(backend.calls) == 2


def test_official_translation_reaches_the_page_and_the_tutor(env):
    client, app, backend, _ = env
    feed(client, app, {"type": "text", "seq": 1, "name": "葵", "text": "「あと５秒！」",
                       "official": {"lang": "en", "name": "Aoi", "text": "Five seconds left!"}})
    feed(client, app, {"type": "text", "seq": 2, "name": "葵", "text": "「はい、そこまで！！」",
                       "official": {"lang": "en", "name": "Aoi", "text": "And that's it!"}})
    feed(client, app, {"type": "choice", "seq": 3, "index": 0, "text": "声をかける",
                       "official": {"lang": "en", "text": "Call out to her"}})
    lines = client.get("/api/lines").json()
    assert [(l["official_name"], l["official"]) for l in lines] == [
        ("Aoi", "Five seconds left!"), ("Aoi", "And that's it!"), ("", "Call out to her")]
    client.post(f"/api/lines/{lines[1]['id']}/explain", json={})
    system, prompt, _ = backend.calls[-1]
    assert "【葵】 「はい、そこまで！！」 (official: And that's it!)" in prompt
    assert "【葵】 「あと５秒！」 (official: Five seconds left!)" in prompt  # context
    assert "official English translation" in system


def test_word_ask_known_deck(env):
    client, app, backend, _ = env
    feed(client, app, {"type": "text", "name": "", "text": "町の学童保育所"})
    line = client.get("/api/lines").json()[-1]
    assert client.post(f"/api/lines/{line['id']}/word", json={"index": 0}).json()["meaning_here"] == "town"
    assert client.post(f"/api/lines/{line['id']}/word", json={"index": 99}).status_code == 400
    ans = client.post(f"/api/lines/{line['id']}/ask", json={"question": "why の?"}).json()
    assert "topic" in ans["answer"]
    client.post(f"/api/lines/{line['id']}/ask", json={"question": "and here?"})
    assert "Learner: why の?" in backend.calls[-1][1]  # earlier turns are in the prompt
    assert len(client.get(f"/api/lines/{line['id']}").json()["chat"]) == 4

    client.post("/api/known", json={"lemmas": ["町"], "known": True})
    words = client.get("/api/lines").json()[-1]["words"]
    assert next(w for w in words if w["surface"] == "町")["known"] is True

    client.post("/api/deck", json={"word": "町", "reading": "まち", "meaning": "town", "sentence": "町の学童保育所"})
    assert len(client.get("/api/deck").json()) == 1
    tsv = client.get("/api/deck/export").text
    assert tsv.startswith("町\tまち\ttown\t<b>町</b>の学童保育所")


def test_settings_mask_secrets_and_validate(env):
    client, _, _, settings = env
    r = client.put("/api/settings", json={"backend": "openai", "openai_api_key": "sk-1234567890abcd"}).json()
    assert settings.openai_api_key == "sk-1234567890abcd"
    assert r["settings"]["openai_api_key"].endswith("abcd") and "1234" not in r["settings"]["openai_api_key"]
    client.put("/api/settings", json={"openai_api_key": r["settings"]["openai_api_key"]})  # masked: unchanged
    assert settings.openai_api_key == "sk-1234567890abcd"
    assert client.put("/api/settings", json={"backend": "nope"}).status_code == 400
    assert client.post("/api/backend/test").json()["answer"] == "cat"


@pytest.mark.skipif(not (DB.exists() and KDB.exists()), reason="dictionaries not built")
def test_vietnamese_tutor_gets_hanviet_of_sino_japanese_words(env):
    client, app, backend, _ = env
    client.put("/api/settings", json={"explain_language": "Vietnamese"})
    feed(client, app, {"type": "text", "name": "", "text": "勉強は大丈夫だと思う"})
    line_id = client.get("/api/lines").json()[-1]["id"]
    client.post(f"/api/lines/{line_id}/explain", json={})
    system, prompt, _ = backend.calls[-1]
    assert "own language is Vietnamese" in system and "false friends" in system
    assert "natural Vietnamese" in prompt
    # Sino-Japanese words only: 思う is native, so it gets no Hán-Việt.
    assert "(use these): 勉強 miễn cưỡng; 大丈夫 đại trượng phu\n" in prompt
    client.post(f"/api/lines/{line_id}/word", json={"index": 0})
    assert "a Vietnamese translation" in backend.calls[-1][1] and "勉強 miễn cưỡng" in backend.calls[-1][1]


def test_english_tutor_has_no_vietnamese_extras(env):
    client, app, backend, _ = env
    feed(client, app, {"type": "text", "name": "", "text": "勉強は大丈夫だと思う"})
    line_id = client.get("/api/lines").json()[-1]["id"]
    client.post(f"/api/lines/{line_id}/explain", json={})
    system, prompt, _ = backend.calls[-1]
    assert "own language is English" in system and "Hán-Việt" not in system + prompt
    assert "natural English" in prompt


def test_page_and_scripts_are_revalidated(env):
    client, _, _, _ = env
    assert client.get("/").headers["cache-control"] == "no-cache"
    first = client.get("/static/app.js")
    assert first.headers["cache-control"] == "no-cache"
    again = client.get("/static/app.js", headers={"If-None-Match": first.headers["etag"]})
    assert again.status_code == 304


def test_page_credits_the_dictionary_files(env):
    # The EDRDG licence requires the acknowledgement on every screen that shows the data.
    client, _, _, _ = env
    page = client.get("/").text
    assert "Electronic Dictionary Research and Development Group" in page
    assert "https://www.edrdg.org/edrdg/licence.html" in page


def test_game_profile_selects_the_tutor_context(env):
    client, app, backend, _ = env
    ids = [p["id"] for p in client.get("/api/state").json()["profiles"]]
    assert "anemoi" in ids and "relief" in ids
    client.put("/api/settings", json={"game_profile": "relief"})
    feed(client, app, {"type": "text", "name": "日向子", "text": "おはよう"})
    line_id = client.get("/api/lines").json()[-1]["id"]
    client.post(f"/api/lines/{line_id}/explain", json={})
    system = backend.calls[-1][0]
    assert '"Re:LieF' in system and "箒木 日向子 (ははきぎ ひなこ" in system


def test_feed_reconnects_and_reports_status():
    events, statuses = [], []

    async def main():
        async def serve(reader, writer):
            writer.write(b'{"type":"hello","module":"X"}\nnot json\n{"type":"text","text":"A"}\n')
            await writer.drain()
            writer.close()

        server = await asyncio.start_server(serve, "127.0.0.1", 0)
        port = server.sockets[0].getsockname()[1]

        async def on_event(e):
            events.append(e)

        async def on_status(ok, msg):
            statuses.append(ok)

        task = asyncio.create_task(run_feed(lambda: ("127.0.0.1", port), on_event, on_status, retry_s=0.05))
        while len(events) < 4:
            await asyncio.sleep(0.01)
        task.cancel()
        server.close()

    asyncio.run(main())
    assert [e["type"] for e in events[:2]] == ["hello", "text"]
    assert statuses[:2] == [True, False]  # disconnect after each session, then reconnect


@pytest.mark.skipif(not (DB.exists() and KDB.exists()), reason="dictionaries not built")
def test_dictionary_api_includes_hanviet(env):
    client, _, _, _ = env
    entries = client.get("/api/dict", params={"lemma": "危険", "reading": "きけん"}).json()
    assert entries[0]["hanviet"]["text"] == "nguy hiểm"
    assert client.get("/api/settings").json()["show_hanviet"] is True


@pytest.mark.skipif(not DB.exists(), reason="dictionary not built")
def test_dictionary_search_api(env):
    client, *_ = env
    r = client.get("/api/dict/search", params={"q": "食べた"}).json()
    assert r["query"] == "食べた"
    assert r["groups"][0]["kind"] == "deinflected"
    assert r["groups"][0]["entries"][0]["kana"][0] == "たべる"
    assert "id=\"tab-dict\"" in client.get("/").text


def test_words_count_what_the_game_shows(env, tmp_path):
    client, app, _, settings = env
    Store(tmp_path / "v.db").add_line("text", "", "猫だ")  # from before the word counter: counted on request
    settings.game_profile = "relief"
    feed(client, app, {"type": "text", "name": "", "text": "猫が鳴いた"})
    feed(client, app, {"type": "text", "name": "", "text": "犬がいる"})
    feed(client, app, {"type": "text", "name": "", "text": "猫が鳴いた"})  # shown again: counted once
    feed(client, app, {"type": "choice", "index": 0, "text": "猫を見る"})
    feed(client, app, {"type": "text", "name": "", "text": "鳥"})
    feed(client, app, {"type": "text", "name": "", "text": "鳥が飛ぶ", "update": True})  # counted again

    r = client.get("/api/words").json()  # the game being played
    assert r["game"] == "relief"
    assert [(g["id"], g["title"], g["lines"]) for g in r["games"]] == [
        ("relief", "Re:LieF ~Shin'ainaru Anata e~", 4), ("", "Earlier lines (no game recorded)", 1)]
    counts = {w["lemma"]: w["count"] for w in r["words"]}
    assert counts == {"猫": 2, "鳴く": 1, "犬": 1, "居る": 1, "見る": 1, "鳥": 1, "飛ぶ": 1}
    cat = r["words"][0]
    assert (cat["word"], cat["rank"], cat["example"]["text"]) == ("猫", 1, "猫が鳴いた")
    assert next(w for w in r["words"] if w["lemma"] == "居る")["word"] == "いる"  # as the game writes it
    assert r["stats"]["words"] == 8 and r["total"] == 7
    if DB.exists():
        assert cat["meaning"].startswith("cat")

    assert {w["lemma"]: w["count"] for w in client.get("/api/words", params={"game": "*"}).json()["words"]}["猫"] == 3
    assert [w["lemma"] for w in client.get("/api/words", params={"game": ""}).json()["words"]] == ["猫"]
    assert client.get("/api/words", params={"game": "gone"}).json()["game"] == "relief"

    client.post("/api/known", json={"lemmas": ["猫"], "known": True})
    r = client.get("/api/words", params={"hide_known": True, "limit": 2}).json()
    assert "猫" not in [w["lemma"] for w in r["words"]] and len(r["words"]) == 2 and r["total"] == 6
    assert r["stats"]["known_words"] == 2

    settings.game_profile = "custom"
    settings.game_title = "My game"
    feed(client, app, {"type": "text", "name": "", "text": "犬だ"})
    r = client.get("/api/words").json()
    assert r["game"] == "custom:My game" and r["games"][0]["title"] == "My game"
    assert [w["lemma"] for w in r["words"]] == ["犬"]
    assert 'id="tab-words"' in client.get("/").text


def test_phrases_page(env):
    client, app, backend, settings = env
    feed(client, app, {"type": "text", "seq": 1, "name": "", "text": "少女が傘をさして歩く。",
                       "official": {"lang": "en", "text": "A girl walks with an umbrella."}})
    feed(client, app, {"type": "text", "seq": 2, "name": "", "text": "傘をさしてしまった。"})
    feed(client, app, {"type": "text", "seq": 3, "name": "", "text": "はい。"})
    feed(client, app, {"type": "text", "seq": 4, "name": "", "text": "傘をさしてしまった。"})  # shown again: counts once
    r = client.get("/api/chunks").json()
    top = r["chunks"][0]
    assert (top["text"], top["count"], top["known"]) == ("傘をさす", 2, False)
    assert r["kind"] == "collocation" and r["game"] == settings.game_id() and r["totals"]["grammar"] == 1
    grammar = client.get("/api/chunks", params={"kind": "grammar"}).json()["chunks"]
    assert grammar[0]["text"].startswith("～てしまう") and grammar[0]["meaning"]
    assert client.get("/api/chunks", params={"kind": "nope"}).status_code == 400
    assert top["reading"] == "かさをさす"
    if DB.exists():
        assert "傘 umbrella" in top["meaning"]

    ref = {"kind": "collocation", "key": top["key"]}
    detail = client.get("/api/chunks/detail", params=ref).json()
    assert [l["surface"] for l in detail["lines"]] == ["傘をさしてしまった", "傘をさして"] and detail["lesson"] is None
    lesson = client.post("/api/chunks/explain", json=ref).json()
    assert lesson["real_life"] == ["yes"] and lesson["_cached"] is False
    system, prompt, _ = backend.calls[-1]
    assert "「傘をさす」" in prompt
    assert "少女" not in prompt and settings.game()[0] not in system  # the phrase, not the game's lines
    assert client.get("/api/chunks/detail", params=ref).json()["lesson"]["meaning"] == "to put up an umbrella"
    calls = len(backend.calls)
    assert client.post("/api/chunks/explain", json=ref).json()["_cached"] is True and len(backend.calls) == calls

    r = client.post("/api/chunks/practice", json={**ref, "sentence": "雨の日は傘をさします。"}).json()
    assert r["verdict"] == "natural" and "雨の日は傘をさします。" in backend.calls[-1][1]
    assert client.post("/api/chunks/practice", json={**ref, "sentence": " "}).status_code == 400
    assert client.post("/api/chunks/explain", json={"kind": "phrase", "key": "ない"}).status_code == 404

    q = {**ref, "question": "Can I say it to my boss?"}
    assert client.post("/api/chunks/ask", json=q).json()["answer"].startswith("Because")
    prompt = backend.calls[-1][1]
    assert "to put up an umbrella" in prompt and "Conversation so far" not in prompt  # knows the lesson
    assert "(official: A girl walks with an umbrella.)" in prompt  # and the lines, to be asked about
    client.post("/api/chunks/ask", json={**ref, "question": "And to a friend?"})
    assert "Learner: Can I say it to my boss?" in backend.calls[-1][1]
    assert [m["role"] for m in client.get("/api/chunks/detail", params=ref).json()["chat"]] == ["user", "assistant"] * 2
    assert client.post("/api/chunks/ask", json={**ref, "question": " "}).status_code == 400
    client.delete("/api/chunks/chat", params=ref)
    assert client.get("/api/chunks/detail", params=ref).json()["chat"] == []

    client.post("/api/chunks/known", json=ref)
    assert client.get("/api/chunks").json()["chunks"][0]["known"] is True
    hidden = client.get("/api/chunks", params={"hide_known": True}).json()
    assert top["key"] not in [c["key"] for c in hidden["chunks"]]
    client.post("/api/chunks/known", json={**ref, "known": False})
    assert client.get("/api/chunks").json()["chunks"][0]["known"] is False


def test_export_and_import(env, tmp_path):
    client, app, _, settings = env
    settings.openai_api_key = "sk-secret-key"
    feed(client, app, {"type": "text", "seq": 1, "name": "六花", "text": "おはようございます"})
    r = client.get("/api/data/export")
    assert r.status_code == 200 and "vnlearn-" in r.headers["content-disposition"]
    exported = r.content
    assert exported.startswith(b"SQLite format 3") and b"sk-secret-key" not in exported

    feed(client, app, {"type": "text", "seq": 2, "name": "", "text": "二つ目"})
    sqlite = {"Content-Type": "application/vnd.sqlite3"}
    assert client.post("/api/data/import", content=exported).status_code == 415
    assert client.post("/api/data/import", content=b"nonsense", headers=sqlite).status_code == 400
    assert len(client.get("/api/lines").json()) == 2 and not (tmp_path / "backups").exists()

    r = client.post("/api/data/import", content=exported, headers=sqlite).json()
    assert r["lines"] == 1
    assert [l["text"] for l in client.get("/api/lines").json()] == ["おはようございます"]
    # An update of the line on screen then isn't taken for one of an imported line.
    feed(client, app, {"type": "text", "seq": 3, "name": "", "text": "二つ目、続き", "update": True})
    assert [l["text"] for l in client.get("/api/lines").json()] == ["おはようございます", "二つ目、続き"]
    # The backup brings the earlier data back.
    backup = Path(r["backup"])
    assert backup.parent == tmp_path / "backups"
    assert client.post("/api/data/import", content=backup.read_bytes(), headers=sqlite).json()["lines"] == 2
