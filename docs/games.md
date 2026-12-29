# Supported games

| Game | Engine | Program | `-Game` | English |
|---|---|---|---|---|
| anemoi | [SiglusEngine](engines/siglusengine.md) 1.1.141.3 | `SiglusEngine.exe` | `anemoi` | translator |
| Summer Pockets Sunnyside Stories | [SiglusEngine](engines/siglusengine.md) 1.1.142.1 | `SiglusEngine.exe` | `spss` | translator |
| Re:LieF 〜親愛なるあなたへ〜 (Steam) | [KiriKiri Z](engines/kirikiri.md), KAG | `ReLieF.exe` | `relief` | translator |
| Senren＊Banka (Steam) | [KiriKiri Z](engines/kirikiri.md#scene-files), scene files | `SenrenBanka.exe` | `senren` | official, in the game |
| Riddle Joker (Steam) | [KiriKiri Z](engines/kirikiri.md#scene-files), scene files | `RiddleJoker.exe` | `riddlejoker` | official, in the game |
| OPPAI Academy: Big, Bouncy, Booby Babes! (Steam, adult) | [KiriKiri Z](engines/kirikiri.md#scene-files), scene files | `hmaho.exe` | `oppai` | official, in the game |
| Aokana - Four Rhythms Across the Blue (Steam, 1.22) | [Unity](engines/aokana.md) 2018.2 | `Aokana.exe` | `aokana` | official, in the overlay |
| Summer Pockets REFLECTION BLUE (Steam, 1.4.2.2) | [LUCA System](engines/luca.md), 64-bit | `SummerPocketsRB.exe` | `sprb` | official, in the overlay |
| 恋×シンアイ彼女 (Koi x Shin Ai Kanojo, DMM, 1.15.0.0) | [PAL](engines/pal.md) | `koikake.exe` | `koikake` | translator |

*Program* is the name for `vnhook-inject --name`, and *`-Game`* the option of
`tools\play-windows.cmd` (see [Getting started](getting-started.md#run)).
*English* is where the English comes from:

* **translator:** `vnhook-translate` translates each line into the overlay,
  with the game's profile, `profiles/<-Game name>.ini`.
* **official, in the overlay:** the game ships an English translation. The
  overlay shows it while the game shows Japanese, and the Japanese while the
  game shows English.
* **official, in the game:** the game can show both languages by itself, so
  there is no overlay.

vnlearn has a tutor profile for every game, and shows the official English
where there is one. All of them were tested on Windows; for macOS there is only
a script for anemoi under Wine, `tools/play-macos.sh`.

## Notes

* **Sunnyside Stories** has a different narrator in each story; its profile
  [names them](translation.md#several-narrators). The poems in the opening and
  the epilogue aren't captured.
* **OPPAI Academy:** the protagonist's speaker label is always the default
  name, even if you rename him. The quest screens aren't captured.
* **Summer Pockets REFLECTION BLUE** needs the
  [64-bit build](getting-started.md#64-bit-games). The opening narration and
  other text outside the message window aren't captured.
* **Koi x Shin Ai Kanojo:** on Windows set to a language other than Japanese,
  start it with `vnhook-inject --launch` (or `-Exe`), as it needs the hook
  before its first line ([why](engines/pal.md#locale)). It was tested with the
  game's own program, taken out of the DMM release's SoftDenchi launcher, not
  through that launcher.

## Other games

The hook recognizes engines, not titles, so other games may work:

* **SiglusEngine:** other versions are found by byte signatures.
* **KiriKiri:** games that run on KAG (set their macro names in `vnhook.ini`,
  see [KiriKiri](engines/kirikiri.md)) or play scene files. Without an
  official English, scene-file lines go to the translator; the overlay is
  untested there.
* **Unity, LUCA System, PAL:** the hooks look for the tested game's own code.
  Other games may share it, but none were tried.

If something doesn't work, `vnhook.log` says which hook failed. See also
[Limitations](limitations.md).
