"""HTTP API + live event stream for the study UI."""
from __future__ import annotations

import asyncio
import contextlib
import json
from pathlib import Path
from typing import Callable

from fastapi import Body, FastAPI, HTTPException
from fastapi.responses import FileResponse, PlainTextResponse, StreamingResponse
from fastapi.staticfiles import StaticFiles

from . import config
from .dictionary import Dictionary
from .feed import run_feed
from .hanviet import HanViet
from .llm import Backend, LLMError, make_backend
from .nlp import Analyzer
from .store import Store
from .tutor import Tutor

STATIC = Path(__file__).resolve().parent / "static"
# Without it, browsers reuse a script for hours by their own heuristics, so an
# updated vnlearn would run against a stale app.js. Revalidating costs a 304.
NO_CACHE = {"Cache-Control": "no-cache"}


class RevalidatedStaticFiles(StaticFiles):
    def file_response(self, *args, **kwargs):
        response = super().file_response(*args, **kwargs)
        response.headers.update(NO_CACHE)
        return response


class Broker:
    """Fan-out of events to every open browser tab (server-sent events)."""

    def __init__(self) -> None:
        self.queues: set[asyncio.Queue] = set()

    async def publish(self, event: dict) -> None:
        for q in list(self.queues):
            if q.qsize() < 500:
                q.put_nowait(event)

    async def stream(self, first: list[dict]):
        q: asyncio.Queue = asyncio.Queue()
        self.queues.add(q)
        try:
            for e in first:
                yield f"data: {json.dumps(e, ensure_ascii=False)}\n\n"
            while True:
                try:
                    e = await asyncio.wait_for(q.get(), timeout=15)
                    yield f"data: {json.dumps(e, ensure_ascii=False)}\n\n"
                except asyncio.TimeoutError:
                    yield ": ping\n\n"
        finally:
            self.queues.discard(q)


def create_app(settings: config.Settings | None = None, store: Store | None = None,
               analyzer: Analyzer | None = None, backend_factory: Callable[[], Backend] | None = None,
               start_feed: bool = True) -> FastAPI:
    settings = settings or config.load_settings()
    store = store or Store(config.DATA_DIR / "vnlearn.db")
    if analyzer is None:
        db, kanji_db = config.DATA_DIR / "jmdict.db", config.DATA_DIR / "kanji.db"
        analyzer = Analyzer(Dictionary(db) if db.exists() else None,
                            HanViet(kanji_db) if kanji_db.exists() else None)
    sandbox = config.DATA_DIR / "llm-sandbox"
    backend_factory = backend_factory or (lambda: make_backend(settings, sandbox))
    tutor = Tutor(store, settings, backend_factory, analyzer)
    broker = Broker()
    hook = {"connected": False, "message": "waiting for the game"}
    state = {"last_text_id": None, "feed": None}
    background: set[asyncio.Task] = set()

    # --- helpers --------------------------------------------------------------
    def payload(line: dict, known: set[str] | None = None) -> dict:
        known = store.known() if known is None else known
        analysis = analyzer.analyze(line["text"])
        for w in analysis["words"]:
            w["known"] = w["lemma"] in known
        has_expl = store.explanation(tutor.line_key(line)) is not None
        return {**line, **analysis, "explained": has_expl}

    def get_line(line_id: int) -> dict:
        line = store.line(line_id)
        if not line:
            raise HTTPException(404, "no such line")
        return line

    def backend_label() -> str:
        try:
            return backend_factory().label
        except LLMError as e:
            return f"unavailable: {e}"

    async def explain_in_background(line: dict) -> None:
        await broker.publish({"type": "explain", "line_id": line["id"], "status": "pending"})
        try:
            result = await tutor.explain_line(line)
            await broker.publish({"type": "explain", "line_id": line["id"], "status": "done", "result": result})
        except LLMError as e:
            await broker.publish({"type": "explain", "line_id": line["id"], "status": "error", "error": str(e)})

    def spawn(coro) -> None:
        task = asyncio.create_task(coro)
        background.add(task)
        task.add_done_callback(background.discard)

    # --- feed from the game ----------------------------------------------------
    async def on_event(ev: dict) -> None:
        kind = ev.get("type")
        if kind == "hello":
            hook["message"] = f"connected to {ev.get('module', 'the game')}"
            await broker.publish({"type": "hook", **hook})
            return
        if kind not in ("text", "choice"):
            return
        text = str(ev.get("text", "")).strip()
        if not text:
            return
        name = str(ev.get("name", ""))
        seq = int(ev.get("seq", -1))
        # The game's own translation, when it ships one (Aokana, Senren＊Banka).
        official = ev.get("official") if isinstance(ev.get("official"), dict) else {}
        official_text = str(official.get("text", "")).strip()
        official_name = str(official.get("name", ""))
        if kind == "text" and ev.get("update") and state["last_text_id"]:
            line_id = state["last_text_id"]
            store.update_line_text(line_id, text, seq)
        else:
            recent = store.recent_lines(1)
            if recent and recent[0]["kind"] == kind and recent[0]["text"] == text and recent[0]["name"] == name:
                line_id = recent[0]["id"]  # the hook replays the current line on reconnect
            else:
                line_id = store.add_line(kind, name, text, seq, int(ev.get("scene", -1)), int(ev.get("line", -1)),
                                         official_text, official_name)
        if kind == "text":
            state["last_text_id"] = line_id
        line = get_line(line_id)
        await broker.publish({"type": "line", "line": payload(line)})
        if settings.auto_explain and kind == "text":
            spawn(explain_in_background(line))

    async def on_status(connected: bool, message: str) -> None:
        hook.update(connected=connected, message=message)
        await broker.publish({"type": "hook", **hook})

    def start_feed_task() -> None:
        if state["feed"]:
            state["feed"].cancel()
        state["feed"] = asyncio.create_task(
            run_feed(lambda: (settings.hook_host, settings.hook_port), on_event, on_status))

    @contextlib.asynccontextmanager
    async def lifespan(app: FastAPI):
        if start_feed:
            start_feed_task()
        yield
        if state["feed"]:
            state["feed"].cancel()
        for t in list(background):
            t.cancel()

    app = FastAPI(title="vnlearn", lifespan=lifespan)
    app.state.on_event = on_event  # exposed for tests
    app.mount("/static", RevalidatedStaticFiles(directory=STATIC), name="static")

    # --- routes ------------------------------------------------------------------
    @app.get("/")
    async def index():
        return FileResponse(STATIC / "index.html", headers=NO_CACHE)

    @app.get("/api/state")
    async def get_state():
        profiles = sorted(config.game_profiles().values(), key=lambda p: p["title"].lower())
        return {"settings": settings.public(), "hook": hook, "backend": backend_label(),
                "dictionary": analyzer.dict.date if analyzer.dict else None, "profiles": profiles}

    @app.get("/api/events")
    async def events():
        first = [{"type": "hook", **hook}]
        return StreamingResponse(broker.stream(first), media_type="text/event-stream",
                                 headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"})

    @app.get("/api/lines")
    async def lines(limit: int = 60, before: int | None = None):
        known = store.known()
        return [payload(l, known) for l in store.recent_lines(min(limit, 500), before)]

    @app.get("/api/lines/{line_id}")
    async def line_detail(line_id: int):
        line = get_line(line_id)
        cached = store.explanation(tutor.line_key(line))
        explanation = {**cached["result"], "_info": cached["backend"], "_cached": True} if cached else None
        return {**payload(line), "explanation": explanation, "chat": store.chat(line_id)}

    @app.post("/api/lines")
    async def add_line(body: dict = Body(...)):
        """Adds a line by hand (pasted text), as if the game had shown it."""
        await on_event({"type": "text", "text": body.get("text", ""), "name": body.get("name", "")})
        return {"id": state["last_text_id"]}

    @app.post("/api/lines/{line_id}/explain")
    async def explain(line_id: int, body: dict = Body(default={})):
        line = get_line(line_id)
        try:
            result = await tutor.explain_line(line, force=bool(body.get("force")))
        except LLMError as e:
            raise HTTPException(502, str(e))
        await broker.publish({"type": "explain", "line_id": line_id, "status": "done", "result": result})
        return result

    @app.post("/api/lines/{line_id}/word")
    async def explain_word(line_id: int, body: dict = Body(...)):
        line = get_line(line_id)
        words = analyzer.analyze(line["text"])["words"]
        idx = int(body.get("index", -1))
        if not 0 <= idx < len(words):
            raise HTTPException(400, "bad word index")
        try:
            return await tutor.explain_word(line, words[idx], force=bool(body.get("force")))
        except LLMError as e:
            raise HTTPException(502, str(e))

    @app.post("/api/lines/{line_id}/ask")
    async def ask(line_id: int, body: dict = Body(...)):
        question = str(body.get("question", "")).strip()
        if not question:
            raise HTTPException(400, "empty question")
        try:
            return await tutor.ask(get_line(line_id), question)
        except LLMError as e:
            raise HTTPException(502, str(e))

    @app.delete("/api/lines/{line_id}/chat")
    async def clear_chat(line_id: int):
        store.clear_chat(line_id)
        return {"ok": True}

    @app.get("/api/dict")
    async def lookup(lemma: str = "", reading: str = "", surface: str = ""):
        return analyzer.lookup(lemma, reading, surface)

    @app.get("/api/dict/search")
    async def search(q: str = ""):
        """The Dictionary page: Japanese, romaji or English."""
        if not analyzer.dict:
            raise HTTPException(503, "The dictionary isn't built yet: run `python -m vnlearn setup`.")
        return {"query": q, "groups": analyzer.search(q[:100])}

    @app.post("/api/known")
    async def set_known(body: dict = Body(...)):
        lemmas = [str(l) for l in body.get("lemmas", []) if l]
        known = bool(body.get("known", True))
        store.set_known(lemmas, known)
        await broker.publish({"type": "known", "lemmas": lemmas, "known": known})
        return {"ok": True}

    @app.get("/api/deck")
    async def deck():
        return store.deck()

    @app.post("/api/deck")
    async def add_card(body: dict = Body(...)):
        if not body.get("word"):
            raise HTTPException(400, "word is required")
        store.add_card(str(body["word"]), str(body.get("reading", "")), str(body.get("meaning", "")),
                       str(body.get("sentence", "")), str(body.get("translation", "")), str(body.get("note", "")),
                       body.get("line_id"))
        await broker.publish({"type": "deck"})
        return {"ok": True}

    @app.delete("/api/deck/{card_id}")
    async def delete_card(card_id: int):
        store.delete_card(card_id)
        await broker.publish({"type": "deck"})
        return {"ok": True}

    @app.get("/api/deck/export")
    async def export_deck():
        return PlainTextResponse(store.deck_tsv(), media_type="text/tab-separated-values; charset=utf-8",
                                 headers={"Content-Disposition": 'attachment; filename="vnlearn-deck.tsv"'})

    @app.get("/api/settings")
    async def get_settings():
        return settings.public()

    @app.put("/api/settings")
    async def put_settings(body: dict = Body(...)):
        old_addr = (settings.hook_host, settings.hook_port)
        try:
            settings.update(body)
        except ValueError as e:
            raise HTTPException(400, str(e))
        config.save_settings(settings)
        if start_feed and (settings.hook_host, settings.hook_port) != old_addr:
            start_feed_task()
        return {"settings": settings.public(), "backend": backend_label()}

    @app.post("/api/backend/test")
    async def test_backend():
        schema = {"type": "object", "additionalProperties": False, "required": ["meaning"],
                  "properties": {"meaning": {"type": "string"}}}
        try:
            res = await backend_factory().complete(
                "You are a Japanese dictionary. Answer in English.", "What does 猫 mean? One word.", schema)
        except LLMError as e:
            raise HTTPException(502, str(e))
        return {"answer": res.value.get("meaning", "") if isinstance(res.value, dict) else str(res.value),
                "info": res.info}

    return app
