vnhook: read Japanese visual novels in the original
===================================================

Start vnhook-launcher.exe (vnhook-launcher on macOS and Linux).

1. Add your games. "Find games in Steam" lists the visual novels installed in
   Steam; "Add a game on this computer" takes the program (.exe) of any game.
2. Pick a game and press PLAY. vnhook starts it (a Steam game through Steam),
   loads the hook into it and, depending on the game, starts the translator and
   vnlearn. STOP closes the translator and vnlearn; the game keeps running.
3. Each game has its own settings: the panel drawn in the game (Overlay), the
   translation profile and model (Translation) and vnlearn's tutor profile.
   The gear button holds the settings every game shares.

Translation
  Games without an official English are translated by an LLM through an
  OpenAI-compatible API: set its server, model and key in Settings, or in
  vnhook-translate.ini next to the launcher.
  Without one, LibreTranslate translates on this computer, for free and without
  a GPU, though less well: "Install LibreTranslate..." in Settings or on the
  welcome page. Like vnlearn below, it needs Python 3.11 or newer (or uv), and
  about 620 MB. Once it is installed, PLAY starts it with each game; Settings >
  Translation > Engine switches between the two.

vnlearn (optional)
  vnlearn follows the game in your browser with furigana, a dictionary and an
  AI tutor. It isn't installed until you ask: "Install vnlearn..." in Settings,
  on a game's vnlearn tab or on the welcome page. It needs Python 3.11 or newer
  (https://www.python.org/downloads/ -- on Windows, tick "Add python.exe to
  PATH" -- or "winget install Python.Python.3.13"), or uv, and about 360 MB
  for its packages and dictionaries, which go in the data folder below. Until
  it is installed, games play without it.

Where things are
  Your library, logs, translation caches, LibreTranslate and vnlearn's data:
    Windows  %LOCALAPPDATA%\vnhook
    macOS    ~/Library/Application Support/vnhook
    Linux    ~/.local/share/vnhook
  x86\ and x64\    the hook for 32-bit and 64-bit games, with vnhook.ini
  profiles\        the translator's game profiles
  learn\           vnlearn
  licenses\        licenses of the libraries the launcher is built with

vnhook is free software under the GNU General Public License v3.0 (LICENSE).
