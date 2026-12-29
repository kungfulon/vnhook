# Translation

`vnhook-translate` connects to the hook and, for each line:

1. Looks it up in `cache/<title>.jsonl`. Re-reads, loaded saves and backlog
   jumps then cost nothing.
2. Otherwise it sends the system prompt, a few fixed example turns, the
   previous 8 lines with their translations, and the new line, e.g.
   `【六花】「明日は…」` or `【Narration】学校の…`.
3. It streams the answer into the overlay as it's generated (about 0.5 s per
   line with the 14B), cleans it up, and caches it.

If you click on before a line is finished, the queued work is dropped and the
running request is aborted, so skip mode never builds up a backlog. Speaker
labels go through the profile's `[names]` glossary (六花 → Rikka). Unknown
labels are translated once by the model and cached.

## The system prompt

`profiles/anemoi.ini` holds the prompt verbatim. Edit it freely.

* **One line in, one line out.** Every input line has a 【speaker】 tag, with
  `【Narration】` and `【Choice】` for non-dialogue. The model is told the tag
  isn't part of the line, and to never continue the story or add "she said".
  Untagged narration made the 8B model write whole paragraphs of its own.
* **Format rules**: 「」→ "", 『』→ '', （）→ (), …… → ..., keep stutters, keep
  honorifics and sibling terms (兄さん → Nii-san).
* **No additions.** The setting is background knowledge, and omitted subjects
  are inferred from context. An earlier version let the model insert "Masumi"
  into lines.
* **Setting and characters** come from VNDB, with spoiler-marked traits left
  out. Speech styles are described in plain English. Notes like `uses "ore"`
  leaked into translations as "(Ore)".
* **Few-shot examples** (`[examples]`) are sent as real chat turns. A small
  model follows them more reliably than rules.
* **No stage directions.** Parentheses only where the Japanese has （）. The
  8B model otherwise appends "(Mugi says)", "(sighs)" or "(polite form)".

## Several narrators

In a game whose stories have different narrators, the Japanese often leaves out
who "I" is, and a prompt can't say it for all of them. `[narrators]` in a
profile does, by the scene and line numbers the hook reports:

```
[narrators]
# scene 2, then scene 2 from line 563 on
2 = Shiroha
2:563 = Hairi
```

Narration there goes to the model as `【Narration: Shiroha】…` (also accepted by
`--stdin`) and is cached per narrator; elsewhere it stays `【Narration】`. The
prompt has to explain the tag: see `profiles/spss.ini`. A vnlearn profile takes
the same as a `[narrators]` table with quoted keys (`"2:563" = "羽依里"`).
vnlearn shows each line's scene and line number above it. Only SiglusEngine
games report them as fixed numbers of the script.

## Clean-up of model output

The model still adds things now and then, so `src/translate/postprocess.cpp`
removes additions by comparing the answer with the Japanese line:

* For a pure 「…」 line, nothing may follow the closing quote, so `"Hmm..." (Mugi hums)`
  becomes `"Hmm..."`.
* When the Japanese has no parentheses, `(…)` asides are removed. A translation
  that is entirely in parentheses is unwrapped instead.
* Quotes around narration (Japanese without 「」) are removed.
* `<think>` blocks, echoed 【speaker】 tags, `Name:` prefixes, trailing
  `(or …)` / `(Note: …)` and anything after a newline are dropped. Single-line
  sources are also sent with a `\n` stop sequence, so the model can't start a
  second paragraph.

Lines with no words (……, ！？, a blank) are converted directly and never sent
to the model. Only cleaned text goes into the context history. This matters: a
single "(Mugi says)" left in the history makes the model repeat the pattern on
every following line. Cached entries are cleaned again when read back.

On a 71-line scene, the model needed clean-up on 7 lines with the original
prompt at temperature 0.3, and on 2 lines with the current prompt and
sampling. Clean-up caught all of them.

## Tuning

```
vnhook-translate --stdin --no-cache --verbose < lines.txt   # one 【tag】line per row, UTF-8
```

`--verbose` prints prompt/completion tokens, time to first token, total time,
and the raw model output whenever clean-up changed it. Use it to try profile or
sampling changes on a fixed scene.

Default sampling (`vnhook-translate.ini`): `temperature = 0.1`, `top_p = 0.8`,
`top_k = 20`. Higher temperatures produced more added notes.

## Model

The default is **Shisa V2.1 14B** (`shisa-ai/shisa-v2.1-unphi4-14b`, Phi-4
based), using the imatrix IQ4_XS build from `mradermacher/shisa-v2.1-unphi4-14b-i1-GGUF`
(8.0 GB). On a 179-line test scene it beat Shisa V2.1 8B (Q4_K_S):

| | 8B Q4_K_S | 14B i1-IQ4_XS |
|---|---|---|
| Lines needing clean-up | 11 | 4 |
| Average output | 16.7 tokens | 11.8 tokens |
| First token / whole line | 132 / 460 ms | 177 / 509 ms |
| VRAM (LM Studio) | 4.5 GB at 8k context | 7.4 GB at 4k context |

The 14B fixed most of the 8B's misreadings: なめられている became "licking",
not "made fun of", and 頭をさげられた became "being bowed to", not "my head was
hanging". It also used furigana readings correctly. The 8B, over a long
context, started listing alternative translations, which clean-up now removes.

Load settings, with the game also using about 3.3 GB on a 12 GB card:

```
lms load shisa-v2.1-unphi4-14b-i1 --gpu max -c 4096 --parallel 1 --identifier shisa-v2.1-unphi4-14b-i1 -y
# fallback: lms load shisa-v2.1-qwen3-8b --gpu max -c 8192 --parallel 1 --identifier shisa-v2.1-qwen3-8b -y
```

* `--parallel 1`: LM Studio's default of 4 slots can split the context between
  requests. Each request is about 2k tokens (prompt, examples, 8 lines of
  history), and superseded requests are aborted, so one slot gets all of it.
* `-c 4096` for the 14B: 8k context would need 8.7 GiB and leave the game almost
  no VRAM. 4k is about 0.6 GiB less, and 2k-token prompts fit easily.
* No `--ttl`, so the model isn't unloaded during a long session. A model loaded
  just-in-time by an API request uses the defaults set in LM Studio's model
  settings instead, so set these there, or run the command before playing.

LM Studio reuses the cached prompt prefix (system prompt and examples), so the
first token arrives in under 0.2 s and a whole line takes about 0.5 s on an
RTX 4070 Ti.

Other options: `--engine llm|libretranslate`, `--model`, `--api`, `--profile`, `--context N`,
`--temperature`/`--top-p`/`--top-k`/`--repeat-penalty`, `--max-tokens N`,
`--reasoning-effort E`/`--reasoning-budget N`, `--out transcript.txt`,
`--clipboard`, `--no-overlay`. Any OpenAI-compatible server works (llama.cpp,
Ollama, vLLM).

## LibreTranslate

With `engine = libretranslate`, the translator sends each line to a
[LibreTranslate](https://libretranslate.com) server instead of a language
model: free machine translation that runs on a CPU, with no account or key.
The launcher installs it on request and starts it with each game
([launcher](launcher.md#translating-with-libretranslate)). By hand:

```
pip install libretranslate          # Python 3.10 or newer
libretranslate --host 127.0.0.1 --port 8766 --load-only ja,en
vnhook-translate --engine libretranslate --libretranslate http://127.0.0.1:8766
```

`--libretranslate-key KEY` is for a server that requires one. The cache is
`cache/<title>.libretranslate.jsonl`, apart from the model's.

It is much rougher than a good model. It translates each line on its own, so
omitted subjects are guessed, and short spoken lines are often wrong
(どうしよう became "How to"). The profile's prompt and examples aren't used.

**Names.** Each line goes with the profile's `[names]` found in it as
LibreTranslate's glossary; without it, names are translated by their meaning
(六花 became "six flowers" or "Rokuhana", 麦 "Wheat"). LibreTranslate first
writes the English name into the Japanese, and if the name doesn't come back
it translates with a placeholder (`V0Z`) instead. A one-kanji name is left out
when it is part of another word in the line (健康, 小麦, 真っ白), as
LibreTranslate would replace it there too.

**Decoding.** Argos Translate, LibreTranslate's engine, decodes with
`length_penalty=0.2`, which favours short translations. With a name in the
line, the placeholder's translation often stopped right after it, and the
glossary passed that on: 六花ちゃん、待って！ became "Rikka", おはよう、六花。
"Rikka It is early today". The launcher starts LibreTranslate through
`vnhook-serve.py` (in `libretranslate/` of its data folder), which sets
CTranslate2's default, 1.0: "Rikka, wait!", "Good morning Rikka. It's early
today". On 48 anemoi lines with names, lines under half the length of the
model's translation went from 13 to 6. It also stopped most of the phrases the
model learned from web pages ("Home", "Close", "Contact Us"), which it gave for
86 of 658 lines, mostly short ones like うん or ねえ. A LibreTranslate started
otherwise keeps Argos's settings.

To help it, the translator:

* sends the line without its 「」, （） or 『』, ruby readings (総羽愛乃《ふさばあいの》)
  and leading or trailing …… (with them it misread more lines), then puts them
  back as `"`, `()` and `...`;
* restores a final `!`, `?` or `...!` the engine dropped;
* turns Japanese punctuation it copied (。、！？…) into English, sets
  untranslated Japanese apart ("the テント"), and capitalizes the first word;
* shows the Japanese line when nothing was translated: when no English came
  back (おはよう gave "お") or only a web phrase the line doesn't contain.
  About one line in seven, mostly interjections, ends up so.

Each line takes 15–300 ms on a CPU, and the server loads in about a second.

## Hosted APIs (OpenAI and others)

`api` may be an `https://` URL. TLS comes from the platform: WinHTTP on Windows
(also under Wine), libcurl on macOS (in the SDK) and Linux (install the libcurl
development package before building, or https:// reports that it is missing).
The hook DLL never links either.

```
api = https://api.openai.com/v1
model = gpt-5.4-mini
api_key =                  ; or set OPENAI_API_KEY
reasoning_effort = none
```

Servers accept different request fields. When one rejects a field with HTTP 400,
the translator adjusts the request, retries, and remembers the change for that
endpoint and model, printing it once:

```
# adjusted request for gpt-5-mini: top_k dropped, reasoning_effort -> minimal, temperature dropped, top_p dropped
```

So the same ini works across models. Measured with OpenAI in December 2026:

| Model | Adjustments | Typical line |
|---|---|---|
| gpt-4.1-mini | `top_k`, `reasoning_effort` dropped (not a reasoning model) | 0.9–1.3 s |
| gpt-5-mini | `top_k`, `temperature`, `top_p` dropped; effort `none` → `minimal` | 0.9–2.6 s |
| gpt-5.1 … gpt-5.6 | `top_k` dropped | 0.8–1.6 s |
| gpt-6-luna | `top_k` dropped | 1.0–1.4 s |

* GPT-5 and later (gpt-5.x, gpt-6-luna, ...) and o-series models start with `max_completion_tokens` instead of
  `max_tokens` and without `stop`, which they always reject.
* `reasoning_effort` is the main latency setting for reasoning models. Without it
  they reason by default (40–190 hidden tokens on a one-word line). A value a
  model doesn't support is replaced by the lowest one it lists.
* Hidden reasoning counts against the token limit, so when the effort isn't
  `none`/`minimal`, `reasoning_budget` (default 2048) is added to `max_tokens`.
  A reply cut off before any visible text reports which setting to change.

### Gemini (free tier)

Google's Gemini API has an OpenAI-compatible endpoint and a free tier. Create a
key in [Google AI Studio](https://aistudio.google.com/apikey).

```
api = https://generativelanguage.googleapis.com/v1beta/openai
model = gemini-3.5-flash-lite
api_key =                  ; or set GEMINI_API_KEY
reasoning_effort = none
```

The translator reads `GEMINI_API_KEY` for this server only. It never sends it
`LM_API_TOKEN` or `OPENAI_API_KEY`, nor the Gemini key to another server. The
launcher's *Check the server* does the same.

Gemini rejects `top_k`, which is dropped on the first line. Each model takes its
own reasoning efforts, and its errors don't list them: "Thinking level MINIMAL
is not supported for this model", or for `none` on a model that always thinks,
only "Request contains an invalid argument." The translator then tries the
lowest effort not yet refused (`none`, `minimal`, `low`, ...):

```
# adjusted request for gemini-3.5-flash-lite: top_k dropped, reasoning_effort -> minimal
```

Measured on the free tier in December 2026:

| Model | Reasoning efforts | One line |
|---|---|---|
| gemini-3.5-flash-lite | `minimal` (its default), `low`; not `none` | 0.6–0.8 s |
| gemini-3.6-flash | `none`, `minimal`, `low` | 14–60 s |
| gemini-3.8-flash | `none`; not `minimal` | about 55 s, or HTTP 503 "high demand" |
| gemma-4-31b-it | `minimal`; not `none` or `low` | median 22 s (3–70 s); 3 of 40 lines HTTP 503 |

* Use **gemini-3.5-flash-lite** for playing. On 7 anemoi lines it followed the
  profile's format rules (`Nii-san`, `"..."`, `...`), and the first line took
  1.3 s including the two refused requests. The Flash models' wait came from the
  free tier: with effort `none` they used no thinking tokens and still took
  almost a minute.
* **gemma-4-31b-it** translated 40 lines of anemoi's scene 4 about as well as
  the local Shisa 14B, a little more naturally in places ("Right, I was told
  to meet a girl around here...", "It's dangerous to stand there!"). It also
  wrote the heroine's real name where Mugi misremembers it (ふさ……わ…… became
  "Fusa... ba..."), and one line came back cut off. At a median 22 s a line it
  is too slow to play with on the free tier. It refuses `none` with "Thinking
  budget is not supported for this model" and `low` with "Thinking level is not
  supported for this model"; `minimal` turns its thinking off. Left thinking,
  it writes the thinking into the answer as `<thought>...</thought>`, which is
  removed with `<think>` blocks.
* Thinking counts against `max_tokens`. With 40 tokens and effort `high`, the
  reply was empty (`finish_reason: length`); a Flash model's default thinking
  took about 380 tokens on one line. So for a `gemini` model, as for OpenAI's
  reasoning models, `reasoning_budget` is added when the effort isn't
  `none`/`minimal`.
* The free tier limits requests per minute and per day, for each model and
  Google Cloud project. gemini-3.5-flash-lite allows 15 a minute: 40 lines
  sent back to back got HTTP 429 ("Quota exceeded ... Please retry in 9.9s")
  from the 19th on. Reading at a normal pace stays under it; cached lines
  cost nothing. Google may use free-tier prompts and answers to improve its
  products; the paid tier's aren't used.
* `gemini-2.5-flash` and `gemini-2.5-pro` answer new keys with HTTP 404.
* The model list names models `models/gemini-...`. The translator and launcher
  drop the `models/`; both forms work in requests.
