"""What the AI tutor is asked, and how its answers are cached.

Schemas are written in the strict subset every backend accepts: every object
lists all its properties as required and forbids extra ones.
"""
from __future__ import annotations

import asyncio
import json
from typing import Awaitable, Callable

from .llm import Backend, LLMError, LLMResult
from .nlp import has_kanji, kata_to_hira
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
    "examples": {"type": "array", "items": _obj({"japanese": S, "reading": S, "translation": S})},
    "related": {"type": "array", "items": _obj({"word": S, "reading": S, "meaning": S})},
})


# Lists of points, not text: some models write a text field as one long paragraph.
POINTS = {"type": "array", "items": S}

CHUNK_SCHEMA = _obj({
    "meaning": S,
    "usage": POINTS,
    "real_life": POINTS,
    "variations": {"type": "array", "items": _obj({"japanese": S, "reading": S, "translation": S})},
    "examples": {"type": "array", "items": _obj({"situation": S, "japanese": S, "reading": S, "translation": S})},
    "mistakes": POINTS,
    "related": {"type": "array", "items": _obj({"japanese": S, "reading": S, "meaning": S})},
})

PRACTICE_SCHEMA = _obj({
    "verdict": {"type": "string", "enum": ["natural", "understandable", "wrong"]},
    "corrected": S,
    "reading": S,
    "translation": S,
    "feedback": S,
})


def is_vietnamese(language: str) -> bool:
    return language.strip().lower() in ("vietnamese", "tiếng việt", "tieng viet", "vi")


# Sino-Japanese words share their roots with Sino-Vietnamese ones, which is the
# best memory aid a Vietnamese learner has.
VIETNAMESE_GUIDE = """

For a Vietnamese learner:
- Give the Hán-Việt reading (âm Hán Việt) of Sino-Japanese words (kango) and of kanji you discuss, and name the \
Vietnamese word with the same root when there is one: 注意 chú ý, 計画 kế hoạch.
- Warn about false friends, where the Vietnamese word means something else: 勉強 (miễn cưỡng) means "học", \
大丈夫 (đại trượng phu) means "không sao".
- Native Japanese words (kun'yomi, words written in kana) have no Hán-Việt link; do not invent one.
- Use the grammar terms Vietnamese learners of Japanese know: trợ từ, thể ます, thể て, thể ない, kính ngữ."""


def system_prompt(settings) -> str:
    title, notes = settings.game()
    language = settings.explain_language
    return f"""You are a patient, precise Japanese tutor. The learner's own language is {language}; they are at about \
{settings.learner_level} and are reading the visual novel "{title}" while playing it. Write every explanation in {language}.

Game context:
{notes}

How to teach:
- Base everything on the lines you are given; do not invent plot details.
- Quote the Japanese you discuss and give readings in hiragana.
- Explain why a form is used here, not only what it means: who is speaking to whom, politeness, omitted subjects, sentence-final particles, contractions and casual speech.
- Give a JLPT level (N5-N1) only when you are confident; otherwise leave it empty.
- Text written as base《reading》 is furigana from the game itself. When that reading differs from the usual one, point out what the author is doing.
- Some games ship an official English translation, given after a line as (official: ...). It tells you what the line means in the story; it is a localization, so it may rephrase, add or drop things. Keep your own translation faithful to the Japanese, and say in the nuance where the official one departs from it and why.
- Be compact: the learner reads this between lines of the game.{VIETNAMESE_GUIDE if is_vietnamese(language) else ""}"""


def teacher_prompt(settings) -> str:
    """The system prompt for teaching a phrase for its own sake. It knows nothing of
    the game: explaining the game's lines is what system_prompt is for."""
    language = settings.explain_language
    return f"""You are a patient, precise Japanese teacher. The learner's own language is {language}; they are at about \
{settings.learner_level}. Write every explanation in {language}.

How to teach:
- Teach the phrase you are asked about as a textbook or a good class would: what it means, how to build it, when to use it.
- Stay on that phrase. Do not go off into the grammar of the example sentences or into other phrases.
- Use words and grammar at the learner's level around it. Give readings in hiragana in parentheses, only for words they may not be able to read.
- Be compact: say each thing once.{VIETNAMESE_GUIDE if is_vietnamese(language) else ""}"""


def hanviet_words(analyzer, text: str) -> list[tuple[str, str]]:
    """(word, Hán-Việt) for the Sino-Japanese words of a line: those whose every
    kanji is read by its on'yomi. vnlearn picks among a kanji's readings by sound
    correspondences (音楽 âm nhạc, 快楽 khoái lạc), which models often get wrong."""
    if analyzer is None or analyzer.hanviet is None:
        return []
    out: list[tuple[str, str]] = []
    for w in analyzer.analyze(text)["words"]:
        lemma = w["lemma"]
        if not w["content"] or not has_kanji(lemma) or any(lemma == seen for seen, _ in out):
            continue
        hv = analyzer.hanviet.word(lemma, kata_to_hira(w["lemma_reading"]))
        if hv and all(c["on"] and c["vi"] for c in hv["chars"]):
            out.append((lemma, hv["text"]))
    return out


def _hanviet_block(pairs: list[tuple[str, str]]) -> str:
    if not pairs:
        return ""
    return ("\n\nHán-Việt readings of the Sino-Japanese words in the current line, computed from KANJIDIC2 "
            "(use these): " + "; ".join(f"{w} {v}" for w, v in pairs))


def _speaker(line: dict) -> str:
    if line["kind"] == "choice":
        return "(menu choice)"
    if line["name"]:
        return f"【{line['name']}】"
    return f"(narration by {line['narrator']})" if line.get("narrator") else "(narration)"


def _official(line: dict) -> str:
    return f" (official: {line['official']})" if line.get("official") else ""


def _context_block(context: list[dict]) -> str:
    if not context:
        return "(this is the first line seen)"
    return "\n".join(f"{_speaker(l)} {l['text']}{_official(l)}" for l in context)


def line_prompt(line: dict, context: list[dict], language: str = "English",
                hanviet: list[tuple[str, str]] | None = None) -> str:
    return f"""Previous lines, oldest first:
{_context_block(context)}

Explain this line:
{_speaker(line)} {line['text']}{_official(line)}{_hanviet_block(hanviet or [])}

Fields:
- translation: natural {language}.
- literal: a close rendering that mirrors the Japanese structure.
- breakdown: the line in order, split into meaningful chunks (a word with its particles or endings), each with its reading and its meaning or function here.
- grammar: the constructions worth studying in this line: pattern, meaning, how it works here, the exact part of the line (in_line), JLPT level or "".
- vocabulary: notable words in dictionary form with reading, meaning and a short usage note (or ""). Skip very basic words unless used unusually.
- nuance: tone, register, speech style, implications or cultural notes; "" if nothing stands out."""


def word_prompt(word: dict, line: dict, context: list[dict], language: str = "English",
                hanviet: list[tuple[str, str]] | None = None) -> str:
    chain = f"; endings: {', '.join(word['conj'])}" if word.get("conj") else ""
    return f"""Previous lines, oldest first:
{_context_block(context)}

Current line:
{_speaker(line)} {line['text']}{_official(line)}{_hanviet_block(hanviet or [])}

Explain the word 「{word['surface']}」 as used in the current line (dictionary form {word.get('lemma') or word['surface']}, \
reading {word.get('reading', '')}, part of speech {word.get('pos', '')}{chain}).

Fields:
- meaning_here: what it means in this line.
- explanation: how it is built and used (conjugation, nuance, register, common confusions).
- examples: 2-3 short, natural example sentences using it, with readings and a {language} translation.
- related: up to 4 related words worth knowing (synonyms, antonyms, set phrases)."""


CHUNK_KINDS = {"collocation": "collocation (words that go together)", "phrase": "set phrase", "grammar": "grammar pattern"}


def _chunk_block(kind: str, text: str, lines: list[dict]) -> str:
    seen = "\n".join(f"{_speaker(l)} {l['text']}{_official(l)}" for l in lines)
    return f"The learner is studying a {CHUNK_KINDS[kind]}: 「{text}」\n\nLines of the game it came up in:\n{seen}"


def chunk_prompt(kind: str, text: str, language: str = "English") -> str:
    return f"""Teach this {CHUNK_KINDS[kind]}: 「{text}」

Teach it as one chunk, so that the learner can use it in real conversations.

usage, real_life and mistakes are lists of points. Each point makes one point in one or two short sentences, in {language}, with the key Japanese in **bold**, and no bullet or number of its own.

Fields:
- meaning: what the whole chunk means, in {language}, in a few words.
- usage: 2-5 points. First its pattern as a formula, such as **[noun] + を + 守る**; then how it is built and used: which particles and forms it takes, what kinds of words fit in it, and why these words and not a literal translation from {language}.
- real_life: 2-4 points: whether people really say this today, to whom, and in speech or writing. If it is rough, old-fashioned, literary or typical of fiction, say so and give what to say instead.
- variations: 3-4 useful variations: a part swapped for other common words, or another common form (past, negative, polite).
- examples: 3 short sentences for everyday life (work, friends, shops, messages), natural at the learner's level, each with its situation in {language}, its reading in hiragana and a {language} translation.
- mistakes: up to 3 points: what learners get wrong with it, such as a wrong particle or verb, with the wrong and the right form; empty if nothing stands out.
- related: up to 4 similar or opposite chunks worth knowing."""


def practice_prompt(kind: str, text: str, sentence: str, language: str = "English") -> str:
    return f"""The learner is studying a {CHUNK_KINDS[kind]}: 「{text}」

They wrote their own sentence with it:
{sentence}

Check it as a friendly teacher. Judge only the Japanese, and do not correct what is already fine.

Fields:
- verdict: "natural" if a native speaker could say it as it is, "understandable" if the meaning is clear but something is off, "wrong" if it has an error that confuses, or doesn't use the chunk.
- corrected: the sentence with as few changes as needed; the same sentence if it is natural.
- reading: the corrected sentence in hiragana.
- translation: what the corrected sentence means, in {language}.
- feedback: in {language}, 1-3 sentences: what is good, what was changed and why, and a more natural way to put it if there is one."""


def _conversation(history: list[dict], about: str) -> str:
    if not history:
        return ""
    convo = "\n\n".join(f"{'Learner' if m['role'] == 'user' else 'Tutor'}: {m['content']}" for m in history)
    return f"Conversation so far about {about}:\n{convo}\n\n"


def ask_chunk_prompt(kind: str, text: str, lines: list[dict], lesson: dict | None, history: list[dict],
                     question: str) -> str:
    taught = f"The lesson you gave them:\n{json.dumps(lesson, ensure_ascii=False)}\n\n" if lesson else ""
    return f"""{_chunk_block(kind, text, lines)}

{taught}{_conversation(history, 'it')}Learner: {question}

Answer the learner's question, with natural everyday examples where they help. Use short paragraphs or lists; plain text or simple Markdown."""


def ask_prompt(line: dict, context: list[dict], history: list[dict], question: str,
               hanviet: list[tuple[str, str]] | None = None) -> str:
    return f"""Previous lines, oldest first:
{_context_block(context)}

Current line:
{_speaker(line)} {line['text']}{_official(line)}{_hanviet_block(hanviet or [])}

{_conversation(history, 'this line')}Learner: {question}

Answer the learner's question about the current line. Use short paragraphs or lists; plain text or simple Markdown."""


class Tutor:
    def __init__(self, store: Store, settings, backend_factory: Callable[[], Backend], analyzer=None):
        self.store = store
        self.settings = settings
        self.backend_factory = backend_factory
        self.analyzer = analyzer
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
        return [self._narrated(l) for l in self.store.context_before(line["id"], self.settings.context_lines)]

    def _narrated(self, line: dict) -> dict:
        return {**line, "narrator": self.settings.narrator(line)}

    def _hanviet(self, line: dict) -> list[tuple[str, str]]:
        return hanviet_words(self.analyzer, line["text"]) if is_vietnamese(self.settings.explain_language) else []

    def line_key(self, line: dict) -> str:
        s = self.settings
        return text_key("line", line["name"], line["text"], s.learner_level, s.explain_language)

    async def explain_line(self, line: dict, force: bool = False) -> dict:
        backend = self.backend_factory()
        prompt = line_prompt(self._narrated(line), self._context(line), self.settings.explain_language, self._hanviet(line))
        return await self._cached(
            self.line_key(line), "line",
            lambda: backend.complete(system_prompt(self.settings), prompt, LINE_SCHEMA), force)

    async def explain_word(self, line: dict, word: dict, force: bool = False) -> dict:
        backend = self.backend_factory()
        s = self.settings
        key = text_key("word", word["surface"], line["text"], s.learner_level, s.explain_language)
        prompt = word_prompt(word, self._narrated(line), self._context(line), s.explain_language, self._hanviet(line))
        return await self._cached(key, "word", lambda: backend.complete(system_prompt(s), prompt, WORD_SCHEMA),
                                  force)

    def chunk_key(self, kind: str, key: str) -> str:
        s = self.settings
        return text_key("chunk", kind, key, s.learner_level, s.explain_language)

    async def explain_chunk(self, kind: str, key: str, text: str, force: bool = False) -> dict:
        """How to use a chunk (chunks.py), whatever the game does with it."""
        backend = self.backend_factory()
        prompt = chunk_prompt(kind, text, self.settings.explain_language)
        return await self._cached(self.chunk_key(kind, key), "chunk",
                                  lambda: backend.complete(teacher_prompt(self.settings), prompt, CHUNK_SCHEMA), force)

    async def check_sentence(self, kind: str, text: str, sentence: str) -> dict:
        """Corrects a sentence the learner wrote with a chunk."""
        backend = self.backend_factory()
        prompt = practice_prompt(kind, text, sentence, self.settings.explain_language)
        async with self._slots:
            res = await backend.complete(teacher_prompt(self.settings), prompt, PRACTICE_SCHEMA)
        if not isinstance(res.value, dict):
            raise LLMError("the model did not return the expected fields")
        return {**res.value, "_info": res.info}

    async def ask_chunk(self, kind: str, key: str, text: str, lines: list[dict], question: str) -> dict:
        """Answers a question about a chunk, knowing its lesson and the conversation so far."""
        backend = self.backend_factory()
        lesson = self.store.explanation(self.chunk_key(kind, key))
        prompt = ask_chunk_prompt(kind, text, [self._narrated(l) for l in lines], lesson and lesson["result"],
                                  self.store.chunk_chat(kind, key), question)
        async with self._slots:
            res = await backend.complete(system_prompt(self.settings), prompt, None)
        answer = str(res.value)
        self.store.add_chunk_chat(kind, key, "user", question)
        self.store.add_chunk_chat(kind, key, "assistant", answer, res.info)
        return {"answer": answer, "_info": res.info}

    async def ask(self, line: dict, question: str) -> dict:
        backend = self.backend_factory()
        history = self.store.chat(line["id"])
        prompt = ask_prompt(self._narrated(line), self._context(line), history, question, self._hanviet(line))
        async with self._slots:
            res = await backend.complete(system_prompt(self.settings), prompt, None)
        answer = str(res.value)
        self.store.add_chat(line["id"], "user", question)
        self.store.add_chat(line["id"], "assistant", answer, res.info)
        return {"answer": answer, "_info": res.info}
