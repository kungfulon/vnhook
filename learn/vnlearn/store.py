"""SQLite persistence: the reading history, AI explanations, chats, the
vocabulary deck and the known-word list."""
from __future__ import annotations

import csv
import hashlib
import io
import json
import sqlite3
import threading
import time
from pathlib import Path

SCHEMA = """
CREATE TABLE IF NOT EXISTS line(
    id INTEGER PRIMARY KEY, seq INTEGER, kind TEXT, name TEXT, text TEXT,
    scene INTEGER, line_no INTEGER, created REAL,
    official TEXT NOT NULL DEFAULT '', official_name TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS explanation(
    key TEXT PRIMARY KEY, kind TEXT, backend TEXT, result TEXT, created REAL);
CREATE TABLE IF NOT EXISTS chat(
    id INTEGER PRIMARY KEY, line_id INTEGER, role TEXT, content TEXT, backend TEXT, created REAL);
CREATE INDEX IF NOT EXISTS chat_line ON chat(line_id);
CREATE TABLE IF NOT EXISTS deck(
    id INTEGER PRIMARY KEY, word TEXT, reading TEXT, meaning TEXT, sentence TEXT,
    translation TEXT, note TEXT, line_id INTEGER, created REAL, UNIQUE(word, sentence));
CREATE TABLE IF NOT EXISTS known(lemma TEXT PRIMARY KEY, created REAL);
"""

# Columns added since the first release, for databases created before them.
MIGRATIONS = {
    "line": [("official", "TEXT NOT NULL DEFAULT ''"), ("official_name", "TEXT NOT NULL DEFAULT ''")],
}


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

    def _exec(self, sql: str, args: tuple = ()) -> sqlite3.Cursor:
        with self._lock:
            cur = self._con.execute(sql, args)
            self._con.commit()
            return cur

    def _all(self, sql: str, args: tuple = ()) -> list[dict]:
        with self._lock:
            return [dict(r) for r in self._con.execute(sql, args).fetchall()]

    # --- lines --------------------------------------------------------------
    def add_line(self, kind: str, name: str, text: str, seq: int = -1, scene: int = -1, line_no: int = -1,
                 official: str = "", official_name: str = "") -> int:
        """`official` is the game's own translation of the line, when it ships one."""
        cur = self._exec(
            "INSERT INTO line(seq, kind, name, text, scene, line_no, created, official, official_name) "
            "VALUES(?,?,?,?,?,?,?,?,?)",
            (seq, kind, name, text, scene, line_no, time.time(), official, official_name),
        )
        return int(cur.lastrowid)

    def update_line_text(self, line_id: int, text: str, seq: int) -> None:
        self._exec("UPDATE line SET text=?, seq=? WHERE id=?", (text, seq, line_id))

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
