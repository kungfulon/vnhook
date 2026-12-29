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
* Word counts: as a line comes in, `nlp.counted_words` takes its content
  words from the analysis, and `store.py` keeps them in `line_word` (lemma,
  reading, part of speech, written in kana) next to the line's `game` (the
  profile, `Settings.game_id`). The Words page is one SQL query: each distinct
  line text counts once per game, and window functions give the rank and the
  running total for coverage. A line counted by another analysis
  (`line.words_v` isn't `nlp.COUNT_VERSION`: history from before the counter,
  or a message whose text grew) is counted again, a batch at a time, when the
  page asks. Bump `COUNT_VERSION` when the analysis changes which words or
  chunks a line has. `Analyzer.meaning` takes the JMdict entry and senses of the word's part
  of speech, so the conjunction で reads "so, therefore", not 出 or the particle.
* `chunks.py` finds the Phrases page's chunks in the same analysis, offline.
  Grammar patterns are regular expressions (`PATTERNS`, longer ones first) that
  must start where a token starts. Set phrases are runs of words that JMdict
  lists as an expression, as they stand or with the last word in its dictionary
  form. Collocations go by part of speech, keyed by lemma so that spellings and
  conjugations count together; stop lists drop the words that go with anything.
  `store.py` keeps them in `line_chunk`, counted together with the words
  (`line.words_v`), and `known_chunk` holds the ones marked known.
* `tutor.py` holds the prompts. The system prompt carries your level, language
  and game notes; each request includes the previous few lines for context. A
  phrase's lesson and sentence check get neither (`teacher_prompt`): they teach
  the phrase, not the game's lines. The
  schemas are strict JSON, so every backend can enforce them.
* `llm/cli.py` runs Claude Code with `--json-schema`, `--restricted` (no
  command or code tools), no MCP servers and no saved session, and Codex with
  `--output-schema` in a read-only sandbox. Both run from an empty working
  directory (`learn/data/llm-sandbox`), so they see no project files.
* `llm/anthropic_api.py` uses the official SDK with `output_config.format`.
  `llm/openai_api.py` sends `response_format: json_schema`.

Tests, from `learn/`: `.venv/Scripts/python.exe -m pytest` (analysis, dictionary search, Hán Việt, storage, word counts, phrases, each
backend against a fake, the HTTP API, the feed, game profiles).
