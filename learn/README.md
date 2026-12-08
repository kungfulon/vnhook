# vnlearn

A Japanese study companion that follows the game as you play. vnlearn connects
to vnhook's text feed, alongside the translator, and shows every line in a local
web page:

* **Instant, offline:** furigana, clickable words with JMdict meanings, and
  conjugation chains taken apart (食べさせられたくなかった → 食べる + causative ·
  passive · want to · negative · past). The game's own furigana is kept
  (速川麦 with ティアーズブラッド above it).
* **Hán Việt:** dictionary entries with kanji show their Sino-Vietnamese
  reading (説明 THUYẾT MINH, 音楽 ÂM NHẠC, 事務所 SỰ VỤ SỞ). Hover a syllable to see
  the other readings that kanji has. Turn it off under Settings → Dictionary.
* **AI tutor:** an explanation of the whole line (translation, literal reading,
  breakdown, grammar points with JLPT level, vocabulary, nuance), a deeper
  explanation of any word in context, and a chat for questions about the line.
  Answers are cached. It explains in English or Vietnamese (or any language you
  name); in Vietnamese it gives the Hán Việt of Sino-Japanese words, links them
  to the Vietnamese word with the same root and warns about false friends
  (勉強 miễn cưỡng means "học").
* **Study tools:** mark known words, so unknown ones stay underlined; a
  vocabulary deck that keeps each word's sentence and translation; Anki export.
* **Official translations:** for a game that ships one (Aokana), its English
  appears under each line. Untick **Translation** (or press T) to keep it
  hidden until you click, so you read the Japanese first. The tutor gets it as
  a reference and points out where the localization departs from the
  Japanese, and deck cards take it as the sentence translation.

The AI tutor runs on whichever of these you have:

| Backend | Uses | Typical time per line explanation |
|---|---|---|
| Claude Code | your Claude login via `claude -p` | about 9 s |
| Codex | your ChatGPT/Codex login via `codex exec` | about 16 s |
| Anthropic API | an API key (`ANTHROPIC_API_KEY` or `ant auth login`) | depends on model/effort |
| OpenAI-compatible | OpenAI, OpenRouter, LM Studio, Ollama, llama.cpp… | depends on server |

## Setup

Python 3.11+ ([uv](https://docs.astral.sh/uv/) shown; plain `pip` works too):

```
cd learn
uv venv .venv
uv pip install --python .venv/Scripts/python.exe -r requirements.txt   # Linux/macOS: .venv/bin/python
.venv/Scripts/python.exe -m vnlearn setup      # downloads and indexes JMdict and KANJIDIC2 (~13 MB, 10 s)
```

`setup` builds only what is missing, so run it again after updating to get new
data files. `setup --force` rebuilds everything; stop vnlearn first, because
Windows can't replace a database that is open.

## Use

1. Start the game and inject the hook (`vnhook-inject`). `vnhook-translate` can
   run at the same time.
2. Run `vnlearn.cmd` (Windows) or `./vnlearn.sh`. It opens
   <http://127.0.0.1:8765>. On Windows, `vnlearn.cmd` also sets UTF-8 mode for
   the console.
3. Pick the AI backend under **Settings** and press **Test backend**.

The page follows the game live. Click a word to see it in the dictionary panel.
**Explain line** asks the tutor; **Auto-explain** does that for every new line.
Keys: ← → move through history, E explain, F toggle furigana, T toggle the
official translation, L back to live.
Without the game, paste a line under "Paste a line manually".

`python -m vnlearn --host 0.0.0.0` serves the page to other devices, e.g. a
tablet next to your screen. Anyone on that network can then spend your AI
quota, so only do this on a network you trust.

### Settings worth knowing

* **Your level** (`JLPT N4` by default) and **Explain in** shape how the tutor
  explains. With `Vietnamese`, every request also carries the Hán Việt that
  vnlearn computes for the line's Sino-Japanese words (those whose every kanji
  is read by its on'yomi), so the tutor doesn't guess readings like 快楽 khoái
  lạc. Native words (思う, あがく) get none. The dictionary stays JMdict
  (English): no open Japanese–Vietnamese dictionary is good enough to add. The
  Vietnamese Wiktionary's Japanese section is mostly given names, and the larger
  J-V datasets are scraped from Mazii and can't be redistributed. Use
  **Explain in context** for a word's meaning in Vietnamese.
* **Game** picks the profile that gives the tutor background: the setting,
  who narrates, and the cast with readings of their names and how they speak.
  anemoi, Re:LieF and Aokana come with vnlearn (`vnlearn/profiles/*.toml`, spoiler-free).
  For another game, choose **Custom** and write the notes there, or add a
  `learn/data/profiles/<name>.toml` with a `title` and `notes`. Such a file can
  also replace a built-in profile of the same name.
* **Claude Code model:** `sonnet` by default; `opus` gives deeper explanations,
  `haiku` is faster.
* **Anthropic API:** `claude-opus-5-5` at effort `medium` by default. If Claude
  declines a request, the API retries it on a fallback model on its own
  (`fallbacks: "default"`).
* **OpenAI-compatible reasoning effort:** left at "server default" it isn't
  sent at all, since some local servers reject unknown fields. Otherwise it goes
  out as `reasoning_effort` (`none`…`xhigh`; which values work depends on the model).

Settings, the history, the cache and the deck live in `learn/data/`
(`settings.json`, `vnlearn.db`). API keys stay in `settings.json` on your
machine; the browser only sees them masked.

## How it works

```
vnhook.dll ──TCP──▶ feed.py ──▶ store.py (SQLite) ──▶ server.py ──SSE/JSON──▶ static/ (browser)
                                 nlp.py (MeCab + UniDic, JMdict)    tutor.py ──▶ llm/ (backends)
```

* `nlp.py` tokenizes with fugashi/UniDic. It regroups the short units into
  study-sized words (auxiliaries, て + helper verbs, noun compounds that JMdict
  lists), aligns furigana over the kanji only, and turns `base《reading》` into
  a ruby span.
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
  directory (`data/llm-sandbox`), so they see no project files.
* `llm/anthropic_api.py` uses the official SDK with `output_config.format`.
  `llm/openai_api.py` sends `response_format: json_schema`.

Tests: `.venv/Scripts/python.exe -m pytest` (79 tests: analysis, Hán Việt, storage, each
backend against a fake, the HTTP API, the feed, game profiles).
