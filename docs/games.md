# Supported games

| Game | Engine | English |
|---|---|---|
| anemoi | SiglusEngine 1.1.141.3 | LLM translation in the overlay |
| Re:LieF 〜親愛なるあなたへ〜 (Steam) | KiriKiri Z 1.3.3.7 (KAG) | LLM translation in the overlay |
| Aokana - Four Rhythms Across the Blue (Steam) | Unity 2018.2 (Mono) | the game's official translation, in the overlay beside the Japanese |
| Senren＊Banka (Steam) | KiriKiri Z (Yuzusoft's scene files) | the game's official translation, which the game shows with the Japanese |
| Riddle Joker (Steam) | KiriKiri Z (Yuzusoft's scene files) | the same as Senren＊Banka |
| Summer Pockets REFLECTION BLUE (Steam) | LUCA System, 64-bit | the game's official translation, in the overlay beside the Japanese |
| 恋×シンアイ彼女 (Koi x Shin Ai Kanojo, DMM download) | AMUSE CRAFT's PAL | LLM translation in the overlay |

vnlearn works with all of them and has a game profile for each, so its tutor
knows the setting and the cast. Aokana, the Yuzusoft games, Summer Pockets
REFLECTION BLUE and Koi x Shin Ai Kanojo were tested on Windows only.

The hook recognizes engines, not titles, so other games may work too. Other
SiglusEngine builds are located by byte signatures. Other KiriKiri games work
if they run their scenario on KAG (set their macro names in `vnhook.ini`, see
[KiriKiri](engines/kirikiri.md)) or play Yuzusoft's scene files. The 64-bit
hook looks for Summer Pockets REFLECTION BLUE's code; other LUCA System games
may share it, but none were tried. The same goes for Koi x Shin Ai Kanojo's
code and other games on the PAL engine. If something doesn't, `vnhook.log`
says which hook failed; see also [Limitations](limitations.md).

## anemoi

Key/VISUAL ARTS. Start the game, then run `vnhook-inject` (it attaches to
`SiglusEngine.exe` by default) and `vnhook-translate`, which uses
`profiles/anemoi.ini` by default. `tools\play-windows.cmd -Game anemoi` does
it in one step for a running game, or one started with `-Exe PATH`;
`tools/play-macos.sh` starts it under Wine on macOS.
How the hook works: [SiglusEngine](engines/siglusengine.md).

## Re:LieF 〜親愛なるあなたへ〜

Steam app 1518770. `vnhook-inject --name ReLieF.exe`, then
`vnhook-translate --profile profiles/relief.ini`. `tools\play-windows.cmd`
starts it through Steam (it is the default game).
How the hook works: [KiriKiri](engines/kirikiri.md).

## Aokana - Four Rhythms Across the Blue

Steam app 1044620, version 1.22. The script holds the official English, so
there is no translator: `vnhook-inject --name Aokana.exe`, or
`tools\play-windows.cmd -Game aokana`. The overlay shows the English while
the game shows Japanese, and the Japanese while it shows English; the game's
**E** and **J** keys switch.
How the hook works: [Aokana](engines/aokana.md).

## Senren＊Banka and Riddle Joker

Yuzusoft's games, Steam apps 1144400 and 1277930. The game shows the
Japanese and the official English together (its main and sub text language),
so there is no overlay and no translator: the hook hands both to vnlearn.
`vnhook-inject --name SenrenBanka.exe` (or `RiddleJoker.exe`), or
`tools\play-windows.cmd -Game senren` (or `-Game riddlejoker`).
How the hook works: [KiriKiri](engines/kirikiri.md), "Yuzusoft's scene files".

## Summer Pockets REFLECTION BLUE

Key/VISUAL ARTS, Steam app 3418570, version 1.4.2.2. The game is 64-bit, so
it needs the 64-bit build (`build64`, see
[Getting started](getting-started.md#64-bit-games)). The script holds the
official English (and Chinese), so there is no translator: start the game,
then `build64\bin\Release\vnhook-inject --name SummerPocketsRB.exe`, or
`tools\play-windows.cmd -Game sprb`. As with Aokana, the overlay shows the
English while the game shows Japanese, and the Japanese while it shows
English; it follows the game's left+right click switch. The opening
narration and a few other lines outside the message window aren't captured
(see [Limitations](limitations.md)).
How the hook works: [Summer Pockets REFLECTION BLUE](engines/luca.md).

## Koi x Shin Ai Kanojo

恋×シンアイ彼女, Us:track, the DMM download edition (`koikake.exe` 1.15.0.0).
There is no official English, so lines go to the translator:
`vnhook-inject --launch D:\Games\koikake\koikake.exe`, then
`vnhook-translate --profile profiles/koikake.ini`; or
`tools\play-windows.cmd -Game koikake -Exe D:\Games\koikake\koikake.exe`.
On Windows set to a language other than Japanese the game crashes on its
first line by itself; the hook fixes that (no Locale Emulator needed), so
start the game through the injector, or inject it at the title screen. The
DMM release starts the game through SoftDenchi's launcher; vnhook was tested
on the game's own program, taken out of it (see
[Limitations](limitations.md)).
How the hook works: [Koi x Shin Ai Kanojo](engines/pal.md).
