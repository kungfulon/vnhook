# Getting started

`vnhook.dll` runs inside the game; the translator and vnlearn connect to it:

```
SiglusEngine.exe ── vnhook.dll ──TCP 127.0.0.1:47100──  vnhook-translate ──HTTP(S)──  LM Studio
(or a KiriKiri game)
   (hooks text,        │  JSON lines both ways            (prompt, context,          or any OpenAI-
    draws overlay) ◀───┘                                    cache, glossary)          compatible API
```

[Supported games](games.md) lists the games vnhook was tested on, their engine
versions, and what other games may work.

The easy way to play is the [game library](launcher.md), `vnhook-launcher`:
build both trees below (or run `tools\package-windows.ps1`), start
`build64\bin\Release\vnhook-launcher.exe`, add your games and press PLAY. The
rest of this page is what it does for you, by hand.

## Build (Windows)

```
cmake -S . -B build -A Win32
cmake --build build --config Release
cd build\bin\Release
```

### 64-bit games

SiglusEngine, KiriKiri, Aokana and Koi x Shin Ai Kanojo are 32-bit. Summer
Pockets REFLECTION BLUE is 64-bit and needs a 64-bit `vnhook.dll` and
`vnhook-inject`, from a second build tree:

```
cmake -S . -B build64 -A x64
cmake --build build64 --config Release
```

Its `build64\bin\Release` has the same programs. Each `vnhook-inject` loads
its own `vnhook.dll`, and says so when the game has the other bitness (exit
code 3).

`vnhook-inject --help` lists its options. Besides choosing the process
(`--name`, `--pid`, `--launch`), `--wait` keeps looking until the game
appears, `--wait-window` waits until it shows a window (a Steam game's DRM has
unpacked it by then), `--attach-if-running` makes `--launch` attach to a game
that is already running, `--watch` stays until the game exits, and
`--config FILE` gives the hook settings to read over its `vnhook.ini` for this
run only.

## Run

1. Put your LM Studio API token on the `api_key =` line of `vnhook-translate.ini`,
   or set `LM_API_TOKEN`. Leave it empty if LM Studio doesn't require auth.
   For a hosted API instead, see [Hosted APIs](translation.md#hosted-apis-openai-and-others);
   [Gemini](translation.md#gemini-free-tier) has a free tier.
2. Start the game, then `vnhook-inject` (attaches to the running `SiglusEngine.exe`).
   For a KiriKiri game, name its program: `vnhook-inject --name ReLieF.exe`.
3. Run `vnhook-translate`. Lines are translated as they appear. Press **F9** in
   the game to hide or show the panel.

For Aokana, `vnhook-inject --name Aokana.exe` is all it takes: the panel shows
the official English while the game shows Japanese, and the Japanese while it
shows English. The game's own **E** and **J** keys switch its language, and the
panel follows at once. Summer Pockets REFLECTION BLUE works the same way, from
the 64-bit build: `build64\bin\Release\vnhook-inject --name SummerPocketsRB.exe`.

Senren＊Banka shows Japanese and English together by itself (its main and
sub text language), so there is no panel and no translator:
`vnhook-inject --name SenrenBanka.exe` and [vnlearn](vnlearn/guide.md) are all
it takes. Riddle Joker is the same, with `--name RiddleJoker.exe`, and so is
OPPAI Academy, with `--name hmaho.exe`.

Koi x Shin Ai Kanojo isn't on Steam: start it through the injector,
`vnhook-inject --launch D:\Games\koikake\koikake.exe`, then run
`vnhook-translate --profile profiles/koikake.ini`. On Windows set to a
language other than Japanese, the game needs the hook in place before its
first line (see [Supported games](games.md#koi-x-shin-ai-kanojo)).

The model and profile in `vnhook-translate.ini` default to
`shisa-v2.1-unphi4-14b-i1` (see [Model](translation.md#model)) and `profiles/anemoi.ini`. For
Re:LieF, set `profile = profiles/relief.ini`, for Summer Pockets Sunnyside
Stories `profiles/spss.ini`, and for Koi x Shin Ai Kanojo `profiles/koikake.ini` (or pass `--profile`). Rebuilding refreshes
`profiles/` but never overwrites your edited `.ini` files.

`tools\play-windows.cmd` does steps 2 and 3 and starts [vnlearn](vnlearn/guide.md).
It attaches to the running game, or starts Re:LieF through Steam, injects the
hook, and opens the vnlearn page (setting vnlearn up on first use). Then it
runs the translator with the game's profile in that window. Closing the game
stops the translator and vnlearn, and Ctrl-C stops them while the game keeps
running. Options: `-Game anemoi`, `-Game spss`, `-Game koikake` (with `-Exe PATH` unless it is running), `-Game aokana`, `-Game senren`, `-Game riddlejoker`, `-Game oppai`, `-Game sprb` (the last five: no translator; `sprb` uses `build64`), `-Exe PATH` to launch a non-Steam game,
`-Model`, `-Config`, `-NoTranslator`, `-NoLearn`. Logs and transcripts go to
`%LOCALAPPDATA%\vnhook\logs`.

## What gets built

| Target | Platform | Purpose |
|---|---|---|
| `vnhook.dll` | Win32 x86 (Windows or Wine; Aokana and Yuzusoft's games tested on Windows only), and x64 for Summer Pockets REFLECTION BLUE (tested on Windows only) | Hooks text, serves the feed, draws the in-game overlay |
| `vnhook-launcher` | Windows, Linux, macOS | The [game library](launcher.md): adds Steam and other games, plays them with the hook, translator and vnlearn |
| `vnhook-inject.exe` | Win32 x86 (Windows or Wine), and x64 in the 64-bit build | Loads the DLL into a running or newly launched game |
| `vnhook-translate` | Windows, Linux, macOS | Translates the feed with an OpenAI-compatible LLM |
| `vnhook-client` | Windows, Linux, macOS | Prints the raw feed (optionally to a file / clipboard) |
| `overlay-preview.exe` | Windows | Renders the overlay off-screen to a BMP, for style tweaks |
| `learn/` (vnlearn) | Python, any OS | Japanese study companion: furigana, dictionary, AI grammar tutor (Claude Code, Codex or an API key), vocabulary deck. See [vnlearn](vnlearn/guide.md) |
