# vnhook

Text hook and live translator for **SiglusEngine** and **KiriKiri** (KAG)
visual novels. A DLL loaded into the game captures every displayed line (with
its speaker) and choice. A
translator sends them to an LLM (local, or a hosted API such as OpenAI), and the
English appears **inside the game window**, drawn into the game's own Direct3D
frames, just above the message box.

For **Aokana - Four Rhythms Across the Blue** (Steam), whose script carries the
Japanese original and the official English, no translator is needed. The game
shows one language and the panel shows the other, so you can read the original
with the official translation beside it (see [Aokana](#how-the-aokana-hook-works)).

```
SiglusEngine.exe ── vnhook.dll ──TCP 127.0.0.1:47100──  vnhook-translate ──HTTP(S)──  LM Studio
(or a KiriKiri game)
   (hooks text,        │  JSON lines both ways            (prompt, context,          or any OpenAI-
    draws overlay) ◀───┘                                    cache, glossary)          compatible API
```

Built against SiglusEngine **1.1.141.3** (`anemoi`, Key/VISUAL ARTS), KiriKiri Z
**1.3.3.7** (`Re:LieF 〜親愛なるあなたへ〜`, Steam) and Unity **2018.2** with Mono
(`蒼の彼方のフォーリズム`, Steam version 1.22). Other SiglusEngine builds are
located by byte signatures and may work. Other KiriKiri games work if they run
their scenario on KAG (see [KiriKiri](#how-the-kirikiri-hook-works)). If
something doesn't, `vnhook.log` says which hook failed.

## Quick start (Windows)

```
cmake -S . -B build -A Win32
cmake --build build --config Release
cd build\bin\Release
```

1. Put your LM Studio API token on the `api_key =` line of `vnhook-translate.ini`,
   or set `LM_API_TOKEN`. Leave it empty if LM Studio doesn't require auth.
   For a hosted API instead, see [Hosted APIs](#hosted-apis-openai-and-others).
2. Start the game, then `vnhook-inject` (attaches to the running `SiglusEngine.exe`).
   For a KiriKiri game, name its program: `vnhook-inject --name ReLieF.exe`.
3. Run `vnhook-translate`. Lines are translated as they appear. Press **F9** in
   the game to hide or show the panel.

For Aokana, `vnhook-inject --name Aokana.exe` is all it takes: the panel shows
the official English while the game shows Japanese, and the Japanese while it
shows English. The game's own **E** and **J** keys switch its language, and the
panel follows at once.

The model and profile in `vnhook-translate.ini` default to
`shisa-v2.1-unphi4-14b-i1` (see Model below) and `profiles/anemoi.ini`. For
Re:LieF, set `profile = profiles/relief.ini` (or pass `--profile`). Rebuilding refreshes
`profiles/` but never overwrites your edited `.ini` files.

`tools\play-windows.cmd` does steps 2 and 3 and starts [vnlearn](learn/README.md).
It attaches to the running game, or starts Re:LieF through Steam, injects the
hook, and opens the vnlearn page (setting vnlearn up on first use). Then it
runs the translator with the game's profile in that window. Closing the game
stops the translator and vnlearn, and Ctrl-C stops them while the game keeps
running. Options: `-Game anemoi`, `-Game aokana` (no translator), `-Exe PATH` to launch a non-Steam game,
`-Model`, `-Config`, `-NoTranslator`, `-NoLearn`. Logs and transcripts go to
`%LOCALAPPDATA%\vnhook\logs`.

## Components

| Target | Platform | Purpose |
|---|---|---|
| `vnhook.dll` | Win32 x86 (Windows or Wine; Aokana tested on Windows only) | Hooks text, serves the feed, draws the in-game overlay |
| `vnhook-inject.exe` | Win32 x86 (Windows or Wine) | Loads the DLL into a running or newly launched game |
| `vnhook-translate` | Windows, Linux, macOS | Translates the feed with an OpenAI-compatible LLM |
| `vnhook-client` | Windows, Linux, macOS | Prints the raw feed (optionally to a file / clipboard) |
| `overlay-preview.exe` | Windows | Renders the overlay off-screen to a BMP, for style tweaks |
| `learn/` (vnlearn) | Python, any OS | Japanese study companion: furigana, dictionary, AI grammar tutor (Claude Code, Codex or an API key), vocabulary deck. See [learn/README.md](learn/README.md) |

```
src/common/     portable C++17: UTF-16/8, JSON, HTTP/1.1, sockets, signature scan, config
src/hook/       platform.h + platform_win32.cpp: the only OS interface of the hook
                callhook.*      x86 call-site and entry hooks (stubs emitted as bytes, no inline asm)
                siglus.*        engine signatures and text/name/choice handlers
                kirikiri.*      KiriKiri: KAG script hook (TJS), events -> messages
                tjs.*           calls into KiriKiri's script engine via its plugin interface
                kag_text.*      rebuilds KAG messages from per-character events (portable)
                aokana.*        Aokana (Unity): text and choice hooks on its script engine
                aokana_text.*   splits its multilingual lines and undoes markup (portable)
                mono.*          Unity's Mono runtime through its embedding API
                overlay.*       what the panel shows (portable model + style)
                overlay_panel.* the panel rasterized with GDI, shared by the renderers
                overlay_d3d9.cpp  Direct3D 9 Present hook (SiglusEngine, KiriKiri)
                overlay_dxgi.cpp  DXGI Present hook, Direct3D 11 drawing (Unity)
                server.*, log.*, hook_main.*, dllmain.cpp
src/translate/  profile, LLM client (streaming SSE), output clean-up, cache, translator main
src/inject/     Win32 injector (CreateRemoteThread + LoadLibraryW)
profiles/       per-game prompt + glossary (anemoi.ini, relief.ini; Aokana needs none)
config/         default vnhook.ini / vnhook-translate.ini
```

## Translation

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

### The system prompt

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

### Clean-up of model output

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

### Tuning

```
vnhook-translate --stdin --no-cache --verbose < lines.txt   # one 【tag】line per row, UTF-8
```

`--verbose` prints prompt/completion tokens, time to first token, total time,
and the raw model output whenever clean-up changed it. Use it to try profile or
sampling changes on a fixed scene.

Default sampling (`vnhook-translate.ini`): `temperature = 0.1`, `top_p = 0.8`,
`top_k = 20`. Higher temperatures produced more added notes.

### Model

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

Other options: `--model`, `--api`, `--profile`, `--context N`,
`--temperature`/`--top-p`/`--top-k`/`--repeat-penalty`, `--max-tokens N`,
`--reasoning-effort E`/`--reasoning-budget N`, `--out transcript.txt`,
`--clipboard`, `--no-overlay`. Any OpenAI-compatible server works (llama.cpp,
Ollama, vLLM).

### Hosted APIs (OpenAI and others)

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

## In-game overlay

The hook finds the engine's `IDirect3DDevice9*` by signature and patches
`Present` in the device's vtable (for Unity games, `IDXGISwapChain::Present`;
see [Aokana](#how-the-aokana-hook-works)). Before each frame is presented it draws one
textured quad: the panel, rasterized with GDI (anti-aliased, premultiplied
alpha) whenever the content changes. All device state is saved and restored
around it. The panel is cleared when a new line appears, and fills in when that
line's translation arrives. Translations for lines no longer on screen are
ignored.

Style is set in `vnhook.ini` next to the DLL (read at injection time):

```
overlay_font = Segoe UI
overlay_font_ja = Meiryo UI ; for Japanese text: …… mid-line, not on the baseline
overlay_font_size = 0.034   ; text height, fraction of screen height
overlay_width = 0.78
overlay_anchor = bottom     ; panel's bottom edge at overlay_y (or top edge with "top")
overlay_y =                 ; empty: above the game's message window and name plate
                            ; (0.70 anemoi, 0.65 Re:LieF, 0.67 Aokana)
overlay_opacity = 0.75
overlay_toggle_key = F9     ; F1-F24, a letter/digit, 0x.., or none
overlay_language = auto     ; Aokana: the panel shows the language the game doesn't
                            ; (or en, ja)
overlay = 1                 ; 0 disables the overlay entirely
frame_limit = 0             ; cap frames per second (0 = off), see below
```

`vnhook.ini` is copied next to the DLL only once, so an older copy may still
set `overlay_y = 0.70`; empty it to get each game's own position.

`frame_limit` paces `Present` from the same hook. SiglusEngine syncs to the
display, so on a 120 Hz screen it draws about 100 frames a second of a mostly
still picture. Under Wine on an Apple Silicon Mac (Rosetta + wined3d) that
measured 210% CPU; `frame_limit = 60` held 59.9 fps at about 80%. Wine's
`csmt` setting (`HKCU\Software\Wine\Direct3D`, DWORD `csmt` = 0) alone brought
the uncapped game to 125%; with the cap it makes no measurable difference.

`overlay-preview out.bmp --bg frame.raw 1440 810 --ini vnhook.ini` renders the
overlay over a raw BGRA screenshot, so you can tune these without the game.

## Wine

* The hook and injector use only documented kernel32/user32/gdi32/ws2_32 calls
  and the d3d9 COM interface. Wine implements these, and the overlay works with
  both wined3d and DXVK. Run `wine vnhook-inject.exe` in the game's prefix, or
  `wine vnhook-inject.exe --launch SiglusEngine.exe`.
* `vnhook-translate` and `vnhook-client` build natively on Linux and macOS
  (https:// needs libcurl; see Hosted APIs). Wine maps Winsock to host sockets,
  so they reach the hook at `127.0.0.1:47100`, and LM Studio / llama.cpp on the
  host directly.
* Cross-compile the Windows parts with MinGW-w64:
  `cmake -B build-win32 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake`.
* Install a font Wine can use for `overlay_font`, or set it to one you have
  (e.g. `DejaVu Sans`). GDI substitutes a fallback otherwise.

## Protocol (v2)

Newline-delimited JSON (UTF-8) over TCP.

Hook → clients:

```json
{"type":"hello","protocol":2,"engine":"SiglusEngine","module":"SiglusEngine.exe","hooks":["text@0x0105A643",...,"overlay"],"errors":[]}
{"type":"text","seq":12,"scene":3,"line":1094,"name":"六花","text":"「明日はさっそく行ってみようと思います」"}
{"type":"choice","seq":13,"index":0,"text":"..."}
{"type":"text","seq":10,"scene":-1,"line":1000,"storage":"ep01","name":"葵","text":"「あと５秒！　４、３、２、１……！」","official":{"lang":"en","name":"Aoi","text":"Five seconds left! Four, three, two, one...!"}}
```

Client → hook (shown in the overlay if `seq` is still on screen):

```json
{"type":"translation","seq":12,"name":"Rikka","text":"\"I think I'll head there tomorrow.\"","done":true}
```

* `text` is a whole message. Lines the engine prints in pieces are joined, and
  furigana appears inline after its base text: `速川麦《ティアーズブラッド》`.
* `"update":true` marks a later, longer version of the previous message, e.g.
  after an inline pause. It replaces that message rather than following it.
* `name` is the speaker set just before the line, or `""` for narration.
* `scene`/`line` identify the message (scene number and read-flag index) and
  are stable across playthroughs. They are `-1` if unavailable. KiriKiri has
  no scene numbers: there `scene` is `-1`, `line` is the line in the scenario
  file and `storage` names the file (`"storage":"script/1_5.ks"`).
* `index` counts options within one choice menu.
* `official` is the game's own translation, for games that ship one (Aokana):
  `text` and `name` stay Japanese, and `official` holds the English (`name`
  only on text lines). The hook shows it in the overlay itself, and
  `vnhook-translate` doesn't translate these lines again. It writes them to
  its transcript and keeps them as context.
* A client that connects mid-game first gets `hello`, then the last `text` line.

## How the SiglusEngine hook works

Found by static analysis of `SiglusEngine.exe` 1.1.141.3 (addresses for the
unrelocated image at 0x400000):

* `0x67E9C0` is the scene interpreter. Opcode `0x02` pushes string literals,
  decoded from `Scene.pck` with `XOR 0x7087*index`. Opcode `0x31` (text) calls
  the message window's `print` (`0x65A5B0`), and `0x32` (name) calls
  `set_name` (`0x659EF0`). `mwnd.*` script commands reach the same methods.
* Both pass their `std::wstring` to `0x659A80`, which expands name variables
  such as `＊Ａ` in place (thiscall, `ECX = std::wstring*`, no stack
  arguments). The selection builders (`0x65B4A0` for `sel`, `0x65B990` for
  `selbtn`) run each option through it too.
* The message window's `ruby` command (case 12 of its command handler,
  `0x553E80`) runs the reading through the same routine when it opens a
  furigana span (`0x554687`). A furigana line is printed as
  `print("愛に…男、")`, `ruby("ティアーズブラッド")`, `print("速川麦")`,
  `ruby()`.
* vnhook retargets those five `call 0x659A80` instructions to a generated stub:
  `push ecx / call original / pop ecx / pushfd / pushad / call handler / popad /
  popfd / ret`. The handler reads the MSVC `std::wstring` (16-byte SSO buffer,
  size, capacity) after expansion.
* The text signature also yields the global holding the scene number (`+0x340`)
  and read-flag line (`+0x344`). Next to it, `print` appends every piece to the
  message-so-far buffer (`+0x2FC`), which the message window clears on a new
  page. `MessageAssembler` (`src/hook/message.*`) compares that buffer with its
  own copy to tell a continuation from a new message, attaches readings, and
  publishes a message once it has been unchanged for 40 ms. The window procedure's `Present` call yields
  the device global (`0x4E2A090`) for the overlay.

Every hooked call must resolve to the same expand routine inside the game
image. This guards against false matches and double injection. To support
another build, find the `0x31`/`0x32` cases in the interpreter (search for the
`imul …, 7087h` string decoder) and update the patterns in
`src/hook/siglus.cpp`.

## How the KiriKiri hook works

Found on `ReLieF.exe` (KiriKiri Z 1.3.3.7, behind Steam's DRM stub, so the code
is read from memory rather than from the file). The game's own scripts are in
plain `data.xp3` / `japanese.xp3` archives.

* KiriKiri games run their scenario on **KAG**, a framework written in TJS (the
  engine's script language) that ships with each game. The `KAGParser` plugin
  expands macros and turns each scenario line into tags. The conductor hands
  each tag to a function in `kag.tagHandlers`. Text is drawn one character per
  `ch` tag, and a message ends with a click wait (`[l]` or `[p]`).
* Speakers and choices are up to the game. Re:LieF shows a name *image* for
  `@name src=日向子` and draws choice buttons for `@choice label="賛成"`, so
  neither appears as text. While a macro's tags run, the conductor's
  `macroParams` holds that call's arguments, so the hook reads them there.
* vnhook doesn't patch engine code. It finds the core's plugin interface, the
  `iTVPFunctionExporter` that the core passes to each plugin's `V2Link`.
  The core's call to `V2Link` follows its `GetProcAddress(…, "V2Link")`, so
  the hook searches for that string, then a `push` of an object whose vtable
  points into code. Through the interface it resolves `TVPExecuteScript` and
  `TJSCreateNativeClassMethod` by their plugin-ABI names. It defines a native
  function `vnhook_emit()` and runs a script (in `src/hook/kirikiri.cpp`) on
  the game's main thread. That thread owns the `TVPMainWindow` window, which
  vnhook subclasses to get a call onto it.
* The script wraps `ch`/`graph`/`hch`/`ruby`/`r`/`l`/`p`/`cm`/`ct`/`er` and the
  main conductor's `onTag`, and forwards events. A `ch` that returns -5 or -3
  wasn't drawn yet and will run again, so it isn't counted. Only text on the
  front page counts, and only from the scenario, not a menu. Saves don't
  change: they store the conductor's state and macros, not the handlers.
* The first character of a message comes with the rest of its scenario line
  (`curLineStr` from `curPos`). `KagText` (`src/hook/kag_text.*`) parses it
  (`[rb text=…]` becomes `base《reading》`; emphasis dots are dropped), so the
  whole line is published before it has finished typing out. At the click wait
  it checks the drawn text and sends an `update` if it differs.
* The overlay uses the draw device behind `kag.drawDevice.interface`. Its
  `IDirect3DDevice9*` field is the pointer whose vtable has 119 executable
  entries and that answers `QueryInterface(IID_IDirect3DDevice9)` (+0x44 on
  this build). KiriKiri Z renders into a desktop-sized back buffer and presents
  only the window-sized corner of it, so the panel is laid out in `Present`'s
  source rectangle.

Other KAG games need only their macro names, set in `vnhook.ini` as
`macro:attribute` lists (`none` turns one off). The defaults match Re:LieF:

```
kag_name   = name:src
kag_noname = noname
kag_choice = choice:label choice3:label choice4:label
```

## How the Aokana hook works

Read from `Assembly-CSharp.dll` of the Steam version (Unity 2018.2, legacy Mono
runtime, 32-bit). NekoNyan's engine runs its own script format, and every line
of the script (`scripts/merge/*.bs5` in the game's `.dat` archives) holds all
four languages, separated by `␂` (U+2402) in the order of the language setting:

```
␂【Girl】：...I need to go now.␂【女の子】：「……そろそろ、行かなきゃ」␂【女孩】：「……我差不多该走了」␂…
```

* `ScriptAokana.DoText` splits off the speakers and calls
  `UIAdv.ShowText(text, name, updateonly)` with both still multilingual. The
  message window shows the part for `EngineMain.lang`. Lines restored from the
  history or a save arrive the same way. A menu shows its prompt through
  `ShowText`, then calls `AdvChoice.ShowMenu(List<string>[] options per
  language, menu id)`.
* vnhook finds both methods through Mono's embedding API (`mono_class_from_name`,
  `mono_class_get_method_from_name`), has the JIT compile them if the game hasn't
  run them yet (`mono_compile_method`), and hooks their entries: the first
  instructions of the prologue (`push ebp / mov ebp, esp / push ebx …`) move
  into a stub that calls vnhook first. Every argument of a Mono method is on
  the stack. All of this runs on the game's main thread, the only one that
  calls those methods, through the `UnityWndClass` window.
* Strings are read directly (length at +8, UTF-16 at +12, checked against the
  runtime's string class), as are `List<string>` (its `_items` and `_size`
  fields) and arrays. The script position (`ScriptAokana.scrName` and
  `scrExecLine`) becomes `storage` and `line`.
* The text is cleaned the same way whether it came from the script or from the
  history: `\n` escapes become line breaks, and rich-text tags (`<i>`,
  `<color=…>`, `<T 0>`, which joins two speakers' lines) are dropped.
* The overlay hooks `IDXGISwapChain::Present`. It finds it through a
  throwaway swap chain on a hidden window, then hooks the function's entry, not
  the vtable. Steam's overlay hooks the function the vtable names whenever a
  swap chain is created; had the vtable pointed at vnhook, Steam would have
  wrapped vnhook while vnhook called into Steam, and every frame recursed until
  the stack overflowed. The entry usually holds a `jmp` from Steam's or
  Discord's overlay already; the stub runs vnhook's drawing and then takes the
  same jump. The panel is drawn with two small shaders compiled at run time
  (`D3DCompiler_47.dll`), and the Direct3D 11 state it touches is restored
  afterwards.

A newer vnhook copy injected into the same game repoints the earlier copy's
text hooks at itself, and its `Present` hook too, unless another overlay hooked
`Present` in between (then both copies draw).

## Limitations

* Text drawn other ways (images, movies, custom object strings) isn't captured.
* KiriKiri: speakers and choices are captured only through macros listed in
  `kag_name` / `kag_choice`. Choices made of KAG text links (`[link]…[endlink]`)
  arrive as text. A line already on screen when the hook is injected is
  skipped; capture starts with the next one.
* The DLL stays loaded until the game exits. Restart the game to load a new
  build.
* Aokana: only the Steam version (Unity, Mono, Direct3D 11) on Windows was
  tested. Other Unity games are detected as Unity, and then report that
  Aokana's script classes are missing.
* Even the 14B misreads some lines: puns (馬だけに), insults with imagery
  (トナカイ野郎, "reindeer jerk"), and some omitted subjects (先に行っているわ is
  "I'll go on ahead"). Clean-up can't fix those. Delete `cache/anemoi.jsonl`
  to have lines translated again after changing the model or profile.
