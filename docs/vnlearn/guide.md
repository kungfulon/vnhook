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
* **Dictionary page:** look up any word on demand, typed in Japanese, romaji,
  English or Hán Việt. Conjugated forms are taken back to the dictionary form
  (食べさせられた → 食べる), a phrase is split into words, and longer words that
  start with the query are listed too.
* **Word counts:** the Words page ranks the words of the game's text by how
  often they come up, with their meanings and how much of the text they cover,
  so you can learn the ones that matter most for the game first.
* **Phrases page:** collocations (約束を守る), set phrases (気がする) and grammar
  patterns (～てしまう) found in the game's lines. The tutor teaches how to use
  one in real life and checks the sentences you write with it.
* **Study tools:** mark known words, so unknown ones stay underlined; a
  vocabulary deck that keeps each word's sentence and translation; Anki export.
* **Official translations:** for a game that ships one, its English appears under
  each line. Untick **Translation** (or press T) to keep it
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
| Gemini API | an API key (`GEMINI_API_KEY`), free tier from [AI Studio](https://aistudio.google.com/apikey) | about 3 s (gemini-3.5-flash-lite) |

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

**Dictionary** (or `/` from anywhere) searches JMdict on demand:

* Japanese as typed: 勉強, べんきょう, or a conjugated form like 食べた. Hiragana
  also finds katakana words (げーむ → ゲーム).
* Romaji without a Japanese keyboard: `taberu`, `kitte`, `tōkyō` or `toukyou`,
  `ra-men`.
* English: `eat` lists 食べる, 食う, 召し上がる… Words whose meaning is exactly
  the query come first.
* Hán Việt, one syllable per kanji: `thuyết minh` finds 説明, `âm nhạc` 音楽,
  `sự vụ sở` 事務所. Diacritics are optional (`thuyet minh` works too), but
  without tone marks `an` also finds ân and ấn. Only words whose usual
  reading is the query are listed; if there are none, words that match
  through another reading of a kanji (説 is also duyệt) appear instead.
  Text with Vietnamese letters (ư, đ, ế…) is searched only as Hán Việt.

Each result has **+ Deck** (the card gets no sentence). The word panel's
**Dictionary** button opens the page on that word, and `#dict=<word>` links
straight to a search. Recent searches stay in your browser.

**Words** counts the words in the lines the game has shown you, by dictionary
form (食べた and 食べない both count as 食べる), and lists them by how often they
come up. It counts what you have read so far, not the game's whole script.

* Only content words count: nouns, verbs, adjectives, adverbs and the like,
  not particles, verb endings or numbers. A word the game mostly writes in
  kana is listed that way (する, with 為る beside it).
* **Coverage** is how much of the text the words down to that row make up: if
  row 300 says 80%, the 300 most frequent words are four words in five of the
  text. The line above the list says how much of it the words you know cover.
* Each line is filed under the game selected under Settings → **Game** when it
  came; the launcher selects it for a known game. The page shows the game
  being played; choose another, or **All games**, above the list. Lines from
  before vnlearn counted words are under "Earlier lines".
* A line the game shows again (a scene played again, a menu) counts once.
* Each word has **Mark known** and **+ Deck** (the card takes the line the word
  first appeared in); click the word to look it up. **Hide known words** keeps
  the others numbered by their place among all words.

**Phrases** lists what is worth learning as one piece, from the lines the game
has shown you, most frequent first. Games, repeated lines and **Hide known**
work as on the Words page.

* **Collocations** are words that go together: noun + particle + verb or
  adjective, adverb + verb, adjective + noun. They are found by part of speech,
  so one that came up once may be a chance pairing; frequent ones are surer.
* **Set phrases** are expressions JMdict lists, in whatever form the game used
  them (気がした is 気がする).
* **Grammar patterns** come from a built-in list, so rarer patterns are missing;
  **Explain line** covers those.

Click one to see its lines from the game, with **+ Deck** and **Mark known**.
**How do I use it?** asks the tutor what fits in it, whether people really say
it and to whom, for variations, everyday examples and common mistakes. **Ask
about it** is a chat for follow-up questions, kept with the phrase. Under
**Your turn**, write a sentence of your own and the tutor corrects it. Only these
three use the AI backend.

`python -m vnlearn --host 0.0.0.0` serves the page to other devices, e.g. a
tablet next to your screen. Anyone on that network can then spend your AI
quota, so only do this on a network you trust. The launcher can use a vnlearn
that runs on another computer: see [the launcher](../launcher.md#vnlearn).

## Settings worth knowing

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
  Every [supported game](../games.md) has one (`vnlearn/profiles/*.toml`, spoiler-free).
  For another game, choose **Custom** and write the notes there, or add a
  `learn/data/profiles/<name>.toml` with a `title` and `notes` (and
  [`[narrators]`](../translation.md#several-narrators) if the narrator changes). Such a file can
  also replace a built-in profile of the same name.
* **Claude Code model:** `sonnet` by default; `opus` gives deeper explanations,
  `haiku` is faster.
* **Anthropic API:** `claude-opus-5-5` at effort `medium` by default. If Claude
  declines a request, the API retries it on a fallback model on its own
  (`fallbacks: "default"`).
* **OpenAI-compatible reasoning effort:** left at "server default" it isn't
  sent at all, since some local servers reject unknown fields. Otherwise it goes
  out as `reasoning_effort` (`none`…`xhigh`; which values work depends on the model).
  An empty API key falls back to `OPENAI_API_KEY`, or to `GEMINI_API_KEY` when
  the base URL is Gemini's.
* **Gemini API:** `gemini-3.5-flash-lite` by default. It is fast and free on the
  free tier, where Google may use the requests to improve its products. In
  December 2026 it explained a line in about 3 s and a word in about 2 s. The
  Flash models took up to a minute a request on the free tier. Reasoning effort
  is left at the model's default; each model takes its own values (3.5
  Flash-Lite refuses `none`), and the error says when one isn't taken. See
  [Gemini](../translation.md#gemini-free-tier) for the translator.

Settings, the history, the cache and the deck live in `learn/data/`
(`settings.json`, `vnlearn.db`), or `vnlearn\data` of the launcher's data folder
when the launcher installed it. **Settings > Your data** exports the history,
explanations, chats, deck and known words to one file, and imports one, to back
them up or move them to another vnlearn. Importing replaces what is there (it
doesn't merge), after saving it to `backups/` in the same folder; import that
file to go back. API keys stay in `settings.json` on your
machine; the browser only sees them masked.
