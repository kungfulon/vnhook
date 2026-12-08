# Getting started

`vnhook.dll` runs inside the game; the translator and vnlearn connect to it:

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
their scenario on KAG (see [KiriKiri](engines/kirikiri.md)). If
something doesn't, `vnhook.log` says which hook failed.

## Build (Windows)

```
cmake -S . -B build -A Win32
cmake --build build --config Release
cd build\bin\Release
```

## Run

1. Put your LM Studio API token on the `api_key =` line of `vnhook-translate.ini`,
   or set `LM_API_TOKEN`. Leave it empty if LM Studio doesn't require auth.
   For a hosted API instead, see [Hosted APIs](translation.md#hosted-apis-openai-and-others).
2. Start the game, then `vnhook-inject` (attaches to the running `SiglusEngine.exe`).
   For a KiriKiri game, name its program: `vnhook-inject --name ReLieF.exe`.
3. Run `vnhook-translate`. Lines are translated as they appear. Press **F9** in
   the game to hide or show the panel.

For Aokana, `vnhook-inject --name Aokana.exe` is all it takes: the panel shows
the official English while the game shows Japanese, and the Japanese while it
shows English. The game's own **E** and **J** keys switch its language, and the
panel follows at once.

Senren＊Banka shows Japanese and English together by itself (its main and
sub text language), so there is no panel and no translator:
`vnhook-inject --name SenrenBanka.exe` and [vnlearn](vnlearn/guide.md) are all
it takes. Riddle Joker is the same, with `--name RiddleJoker.exe`.

The model and profile in `vnhook-translate.ini` default to
`shisa-v2.1-unphi4-14b-i1` (see [Model](translation.md#model)) and `profiles/anemoi.ini`. For
Re:LieF, set `profile = profiles/relief.ini` (or pass `--profile`). Rebuilding refreshes
`profiles/` but never overwrites your edited `.ini` files.

`tools\play-windows.cmd` does steps 2 and 3 and starts [vnlearn](vnlearn/guide.md).
It attaches to the running game, or starts Re:LieF through Steam, injects the
hook, and opens the vnlearn page (setting vnlearn up on first use). Then it
runs the translator with the game's profile in that window. Closing the game
stops the translator and vnlearn, and Ctrl-C stops them while the game keeps
running. Options: `-Game anemoi`, `-Game aokana`, `-Game senren`, `-Game riddlejoker` (the last three: no translator), `-Exe PATH` to launch a non-Steam game,
`-Model`, `-Config`, `-NoTranslator`, `-NoLearn`. Logs and transcripts go to
`%LOCALAPPDATA%\vnhook\logs`.

## What gets built

| Target | Platform | Purpose |
|---|---|---|
| `vnhook.dll` | Win32 x86 (Windows or Wine; Aokana and Yuzusoft's games tested on Windows only) | Hooks text, serves the feed, draws the in-game overlay |
| `vnhook-inject.exe` | Win32 x86 (Windows or Wine) | Loads the DLL into a running or newly launched game |
| `vnhook-translate` | Windows, Linux, macOS | Translates the feed with an OpenAI-compatible LLM |
| `vnhook-client` | Windows, Linux, macOS | Prints the raw feed (optionally to a file / clipboard) |
| `overlay-preview.exe` | Windows | Renders the overlay off-screen to a BMP, for style tweaks |
| `learn/` (vnlearn) | Python, any OS | Japanese study companion: furigana, dictionary, AI grammar tutor (Claude Code, Codex or an API key), vocabulary deck. See [vnlearn](vnlearn/guide.md) |
