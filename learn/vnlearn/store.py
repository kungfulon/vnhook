"""SQLite persistence: the reading history, AI explanations, chats, the
vocabulary deck, the known-word list and the word and chunk counts."""
from __future__ import annotations

import csv
import hashlib
import io
import json
import sqlite3
import threading
import time
from contextlib import closing
from pathlib import Path

SCHEMA = """
CREATE TABLE IF NOT EXISTS line(
    id INTEGER PRIMARY KEY, seq INTEGER, kind TEXT, name TEXT, text TEXT,
    scene INTEGER, line_no INTEGER, created REAL,
    official TEXT NOT NULL DEFAULT '', official_name TEXT NOT NULL DEFAULT '',
    game TEXT NOT NULL DEFAULT '', words_v INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS explanation(
    key TEXT PRIMARY KEY, kind TEXT, backend TEXT, result TEXT, created REAL);
CREATE TABLE IF NOT EXISTS chat(
    id INTEGER PRIMARY KEY, line_id INTEGER, role TEXT, content TEXT, backend TEXT, created REAL);
CREATE INDEX IF NOT EXISTS chat_line ON chat(line_id);
CREATE TABLE IF NOT EXISTS deck(
    id INTEGER PRIMARY KEY, word TEXT, reading TEXT, meaning TEXT, sentence TEXT,
    translation TEXT, note TEXT, line_id INTEGER, created REAL, UNIQUE(word, sentence));
CREATE TABLE IF NOT EXISTS known(lemma TEXT PRIMARY KEY, created REAL);
CREATE TABLE IF NOT EXISTS line_word(
    line_id INTEGER NOT NULL, lemma TEXT NOT NULL, reading TEXT NOT NULL, pos TEXT NOT NULL, kana INTEGER NOT NULL);
CREATE INDEX IF NOT EXISTS line_word_line ON line_word(line_id);
CREATE TABLE IF NOT EXISTS line_chunk(
    line_id INTEGER NOT NULL, kind TEXT NOT NULL, key TEXT NOT NULL, text TEXT NOT NULL, surface TEXT NOT NULL);
CREATE INDEX IF NOT EXISTS line_chunk_line ON line_chunk(line_id);
CREATE INDEX IF NOT EXISTS line_chunk_key ON line_chunk(kind, key);
CREATE TABLE IF NOT EXISTS chunk_chat(
    id INTEGER PRIMARY KEY, kind TEXT, key TEXT, role TEXT, content TEXT, backend TEXT, created REAL);
CREATE INDEX IF NOT EXISTS chunk_chat_key ON chunk_chat(kind, key);
CREATE TABLE IF NOT EXISTS known_chunk(kind TEXT, key TEXT, created REAL, PRIMARY KEY(kind, key));
"""

# Columns added since the first release, for databases created before them.
# `game` is the game profile a line was read under; `words_v` the version of
# the analysis that counted its words (nlp.COUNT_VERSION), 0 for not yet.
MIGRATIONS = {
    "line": [("official", "TEXT NOT NULL DEFAULT ''"), ("official_name", "TEXT NOT NULL DEFAULT ''"),
             ("game", "TEXT NOT NULL DEFAULT ''"), ("words_v", "INTEGER NOT NULL DEFAULT 0")],
}

# The word counter's view of the text: the counted words of one game's lines,
# or of every game's (:game NULL). A line the game shows again (a replayed
# scene, a menu) counts once per game.
SCRIPT_WORDS = """
WITH script AS (SELECT MIN(id) AS id FROM line WHERE :game IS NULL OR game = :game GROUP BY game, kind, text),
occ AS (SELECT w.* FROM line_word w JOIN script s ON s.id = w.line_id)
"""
# The same for the chunks (chunks.py) of one kind.
SCRIPT_CHUNKS = """
WITH script AS (SELECT MIN(id) AS id FROM line WHERE :game IS NULL OR game = :game GROUP BY game, kind, text),
occ AS (SELECT c.* FROM line_chunk c JOIN script s ON s.id = c.line_id WHERE c.kind = :kind)
"""


TABLES = ("line", "explanation", "chat", "deck", "known", "line_word", "line_chunk", "chunk_chat", "known_chunk")
# What the first release already had: a file without these isn't vnlearn's.
FIRST_TABLES = {"line", "explanation", "chat", "deck", "known"}


def text_key(*parts: str) -> str:
    return hashlib.sha1("\x1f".join(parts).encode("utf-8")).hexdigest()


class Store:
    def __init__(self, path: Path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self._con = sqlite3.connect(path, check_same_thread=False)
        self._con.row_factory = sqlite3.Row
        self._lock = threading.Lock()
        with self._lock:
            self._con.executescript(SCHEMA)
            for table, columns in MIGRATIONS.items():
                have = {r["name"] for r in self._con.execute(f"PRAGMA table_info({table})")}
                for name, decl in columns:
                    if name not in have:
                        self._con.execute(f"ALTER TABLE {table} ADD COLUMN {name} {decl}")
            self._con.commit()

    # --- export and import -----------------------------------------------------
    def export(self, path: Path) -> None:
        """Writes everything to a new database file at `path`, while in use."""
        path.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(path)) as out, self._lock:
            self._con.backup(out)

    def totals(self) -> dict[str, int]:
        return self._all("SELECT (SELECT COUNT(*) FROM line) AS lines, (SELECT COUNT(*) FROM explanation) AS explanations, "
                         "(SELECT COUNT(*) FROM deck) AS cards, (SELECT COUNT(*) FROM known) AS known")[0]

    def replace_with(self, other: Store) -> None:
        """Takes everything from `other` in place of what is here, in one transaction."""
        with other._lock, self._lock:
            other._con.backup(self._con)

    def close(self) -> None:
        with self._lock:
            self._con.close()

    def _exec(self, sql: str, args: tuple = ()) -> sqlite3.Cursor:
        with self._lock:
            cur = self._con.execute(sql, args)
            self._con.commit()
            return cur

    def _all(self, sql: str, args: tuple | dict = ()) -> list[dict]:
        with self._lock:
            return [dict(r) for r in self._con.execute(sql, args).fetchall()]

    # --- lines --------------------------------------------------------------
    def add_line(self, kind: str, name: str, text: str, seq: int = -1, scene: int = -1, line_no: int = -1,
                 official: str = "", official_name: str = "", game: str = "") -> int:
        """`official` is the game's own translation of the line, when it ships one;
        `game` the game profile it is read under (Settings.game_id)."""
        cur = self._exec(
            "INSERT INTO line(seq, kind, name, text, scene, line_no, created, official, official_name, game) "
            "VALUES(?,?,?,?,?,?,?,?,?,?)",
            (seq, kind, name, text, scene, line_no, time.time(), official, official_name, game),
        )
        return int(cur.lastrowid)

    def update_line_text(self, line_id: int, text: str, seq: int) -> None:
        """The words it had are counted again (see lines_to_count)."""
        self._exec("UPDATE line SET text=?, seq=?, words_v=0 WHERE id=?", (text, seq, line_id))

    def lines_by_id(self, ids: set[int] | list[int]) -> dict[int, dict]:
        ids = list(ids)
        if not ids:
            return {}
        rows = self._all(f"SELECT * FROM line WHERE id IN ({','.join('?' * len(ids))})", tuple(ids))
        return {r["id"]: r for r in rows}

    def line(self, line_id: int) -> dict | None:
        rows = self._all("SELECT * FROM line WHERE id=?", (line_id,))
        return rows[0] if rows else None

    def recent_lines(self, limit: int = 100, before_id: int | None = None) -> list[dict]:
        if before_id:
            rows = self._all("SELECT * FROM line WHERE id<? ORDER BY id DESC LIMIT ?", (before_id, limit))
        else:
            rows = self._all("SELECT * FROM line ORDER BY id DESC LIMIT ?", (limit,))
        return rows[::-1]

    def context_before(self, line_id: int, n: int) -> list[dict]:
        if n <= 0:
            return []
        return self._all("SELECT * FROM line WHERE id<? AND kind='text' ORDER BY id DESC LIMIT ?", (line_id, n))[::-1]

    # --- explanations (cache) ------------------------------------------------
    def explanation(self, key: str) -> dict | None:
        rows = self._all("SELECT * FROM explanation WHERE key=?", (key,))
        if not rows:
            return None
        r = rows[0]
        return {"backend": r["backend"], "result": json.loads(r["result"]), "created": r["created"]}

    def save_explanation(self, key: str, kind: str, backend: str, result: dict) -> None:
        self._exec(
            "INSERT OR REPLACE INTO explanation VALUES(?,?,?,?,?)",
            (key, kind, backend, json.dumps(result, ensure_ascii=False), time.time()),
        )

    # --- chat ---------------------------------------------------------------
    def chat(self, line_id: int) -> list[dict]:
        return self._all("SELECT role, content, backend, created FROM chat WHERE line_id=? ORDER BY id", (line_id,))

    def add_chat(self, line_id: int, role: str, content: str, backend: str = "") -> None:
        self._exec(
            "INSERT INTO chat(line_id, role, content, backend, created) VALUES(?,?,?,?,?)",
            (line_id, role, content, backend, time.time()),
        )

    def clear_chat(self, line_id: int) -> None:
        self._exec("DELETE FROM chat WHERE line_id=?", (line_id,))

    # --- deck ---------------------------------------------------------------
    def add_card(self, word: str, reading: str, meaning: str, sentence: str, translation: str = "",
                 note: str = "", line_id: int | None = None) -> int:
        cur = self._exec(
            "INSERT INTO deck(word, reading, meaning, sentence, translation, note, line_id, created) "
            "VALUES(?,?,?,?,?,?,?,?) ON CONFLICT(word, sentence) DO UPDATE SET reading=excluded.reading, "
            "meaning=excluded.meaning, translation=excluded.translation, note=excluded.note",
            (word, reading, meaning, sentence, translation, note, line_id, time.time()),
        )
        return int(cur.lastrowid or 0)

    def deck(self) -> list[dict]:
        return self._all("SELECT * FROM deck ORDER BY id DESC")

    def delete_card(self, card_id: int) -> None:
        self._exec("DELETE FROM deck WHERE id=?", (card_id,))

    def deck_tsv(self) -> str:
        """Anki-importable: word, reading, meaning, sentence (word in bold), translation, note."""
        out = io.StringIO()
        w = csv.writer(out, delimiter="\t", lineterminator="\n")
        for c in reversed(self.deck()):
            sentence = c["sentence"].replace(c["word"], f"<b>{c['word']}</b>", 1)
            w.writerow([c["word"], c["reading"], c["meaning"], sentence, c["translation"], c["note"]])
        return out.getvalue()

    # --- known words --------------------------------------------------------
    def known(self) -> set[str]:
        return {r["lemma"] for r in self._all("SELECT lemma FROM known")}

    def set_known(self, lemmas: list[str], known: bool) -> None:
        with self._lock:
            if known:
                self._con.executemany("INSERT OR IGNORE INTO known VALUES(?,?)", [(l, time.time()) for l in lemmas])
            else:
                self._con.executemany("DELETE FROM known WHERE lemma=?", [(l,) for l in lemmas])
            self._con.commit()

    # --- word counts ----------------------------------------------------------
    def lines_to_count(self, version: int, limit: int = 200) -> list[dict]:
        """Lines whose words aren't counted yet, or were counted by another
        version of the analysis: those from before the word counter, and
        those whose text changed."""
        return self._all("SELECT id, text FROM line WHERE words_v<>? ORDER BY id LIMIT ?", (version, limit))

    def save_words(self, counted: dict[int, list[tuple]], version: int, chunks: dict[int, list] | None = None) -> None:
        """Replaces the counted words of each line id: (lemma, reading, part of
        speech, written in kana), as nlp.counted_words gives them; and its
        chunks, as chunks.find_chunks does."""
        with self._lock:
            for line_id, words in counted.items():
                self._con.execute("DELETE FROM line_word WHERE line_id=?", (line_id,))
                self._con.executemany("INSERT INTO line_word VALUES(?,?,?,?,?)",
                                      [(line_id, lemma, reading, pos, int(kana)) for lemma, reading, pos, kana in words])
                self._con.execute("DELETE FROM line_chunk WHERE line_id=?", (line_id,))
                self._con.executemany("INSERT INTO line_chunk VALUES(?,?,?,?,?)",
                                      [(line_id, c.kind, c.key, c.text, c.surface) for c in (chunks or {}).get(line_id, [])])
                self._con.execute("UPDATE line SET words_v=? WHERE id=?", (version, line_id))
            self._con.commit()

    def word_games(self) -> list[dict]:
        """The games lines were read under, most recently played first:
        {"id", "lines"}, counting a line shown again once."""
        return self._all("SELECT game AS id, COUNT(DISTINCT kind || char(31) || text) AS lines FROM line "
                         "GROUP BY game ORDER BY MAX(id) DESC")

    def word_stats(self, game: str | None = None) -> dict:
        """Totals for one game (None: every game): lines, words (every
        occurrence), distinct_words, and how many of each are known. A word is
        a lemma with its reading and part of speech (the adverb そう is not
        the そう of 美味しそう); known words are known by lemma."""
        return self._all(SCRIPT_WORDS + """,
            freq AS (SELECT lemma, COUNT(*) AS count FROM occ GROUP BY lemma, reading, pos),
            marked AS (SELECT count, lemma IN (SELECT lemma FROM known) AS known FROM freq)
            SELECT (SELECT COUNT(*) FROM script) AS lines, COALESCE(SUM(count), 0) AS words,
                   COUNT(*) AS distinct_words, COALESCE(SUM(count * known), 0) AS known_words,
                   COALESCE(SUM(known), 0) AS known_distinct
            FROM marked""", {"game": game})[0]

    def word_frequency(self, game: str | None = None, hide_known: bool = False, limit: int = 100,
                       offset: int = 0) -> list[dict]:
        """Words by how often they occur, most frequent first (then by first
        appearance): lemma, reading, pos, count, kana (occurrences written
        without kanji), first_line, rank and running (the occurrences of this
        word and every one ranked above it) over all words, known included,
        and whether it is known."""
        return self._all(SCRIPT_WORDS + """,
            freq AS (SELECT lemma, reading, pos, COUNT(*) AS count, SUM(kana) AS kana,
                            MIN(line_id) AS first_line FROM occ GROUP BY lemma, reading, pos),
            ranked AS (SELECT *, ROW_NUMBER() OVER w AS rank, SUM(count) OVER w AS running FROM freq
                       WINDOW w AS (ORDER BY count DESC, first_line, lemma, reading, pos ROWS UNBOUNDED PRECEDING))
            SELECT ranked.*, lemma IN (SELECT lemma FROM known) AS known FROM ranked
            WHERE NOT (:hide AND lemma IN (SELECT lemma FROM known))
            ORDER BY rank LIMIT :limit OFFSET :offset""",
            {"game": game, "hide": hide_known, "limit": limit, "offset": offset})

    # --- chunks: collocations, set phrases, grammar patterns (chunks.py) ---------
    def chunk_totals(self, game: str | None = None) -> dict[str, int]:
        """How many different chunks of each kind a game's lines have (None: every game)."""
        rows = self._all("SELECT c.kind, COUNT(DISTINCT c.key) AS n FROM line_chunk c JOIN line l ON l.id = c.line_id "
                         "WHERE :game IS NULL OR l.game = :game GROUP BY c.kind", {"game": game})
        return {r["kind"]: r["n"] for r in rows}

    def chunk_frequency(self, kind: str, game: str | None = None, hide_known: bool = False, limit: int = 100,
                        offset: int = 0) -> tuple[int, list[dict]]:
        """How many chunks of a kind there are, and a page of them: key, text (as
        first written), count (lines it is in) and known, most frequent first,
        then by first appearance."""
        rows = self._all(SCRIPT_CHUNKS + """,
            freq AS (SELECT key, text, COUNT(*) AS count, MIN(line_id) AS first_line FROM occ GROUP BY key),
            marked AS (SELECT *, key IN (SELECT key FROM known_chunk WHERE kind = :kind) AS known FROM freq)
            SELECT *, COUNT(*) OVER () AS total FROM marked WHERE NOT (:hide AND known)
            ORDER BY count DESC, first_line, key LIMIT :limit OFFSET :offset""",
            {"kind": kind, "game": game, "hide": hide_known, "limit": limit, "offset": offset})
        return (rows[0]["total"] if rows else 0), rows

    def chunk_lines(self, kind: str, key: str, game: str | None = None, limit: int = 5) -> list[dict]:
        """The latest lines a chunk is in, each text once, with the chunk's `chunk_text` and
        `surface` (the part of the line it is)."""
        return self._all("SELECT l.*, c.text AS chunk_text, c.surface, MAX(l.id) FROM line_chunk c "
                         "JOIN line l ON l.id = c.line_id WHERE c.kind = :kind AND c.key = :key "
                         "AND (:game IS NULL OR l.game = :game) GROUP BY l.text ORDER BY l.id DESC LIMIT :limit",
                         {"kind": kind, "key": key, "game": game, "limit": limit})

    def chunk_chat(self, kind: str, key: str) -> list[dict]:
        return self._all("SELECT role, content, backend, created FROM chunk_chat WHERE kind=? AND key=? ORDER BY id",
                         (kind, key))

    def add_chunk_chat(self, kind: str, key: str, role: str, content: str, backend: str = "") -> None:
        self._exec("INSERT INTO chunk_chat(kind, key, role, content, backend, created) VALUES(?,?,?,?,?,?)",
                   (kind, key, role, content, backend, time.time()))

    def clear_chunk_chat(self, kind: str, key: str) -> None:
        self._exec("DELETE FROM chunk_chat WHERE kind=? AND key=?", (kind, key))

    def set_chunk_known(self, kind: str, key: str, known: bool) -> None:
        if known:
            self._exec("INSERT OR IGNORE INTO known_chunk VALUES(?,?,?)", (kind, key, time.time()))
        else:
            self._exec("DELETE FROM known_chunk WHERE kind=? AND key=?", (kind, key))


def read_export(source: Path, path: Path) -> Store:
    """A new store at `path` with the rows of an exported file (or a copy of a
    vnlearn.db, from any version). Only the rows of vnlearn's own tables are
    taken, not the file itself, so nothing else in it (triggers, views) comes
    along. ValueError when it isn't a vnlearn database, or is damaged."""
    with open(source, "rb") as f:
        if f.read(16) != b"SQLite format 3\0":
            raise ValueError("this isn't a vnlearn database file")
    store = Store(path)
    try:
        with closing(sqlite3.connect(f"{source.resolve().as_uri()}?mode=ro", uri=True)) as src:
            src.execute("PRAGMA trusted_schema=OFF")
            have = {name for (name,) in src.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if not FIRST_TABLES <= have:
                raise ValueError("this isn't a vnlearn database file")
            if src.execute("PRAGMA quick_check(1)").fetchone()[0] != "ok":
                raise ValueError("the file is damaged")
            for table in TABLES:
                if table not in have:
                    continue
                theirs = {r[1] for r in src.execute(f"PRAGMA table_info({table})")}
                columns = ", ".join(r[1] for r in store._con.execute(f"PRAGMA table_info({table})") if r[1] in theirs)
                marks = ",".join("?" * (columns.count(",") + 1))
                store._con.executemany(f"INSERT INTO {table}({columns}) VALUES({marks})",
                                       src.execute(f"SELECT {columns} FROM {table}"))
            store._con.commit()
    except sqlite3.Error as e:
        store.close()
        raise ValueError(f"the file can't be read: {e}") from e
    except ValueError:
        store.close()
        raise
    return store
