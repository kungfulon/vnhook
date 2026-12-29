"""JMdict (English) lookup backed by a local SQLite index.

The index is built once from the jmdict-simplified release
(https://github.com/scriptin/jmdict-simplified) by `python -m vnlearn setup`.
"""
from __future__ import annotations

import io
import json
import re
import sqlite3
import urllib.request
import zipfile
from dataclasses import dataclass
from pathlib import Path

RELEASES_API = "https://api.github.com/repos/scriptin/jmdict-simplified/releases/latest"


@dataclass
class Sense:
    pos: list[str]          # part-of-speech tags, e.g. ["v5r", "vi"]
    glosses: list[str]
    misc: list[str]         # usage tags, e.g. ["uk"] (usually kana)
    info: list[str]


@dataclass
class Entry:
    id: int
    kanji: list[str]
    kana: list[str]
    common: bool
    senses: list[Sense]

    def to_json(self, tags: dict[str, str]) -> dict:
        return {
            "id": self.id,
            "kanji": self.kanji,
            "kana": self.kana,
            "common": self.common,
            "senses": [
                {
                    "pos": [tags.get(p, p) for p in s.pos],
                    "glosses": s.glosses,
                    "misc": [tags.get(m, m) for m in s.misc],
                    "info": s.info,
                }
                for s in self.senses
            ],
        }


def latest_release_url(prefix: str = "jmdict-eng-") -> str:
    """URL of a zip in the latest jmdict-simplified release: the full English
    JMdict by default, or e.g. "kanjidic2-en-" for KANJIDIC2."""
    req = urllib.request.Request(RELEASES_API, headers={"Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=30) as resp:
        release = json.load(resp)
    for asset in release["assets"]:
        name = asset["name"]
        if name.startswith(prefix) and "-common-" not in name and name.endswith(".json.zip"):
            return asset["browser_download_url"]
    raise RuntimeError(f"no {prefix}* asset in the latest jmdict-simplified release")


def download(url: str, progress=None) -> bytes:
    with urllib.request.urlopen(url, timeout=120) as resp:
        total = int(resp.headers.get("Content-Length") or 0)
        buf = io.BytesIO()
        while chunk := resp.read(1 << 16):
            buf.write(chunk)
            if progress:
                progress(buf.tell(), total)
    return buf.getvalue()


def build(zip_bytes: bytes, db_path: Path) -> int:
    """Builds the SQLite index from a jmdict-simplified zip. Returns the entry count."""
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as zf:
        member = next(n for n in zf.namelist() if n.endswith(".json"))
        data = json.loads(zf.read(member))

    tmp = db_path.with_suffix(".tmp")
    tmp.unlink(missing_ok=True)
    con = sqlite3.connect(tmp)
    con.executescript(
        """
        CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT);
        CREATE TABLE entry(id INTEGER PRIMARY KEY, common INTEGER, data TEXT);
        CREATE TABLE form(form TEXT, entry_id INTEGER, kana INTEGER, common INTEGER);
        """
    )
    con.execute("INSERT INTO meta VALUES('tags', ?)", (json.dumps(data.get("tags", {}), ensure_ascii=False),))
    con.execute("INSERT INTO meta VALUES('version', ?)", (data.get("version", ""),))
    con.execute("INSERT INTO meta VALUES('dict_date', ?)", (data.get("dictDate", ""),))
    entries, forms = [], []
    for w in data["words"]:
        eid = int(w["id"])
        kanji = [k["text"] for k in w.get("kanji", [])]
        kana = [k["text"] for k in w.get("kana", [])]
        common = any(k.get("common") for k in w.get("kanji", []) + w.get("kana", []))
        senses = [
            {
                "p": s.get("partOfSpeech", []),
                "g": [g["text"] for g in s.get("gloss", []) if g.get("lang", "eng") == "eng"],
                "m": s.get("misc", []),
                "i": s.get("info", []),
            }
            for s in w.get("sense", [])
        ]
        entries.append((eid, int(common), json.dumps({"k": kanji, "r": kana, "s": senses}, ensure_ascii=False)))
        for k in w.get("kanji", []):
            forms.append((k["text"], eid, 0, int(bool(k.get("common")))))
        for k in w.get("kana", []):
            forms.append((k["text"], eid, 1, int(bool(k.get("common")))))
    con.executemany("INSERT INTO entry VALUES(?,?,?)", entries)
    con.executemany("INSERT INTO form VALUES(?,?,?,?)", forms)
    con.execute("CREATE INDEX form_idx ON form(form)")
    con.commit()
    con.close()
    tmp.replace(db_path)  # fails while a running vnlearn has the old file open
    return len(entries)


class Dictionary:
    def __init__(self, db_path: Path):
        self.path = db_path
        self._con = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True, check_same_thread=False)
        row = self._con.execute("SELECT value FROM meta WHERE key='tags'").fetchone()
        self.tags: dict[str, str] = json.loads(row[0]) if row else {}
        row = self._con.execute("SELECT value FROM meta WHERE key='dict_date'").fetchone()
        self.date = row[0] if row else ""

    def has(self, form: str) -> bool:
        return self._con.execute("SELECT 1 FROM form WHERE form=? LIMIT 1", (form,)).fetchone() is not None

    def expression(self, form: str) -> Entry | None:
        """The entry that lists `form` as an expression (気がする), common ones first."""
        return next((e for e in self.lookup(form) if any("exp" in s.pos for s in e.senses)), None)

    def lookup(self, form: str, reading: str | None = None, limit: int = 4) -> list[Entry]:
        """Entries containing `form` as a kanji or kana spelling. Entries that
        also have `reading` (hiragana) come first, then common ones."""
        rows = self._con.execute(
            "SELECT e.id, e.common, e.data, MAX(f.common) FROM form f JOIN entry e ON e.id=f.entry_id "
            "WHERE f.form=? GROUP BY e.id",
            (form,),
        ).fetchall()
        entries = []
        for eid, common, data, form_common in rows:
            entry = _entry(eid, common, data)
            reading_match = bool(reading) and reading in entry.kana
            entries.append(((not reading_match, not form_common, not common, eid), entry))
        entries.sort(key=lambda x: x[0])
        return [e for _, e in entries[:limit]]

    def starting_with(self, prefix: str, limit: int = 20) -> list[Entry]:
        """Entries with a spelling that starts with `prefix` (and is longer),
        common ones and shorter spellings first."""
        rows = self._con.execute(
            "SELECT e.id, e.common, e.data FROM form f JOIN entry e ON e.id=f.entry_id "
            "WHERE f.form>? AND f.form<? GROUP BY e.id "
            "ORDER BY MAX(f.common) DESC, MIN(length(f.form)), e.id LIMIT ?",
            (prefix, prefix + "\U0010ffff", limit),
        ).fetchall()
        return [_entry(*r) for r in rows]

    def english(self, query: str, limit: int = 30) -> list[Entry]:
        """Entries with an English gloss containing `query` as whole words.
        A gloss that is exactly the query ("cat", "to eat") ranks first, then
        one that starts with it; then common words, how early the sense comes
        and how specific it is (食べる "to eat" before 喫する "to eat; to drink;
        to smoke"). Katakana loanwords come after native words (家 before ハウス)."""
        q = " ".join(query.lower().split())
        if len(q) < 2:
            return []
        target = _bare_gloss(q)
        word = re.compile(rf"(?<![\w-]){re.escape(q)}(?![\w-])", re.I)
        like = "%" + q.replace("\\", "\\\\").replace("%", "\\%").replace("_", "\\_") + "%"
        ranked = []
        for eid, common, data in self._con.execute(
                "SELECT id, common, data FROM entry WHERE data LIKE ? ESCAPE '\\'", (like,)):
            if not word.search(data):
                continue
            entry = _entry(eid, common, data)
            best = None
            for si, sense in enumerate(entry.senses[:8]):
                for g in sense.glosses:
                    if not word.search(g):
                        continue
                    bare = _bare_gloss(g)
                    score = 0 if bare == target else 1 if bare.startswith(target) else 2
                    key = (score, min(si, 3), len(sense.glosses))
                    best = key if best is None or key < best else best
            if best is not None:
                loanword = not entry.kanji and all(_KATAKANA_RE.fullmatch(k) for k in entry.kana)
                ranked.append(((best[0], not entry.common, loanword, *best[1:], eid), entry))
        ranked.sort(key=lambda x: x[0])
        return [e for _, e in ranked[:limit]]

    def spelled_with(self, chars: list[set[str]], limit: int = 2000) -> list[tuple[str, Entry]]:
        """(kanji spelling, entry) for spellings of exactly len(chars) characters
        whose i-th character is in chars[i]: [{説, 税}, {明, 名}] finds 説明."""
        n, found = len(chars), []
        for first in sorted(chars[0]):
            rows = self._con.execute(
                "SELECT f.form, e.id, e.common, e.data FROM form f JOIN entry e ON e.id=f.entry_id "
                "WHERE f.form>=? AND f.form<? AND f.kana=0 AND length(f.form)=?",
                (first, first + "\U0010ffff", n),
            ).fetchall()
            for form, eid, common, data in rows:
                if all(c in s for c, s in zip(form[1:], chars[1:])):
                    found.append((form, _entry(eid, common, data)))
            if len(found) >= limit:
                break
        return found


def _entry(eid: int, common: int, data: str) -> Entry:
    d = json.loads(data)
    return Entry(id=eid, kanji=d["k"], kana=d["r"], common=bool(common),
                 senses=[Sense(s["p"], s["g"], s["m"], s["i"]) for s in d["s"]])


_KATAKANA_RE = re.compile("[゠-ヿ]+")
_ASIDE_RE = re.compile(r"\s*\([^()]*\)")


def _bare_gloss(gloss: str) -> str:
    """"to eat (something)" -> "eat": a gloss without its "to " and asides,
    which can nest: "dog (Canis (lupus) familiaris)"."""
    g, prev = gloss, None
    while g != prev:
        prev, g = g, _ASIDE_RE.sub("", g)
    g = g.strip().lower()
    return g[3:] if g.startswith("to ") else g
