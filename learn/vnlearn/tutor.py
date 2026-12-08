"""What the AI tutor is asked, and how its answers are cached.

Schemas are written in the strict subset every backend accepts: every object
lists all its properties as required and forbids extra ones.
"""
from __future__ import annotations

import asyncio
from typing import Awaitable, Callable

from .llm import Backend, LLMError, LLMResult
from .store import Store, text_key


def _obj(props: dict) -> dict:
    return {"type": "object", "additionalProperties": False, "required": list(props), "properties": props}


S = {"type": "string"}

LINE_SCHEMA = _obj({
    "translation": S,
    "literal": S,
    "breakdown": {"type": "array", "items": _obj({"japanese": S, "reading": S, "meaning": S})},
    "grammar": {"type": "array", "items": _obj({"pattern": S, "meaning": S, "explanation": S, "in_line": S, "jlpt": S})},
    "vocabulary": {"type": "array", "items": _obj({"word": S, "reading": S, "meaning": S, "note": S})},
    "nuance": S,
})

WORD_SCHEMA = _obj({
    "meaning_here": S,
    "explanation": S,
    "examples": {"type": "array", "items": _obj({"japanese": S, "reading": S, "english": S})},
    "related": {"type": "array", "items": _obj({"word": S, "reading": S, "meaning": S})},
})


def system_prompt(settings) -> str:
    title, notes = settings.game()
    return f"""You are a patient, precise Japanese tutor. The learner speaks English, is at about {settings.learner_level}, \
and is reading the visual novel "{title}" while playing it. Write every explanation in {settings.explain_language}.

Game context:
{notes}

How to teach:
- Base everything on the lines you are given; do not invent plot details.
- Quote the Japanese you discuss and give readings in hiragana.
- Explain why a form is used here, not only what it means: who is speaking to whom, politeness, omitted subjects, sentence-final particles, contractions and casual speech.
- Give a JLPT level (N5-N1) only when you are confident; otherwise leave it empty.
- Text written as base《reading》 is furigana from the game itself. When that reading differs from the usual one, point out what the author is doing.
- Be compact: the learner reads this between lines of the game."""


def _speaker(line: dict) -> str:
    if line["kind"] == "choice":
        return "(menu choice)"
    return f"【{line['name']}】" if line["name"] else "(narration)"


def _context_block(context: list[dict]) -> str:
    if not context:
        return "(this is the first line seen)"
    return "\n".join(f"{_speaker(l)} {l['text']}" for l in context)


def line_prompt(line: dict, context: list[dict]) -> str:
    return f"""Previous lines, oldest first:
{_context_block(context)}

Explain this line:
{_speaker(line)} {line['text']}

Fields:
- translation: natural English.
- literal: a close rendering that mirrors the Japanese structure.
- breakdown: the line in order, split into meaningful chunks (a word with its particles or endings), each with its reading and its meaning or function here.
- grammar: the constructions worth studying in this line: pattern, meaning, how it works here, the exact part of the line (in_line), JLPT level or "".
- vocabulary: notable words in dictionary form with reading, meaning and a short usage note (or ""). Skip very basic words unless used unusually.
- nuance: tone, register, speech style, implications or cultural notes; "" if nothing stands out."""


def word_prompt(word: dict, line: dict, context: list[dict]) -> str:
    chain = f"; endings: {', '.join(word['conj'])}" if word.get("conj") else ""
    return f"""Previous lines, oldest first:
{_context_block(context)}

Current line:
{_speaker(line)} {line['text']}

Explain the word 「{word['surface']}」 as used in the current line (dictionary form {word.get('lemma') or word['surface']}, \
reading {word.get('reading', '')}, part of speech {word.get('pos', '')}{chain}).

Fields:
- meaning_here: what it means in this line.
- explanation: how it is built and used (conjugation, nuance, register, common confusions).
- examples: 2-3 short, natural example sentences using it, with readings and English.
- related: up to 4 related words worth knowing (synonyms, antonyms, set phrases)."""


def ask_prompt(line: dict, context: list[dict], history: list[dict], question: str) -> str:
    convo = "\n\n".join(f"{'Learner' if m['role'] == 'user' else 'Tutor'}: {m['content']}" for m in history)
    return f"""Previous lines, oldest first:
{_context_block(context)}

Current line:
{_speaker(line)} {line['text']}

{('Conversation so far about this line:' + chr(10) + convo + chr(10) + chr(10)) if convo else ''}Learner: {question}

Answer the learner's question about the current line. Use short paragraphs or lists; plain text or simple Markdown."""


class Tutor:
    def __init__(self, store: Store, settings, backend_factory: Callable[[], Backend]):
        self.store = store
        self.settings = settings
        self.backend_factory = backend_factory
        self._inflight: dict[str, asyncio.Future] = {}
        self._slots = asyncio.Semaphore(2)  # CLI backends are heavy processes

    async def _cached(self, key: str, kind: str, run: Callable[[], Awaitable[LLMResult]], force: bool) -> dict:
        if not force:
            hit = self.store.explanation(key)
            if hit:
                return {**hit["result"], "_info": hit["backend"], "_cached": True}
        if key in self._inflight:
            return await asyncio.shield(self._inflight[key])
        fut: asyncio.Future = asyncio.get_running_loop().create_future()
        self._inflight[key] = fut
        try:
            async with self._slots:
                res = await run()
            if not isinstance(res.value, dict):
                raise LLMError("the model did not return the expected fields")
            self.store.save_explanation(key, kind, res.info, res.value)
            out = {**res.value, "_info": res.info, "_cached": False}
            fut.set_result(out)
            return out
        except Exception as e:
            fut.set_exception(e)
            fut.exception()  # mark retrieved; callers get it via the raise below
            raise
        finally:
            del self._inflight[key]

    def _context(self, line: dict) -> list[dict]:
        return self.store.context_before(line["id"], self.settings.context_lines)

    def line_key(self, line: dict) -> str:
        s = self.settings
        return text_key("line", line["name"], line["text"], s.learner_level, s.explain_language)

    async def explain_line(self, line: dict, force: bool = False) -> dict:
        backend = self.backend_factory()
        prompt = line_prompt(line, self._context(line))
        return await self._cached(
            self.line_key(line), "line",
            lambda: backend.complete(system_prompt(self.settings), prompt, LINE_SCHEMA), force)

    async def explain_word(self, line: dict, word: dict, force: bool = False) -> dict:
        backend = self.backend_factory()
        s = self.settings
        key = text_key("word", word["surface"], line["text"], s.learner_level, s.explain_language)
        prompt = word_prompt(word, line, self._context(line))
        return await self._cached(key, "word", lambda: backend.complete(system_prompt(s), prompt, WORD_SCHEMA),
                                  force)

    async def ask(self, line: dict, question: str) -> dict:
        backend = self.backend_factory()
        history = self.store.chat(line["id"])
        prompt = ask_prompt(line, self._context(line), history, question)
        async with self._slots:
            res = await backend.complete(system_prompt(self.settings), prompt, None)
        answer = str(res.value)
        self.store.add_chat(line["id"], "user", question)
        self.store.add_chat(line["id"], "assistant", answer, res.info)
        return {"answer": answer, "_info": res.info}
