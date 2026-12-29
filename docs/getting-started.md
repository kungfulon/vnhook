# Getting started

`vnhook.dll` runs inside the game; the translator and vnlearn connect to it:

```
the game ───────── vnhook.dll ──TCP 127.0.0.1:47100──  vnhook-translate ──HTTP(S)──  LM Studio
   (hooks text,        │  JSON lines both ways            (prompt, context,          or any OpenAI-
    draws overlay) ◀───┘                                    cache, glossary)          compatible API
```

[Supported games](games.md) lists the games vnhook was tested on and what other
games may work.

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

Most supported games are 32-bit. A 64-bit game (LUCA System) needs a 64-bit
`vnhook.dll` and `vnhook-inject`, from a second build tree:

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
2. Start the game, then run `vnhook-inject --name GAME.exe` with the game's
   program (`SiglusEngine.exe` if left out). `vnhook-inject --launch PATH`
   starts a game that isn't on Steam with the hook already in it.
3. Run `vnhook-translate --profile profiles/GAME.ini`. Lines are translated as
   they appear. Press **F9** in the game to hide or show the panel.

[Supported games](games.md) lists each game's program and profile. A game with
an official English needs no translator: skip steps 1 and 3. Its English
appears in the overlay or in the game itself, and in
[vnlearn](vnlearn/guide.md).

To avoid passing `--profile`, set `profile` in `vnhook-translate.ini`
(`profiles/anemoi.ini` by default); `model` is there too (see
[Model](translation.md#model)). Rebuilding refreshes `profiles/` but never
overwrites your edited `.ini` files.

`tools\play-windows.cmd -Game NAME` does steps 2 and 3 and starts
[vnlearn](vnlearn/guide.md). It attaches to the running game, or starts it
through Steam or from `-Exe PATH`, injects the hook, and opens the vnlearn page
(setting vnlearn up on first use). Then it runs the translator, if the game
needs one, in that window. Closing the game stops the translator and vnlearn,
and Ctrl-C stops them while the game keeps running. Other options: `-Model`,
`-Config`, `-NoTranslator`, `-NoLearn`. Logs and transcripts go to
`%LOCALAPPDATA%\vnhook\logs`.

## What gets built

| Target | Platform | Purpose |
|---|---|---|
| `vnhook.dll` | Win32 x86 (Windows or Wine), and x64 in the 64-bit build | Hooks text, serves the feed, draws the in-game overlay |
| `vnhook-launcher` | Windows, Linux, macOS | The [game library](launcher.md): adds Steam and other games, plays them with the hook, translator and vnlearn |
| `vnhook-inject.exe` | Win32 x86 (Windows or Wine), and x64 in the 64-bit build | Loads the DLL into a running or newly launched game |
| `vnhook-translate` | Windows, Linux, macOS | Translates the feed with an OpenAI-compatible LLM |
| `vnhook-client` | Windows, Linux, macOS | Prints the raw feed (optionally to a file / clipboard) |
| `overlay-preview.exe` | Windows | Renders the overlay off-screen to a BMP, for style tweaks |
| `learn/` (vnlearn) | Python, any OS | Japanese study companion: furigana, dictionary, AI grammar tutor (Claude Code, Codex or an API key), vocabulary deck. See [vnlearn](vnlearn/guide.md) |
