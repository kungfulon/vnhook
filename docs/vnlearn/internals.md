# How vnlearn works

The modules are in `learn/vnlearn/`.

```
vnhook.dll ──TCP──▶ feed.py ──▶ store.py (SQLite) ──▶ server.py ──SSE/JSON──▶ static/ (browser)
                                 nlp.py (MeCab + UniDic, JMdict)    tutor.py ──▶ llm/ (backends)
```

* `nlp.py` tokenizes with fugashi/UniDic. It regroups the short units into
  study-sized words (auxiliaries, て + helper verbs, noun compounds that JMdict
  lists), aligns furigana over the kanji only, and turns `base《reading》` into
  a ruby span.
* The Dictionary page calls `Analyzer.search`. Japanese is looked up as
  typed, then deinflected by MeCab (or split into words, for a phrase), then
  as a prefix over the indexed spellings. English scans the glosses (about
  50 ms over JMdict) and ranks an exact gloss ("to eat", ignoring asides)
  first, then common words, earlier and narrower senses, and native words
  before katakana loanwords. `romaji.py` turns Latin input into kana when it
  reads as romaji, so `hate` finds both 憎む and 果て. A Hán Việt query maps
  each syllable to the kanji that KANJIDIC2 gives that reading, finds the
  JMdict spellings built from them, and keeps the words for which
  `HanViet.word` picks exactly those readings.
* `hanviet.py` derives Sino-Vietnamese readings from KANJIDIC2's Vietnamese
  readings. A Japanese simplified kanji also gets the readings of its
  traditional form (会 → 會, 画 → 畫, 伝 → 傳), which are fuller and better ordered.
  Many kanji have several readings (楽 lạc / nhạc, 説 duyệt / thuyết …). The word's
  kana are aligned with each kanji's on'yomi, and the readings are filtered by
  sound correspondences that both languages inherit from Middle Chinese:
  -ツ/チ ↔ -t, -ク/キ ↔ -c/-ch, -ン ↔ -n/-m, ラ- ↔ l-, ガ- ↔ ng-/nh-, … This picks
  音楽 âm **nhạc** but 快楽 khoái **lạc**. A short preference list covers kanji
  whose usual reading KANJIDIC2 doesn't list first (会 hội, not cối). Words
  where the meaning decides (銀行 ngân **hàng** vs 旅行 lữ **hành**, 少女 **thiếu**
  vs 少数 **thiểu**) have word-level entries. Kun'yomi words (町 まち) get the
  kanji's main reading.
* `tutor.py` holds the prompts. The system prompt carries your level, language
  and game notes; each request includes the previous few lines for context. The
  schemas are strict JSON, so every backend can enforce them.
* `llm/cli.py` runs Claude Code with `--json-schema`, `--restricted` (no
  command or code tools), no MCP servers and no saved session, and Codex with
  `--output-schema` in a read-only sandbox. Both run from an empty working
  directory (`learn/data/llm-sandbox`), so they see no project files.
* `llm/anthropic_api.py` uses the official SDK with `output_config.format`.
  `llm/openai_api.py` sends `response_format: json_schema`.

Tests, from `learn/`: `.venv/Scripts/python.exe -m pytest` (87 tests: analysis, dictionary search, Hán Việt, storage, each
backend against a fake, the HTTP API, the feed, game profiles).
