# The game library (vnhook-launcher)

`vnhook-launcher` keeps your visual novels in one window and plays each with
vnhook: it starts the game (a Steam game through Steam), loads the hook into it,
and starts the translator and [vnlearn](vnlearn/guide.md) with that game's
settings. It replaces the command lines of [Getting started](getting-started.md)
and `tools/play-windows.ps1`, which still work.

It runs on Windows (Win32 and Direct3D 11) and on macOS and Linux (GLFW and
OpenGL 3), where the hook runs in the game's Wine prefix; see [Wine](wine.md).

## Adding games

* **Find games in Steam** lists the games installed in every Steam library
  folder, with their Steam artwork. *Only games vnhook was tested on* hides the
  rest; any other game on a supported engine can be added too.
* **Add a game on this computer** (or **+** in the sidebar) takes the game's
  program. The launcher reads whether it is 32- or 64-bit, guesses the engine
  from the game's files (`Scene.pck`, `*.xp3`, `UnityPlayer.dll`, `Pal.dll`,
  `SCRIPT.PAK`), and recognizes the [tested games](games.md) by their program.
  A program inside a Steam library is added as that Steam game.

A recognized game starts with what it needs: an official English means no
translator, and other games get their translation profile; each gets its
vnlearn tutor profile.

Right-click a game in the sidebar to play it, open its folder or remove it
(removing forgets it; nothing is deleted). Double-click plays it.

## Playing

**PLAY** does what each game needs:

| Start | What happens | Default for |
|---|---|---|
| The hook starts the program itself | `vnhook-inject --launch`, so the hook is in place before the game's first line (or it attaches if the game is already running) | games added from this computer |
| Start it, then attach to its window | The game is started (a Steam game through Steam), and the hook is loaded once its window shows: by then Steam's DRM has unpacked it | Steam games |

Some games need the hook from their first line; their page warns if they are
set to start any other way.

When the hook is in, the translator starts (unless the game has an official
English or you turned it off), with LibreTranslate first when it translates
with the one installed here, then vnlearn, once it is installed, unless it is
running already. Then vnlearn switches to the game's tutor profile.

**STOP** closes the translator and LibreTranslate; the game keeps running, so nothing
unsaved is lost. Closing the game ends the session by itself. Quitting the
launcher during a session asks first, then does the same as STOP. One game
plays at a time.

vnlearn isn't part of the session: once started, it keeps running after STOP
or after the game closes, until you quit the launcher, so its Dictionary page
and the game's lines stay at hand. See [vnlearn](#vnlearn) below.

While a game plays, your Discord profile can say so: see [Discord](#discord).

The **Log** tab shows what the launcher, the injector, the translator,
LibreTranslate and vnlearn print, and what the hook writes to its own
`vnhook.log` (next to the DLL) while the game plays; all of it is also
written to `logs/session-<game>-<time>.log` in the data folder. If
something doesn't start, the reason is there. Its search box (Ctrl+F, or
Cmd+F on a Mac) shows only the lines that contain the text, in any case,
with each match marked; *Copy* then copies just those lines, and Escape
empties the box.

## vnlearn

vnlearn runs from when something starts it until the launcher quits. Any of
these starts it:

* **A game.** PLAY starts it if it isn't running yet (Settings > vnlearn >
  *Start it with each game*, on by default; a game's vnlearn tab can say
  otherwise). The first time in a launcher run, its page opens in the browser
  (*Open its page*).
* **The launcher opening**, with Settings > vnlearn > *Start it when the
  launcher opens* (off by default). The page doesn't open then.
* **You, at any time.** Click *vnlearn* in the status bar (● running,
  ○ not), which also opens its page, or use *Start* in Settings > vnlearn or
  on a game's vnlearn tab. Those two places show its address and have a *Stop*
  button too.

A vnlearn already running on its port (started by hand, say) is used as it
is. The launcher doesn't close it.

To use a vnlearn that runs somewhere else, such as on another computer, put its
address in Settings > vnlearn > *Server* (`http://192.168.1.20:8765`). The
launcher then connects to it instead of starting its own, so vnlearn needn't be
installed here. For one on another computer:

1. There, start it with `python -m vnlearn --host 0.0.0.0`.
2. Here, set the game's Overlay tab > Connection > *Reachable from* to *The
   whole network*, so that vnlearn can read the game's lines, and allow the
   game through the firewall if Windows asks.

PLAY then selects the game's tutor profile there and tells it where the hook is
(a *Hook host* you set in that vnlearn yourself is kept). Neither side has a
password, so only do this on a network you trust.

What vnlearn prints goes to `logs/vnlearn-<time>.log`, and also to the
playing game's Log tab.

## Discord

While a game plays, the launcher shows it on your Discord profile (Rich
Presence): *Playing* and the game's title, and for how long. It is on for games that aren't on Steam, which have no presence of their
own; Steam games often show by themselves, so they don't unless their page
says so. Under Wine this is the only way Discord sees a game at all: the
launcher runs natively, beside Discord.

It needs the Discord app running on this computer (started before or after the
game; the launcher finds it within seconds), and talks to it through its local
`discord-ipc` socket (a named pipe on Windows); nothing goes over the network
from the launcher. Stopping, closing the game or quitting the launcher takes
the presence off.

* **Settings > Discord**: *Show what you play* turns it off for every game,
  and shows whether it is on Discord now. *Application id* is the Discord
  application it shows as (made at
  [discord.com/developers](https://discord.com/developers/applications)).
  One serves every game: Discord shows each game's title in place of the
  application's name.
* **A game's Game tab > Discord**: *Show on Discord* (automatic, always or
  never) and a *Picture*: an `https://` address of an image, which Discord
  crops to a square, or the name of an image uploaded to the application's
  *Rich Presence > Art Assets* (at least 512×512). Steam games use Steam's
  cover.

## Installing vnlearn

vnlearn is optional, and PLAY never installs it. To install it, use **Install
vnlearn...** in Settings > vnlearn, on a game's vnlearn tab, on the welcome
page, or by clicking *vnlearn* in the status bar. The dialog first looks for
Python 3.11 or newer: the one set in Settings, otherwise `python`, `py -3` or
`python3` from the PATH (`python3.15` to `python3.11`, `python3` and `python`
on macOS and Linux). [uv](https://docs.astral.sh/uv/), when it is installed,
does the work with that Python, or downloads one itself when there is none, so
uv alone is enough. If neither is there, it says so,
with how to get one: python.org (on Windows, tick *Add python.exe to PATH*),
`winget install Python.Python.3.13`, `brew install python@3.13`, or your
distribution's `python3` with its venv module. *Check again* looks once more,
and *Choose a Python...* takes one that isn't on the PATH.

Installing makes vnlearn's Python environment (`uv venv`, otherwise
`python -m venv`), installs its packages and downloads its dictionaries: about
360 MB in the data folder, and a few minutes, once. Nothing is installed
anywhere else. The dialog shows each step and what it prints, and the log goes
to `logs/vnlearn-install-<time>.log`. It can be hidden while it works (a strip
above the status bar keeps the progress) or stopped; installing again carries
on from the step that didn't finish. Once it is done, vnlearn starts with each
game, or from the status bar.

Choosing to install it is remembered until it is done. Until then, a strip
above the status bar says what it waits for (usually Python) on every page and
after each restart, and PLAY notes that the game starts without vnlearn. *Not
now* hides the strip until the launcher starts again; *Don't install it* drops
the choice (vnlearn can still be installed later from Settings).

From a source checkout, a `learn/.venv` set up by hand is used as it is, with
`learn/data`; installing then only adds what is missing there.

## Translating with LibreTranslate

Games without English are translated by a language model (LLM) server by
default: one you run, such as LM Studio, or an online API, such as
[Gemini's free tier](translation.md#gemini-free-tier). Without one,
[LibreTranslate](https://libretranslate.com) translates on this computer, free
and offline, with no GPU, account or key. It is rougher than a good model (see
[translation](translation.md#libretranslate)).

It is installed like vnlearn, only when you ask: **Install LibreTranslate...**
in Settings > Translation, on a game's Translation tab when it is the engine,
on the welcome page, or by clicking *LibreTranslate* in the status bar. The
same dialog looks for Python 3.11 or newer (or uv), then makes its environment,
installs `libretranslate` and downloads its Japanese and English models: about
620 MB in `libretranslate/` of the data folder, and its log in
`logs/libretranslate-install-<time>.log`. Its models and caches stay in that
folder too. Once it is installed, games translate with it.

**Settings > Translation > Engine** chooses between the language model and
LibreTranslate for every game; a game's Translation tab can choose otherwise.
With the installed LibreTranslate, PLAY starts it on port 8766 (Settings
changes it; one already running there is used) through
`libretranslate/vnhook-serve.py`, which keeps whole sentences
([why](translation.md#libretranslate)), and STOP closes it. It takes a
second or two to load its models, and the translator waits for it. *Server* in
Settings can name another LibreTranslate instead (e.g. one on another
computer, with its API key if it needs one); nothing is started then.

## A game's settings

Each game has its own settings, saved as you change them. A setting that
differs from the default is marked with a dot and has a reset button; the
default is what the installed `vnhook.ini` or `vnhook-translate.ini` says.

* **Game**: title, program and its arguments, how it starts, 32- or 64-bit
  (normally read from the program), the known game it is, a cover image (Steam
  games use Steam's), whether it shows on [Discord](#discord) and with which
  picture, and for Wine its Wine program and prefix.
* **Overlay**: the [panel](overlay.md) the hook draws (fonts, text size,
  width, position, opacity, the show/hide key, which language it shows), the
  frame limiter, KAG macro names for other KiriKiri games, the hook's port and
  whether other computers can connect to it.
  These go to `sessions/<game>.ini` in the data folder; the injector hands that
  file to the hook (`--config`), which reads it over its `vnhook.ini`. They
  apply the next time the game starts.
* **Translation**: whether the translator runs, its engine (a language model or
  LibreTranslate), the game's [profile](translation.md) (glossary and prompt),
  and the server, model, key, reasoning effort, context and sampling for this
  game alone. Transcripts of each session go to `logs/`.
* **vnlearn**: whether PLAY starts vnlearn, and the tutor profile it selects.
  It also shows whether vnlearn is running, with *Start*/*Stop*.

**Settings** (the gear) holds what all games share: where the hook, translator,
profiles and vnlearn are (found by themselves; see below), the default
translation engine, the language model's server, model and key,
LibreTranslate's installation, server and port, vnlearn's server and port, when it
starts and whether it opens its page, whether it is installed, the Python to install vnlearn and
LibreTranslate with, [Discord](#discord), and on macOS and Linux the Wine
program and prefix.
*Check the server* lists the models the server offers, or checks that a
LibreTranslate server translates Japanese to English.

## Where things are

The launcher finds its parts next to itself:

```
vnhook-launcher(.exe)  vnhook-translate(.exe)  vnhook-translate.ini
x86/   vnhook.dll  vnhook-inject.exe  vnhook.ini     the hook for 32-bit games
x64/   vnhook.dll  vnhook-inject.exe  vnhook.ini     the hook for 64-bit games
profiles/   learn/
```

Run from a source build, it uses `build\bin\<config>` (32-bit) and
`build64\bin\<config>` (64-bit) of the checkout, its `profiles/` and `learn/`
(with `learn/.venv` and `learn/data` when vnlearn was set up there). Each part
can be pointed elsewhere in Settings.

Your library and everything the launcher writes are in the data folder:

| | |
|---|---|
| Windows | `%LOCALAPPDATA%\vnhook` |
| macOS | `~/Library/Application Support/vnhook` |
| Linux | `$XDG_DATA_HOME/vnhook` (`~/.local/share/vnhook`) |

```
library.json     your games and settings
sessions/        each game's hook settings
logs/            session logs and translation transcripts
cache/           translation caches, one per game profile and engine (a source build keeps them next to vnhook-translate)
libretranslate/  LibreTranslate's Python environment (venv/), models (share/), caches and vnhook-serve.py
vnlearn/venv     vnlearn's Python environment
vnlearn/data     vnlearn's dictionaries, history and settings
```

Command line: `--data DIR` uses another data folder, `--play ID` starts the
game with that id (`library.json`) as the launcher opens.

## Building

The launcher is built with the rest (`VNHOOK_BUILD_LAUNCHER`, on by default).
Configuring downloads [Dear ImGui](https://github.com/ocornut/imgui) 1.93.1,
[stb_image](https://github.com/nothings/stb) and, on macOS and Linux,
[GLFW](https://www.glfw.org/) 3.4, each checked against a SHA-256. To build
offline, point `FETCHCONTENT_SOURCE_DIR_IMGUI` (and `_GLFW`) at local copies,
or turn the launcher off with `-DVNHOOK_BUILD_LAUNCHER=OFF`.
`-DVNHOOK_LAUNCHER_WINDOW=glfw` builds the GLFW window on Windows too.

On Linux, GLFW needs the X11 or Wayland development packages (Debian/Ubuntu:
`libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
libwayland-dev libxkbcommon-dev`) and OpenGL (`libgl-dev`).

### A package to hand out (Windows)

```
powershell -ExecutionPolicy Bypass -File tools\package-windows.ps1
```

builds both trees (configuring `build` and `build64` if needed) and installs
them into `dist\vnhook-<version>-windows` and a `.zip` of it: the 64-bit
launcher and translator, the hook for both bitnesses in `x86\` and `x64\`, the
profiles, vnlearn's sources, a `README.txt` and the licenses. Nothing else is
needed on the player's computer; vnlearn, which is optional, needs Python. `cmake --install` does
the same by hand (the 32-bit tree with `--component hook`).
