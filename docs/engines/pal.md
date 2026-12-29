# How the PAL hook works

Read from Koi x Shin Ai Kanojo's DMM download edition: `koikake.exe` 1.15.0.0
(built 2015-09-04) and `Pal.dll` 1.10.0.0, AMUSE CRAFT's PAL engine, 32-bit,
Direct3D 9. The DMM release wraps the game in SoftDenchi's launcher, which
extracts the real program and runs it; vnhook was tested on that program, taken
out of the wrapper and saved as `koikake.exe`.

`data.pac` holds `SCRIPT.SRC`, the compiled scenario, and `TEXT.DAT`, every
string the scenario uses: `[u32 number][Shift-JIS text\0]`, 61,679 entries,
encrypted on disk. A script command passes a string as its byte offset into
the decrypted table, and one routine copies it out:
`fetch_text(dst, text_list, offset, size)`.

* The message commands (`text`, `text_w`, `text_a`, `text_wa`) fetch the
  speaker and the line, expand the variables in it, draw it and record it in
  the backlog: `backlog_add(backlog, string, kind)`, with kind 4 to begin an
  entry, 1 for the speaker (none for narration), 2 for the line, 3 for its
  voice file and 5 to end it. vnhook hooks `backlog_add` and sends a line when
  its entry ends, so every message comes once, whole, with its speaker, after
  the engine has filled in its variables.
* A few lines (6 in the script) are drawn in pieces, with a pause between:
  `set_history` records the whole line in the backlog first, then `_text_n`
  and `text_cat` draw the pieces while the backlog is switched off (its
  second field is non-zero), as does the script command that redraws the
  message window. vnhook skips entries recorded while it is off, so these give
  no extra lines. Loading a save runs the line's command again, so the loaded
  line is sent again.
* `line` is the message's number in `TEXT.DAT`, stable across playthroughs;
  vnhook takes it from the last string fetched before the line reaches the
  backlog. `scene` is -1.
* The `select` command fetches the text of each option it shows from one
  call site. vnhook hooks `fetch_text` and takes the strings fetched from
  there as options, and the command's entry starts a new menu. Menus hide
  options already chosen (where to go next, whom to talk to); only the
  options shown are sent.
* The text is cleaned by `pal_text.h`. A reading (`<rREADING>base</r>`) goes
  inline as `base《reading》`. Size (`<sN>…</s>`), colour
  (`<c#RRGGBB#RRGGBB>…</c>`), `<center>` and `<reset>` are dropped, and `<br>`
  becomes a line break. `%0`–`%9` draw glyphs from an extra font image; the
  script uses only `%0`, a heart, which becomes ♥.
* The functions are found by their code from the sixth byte on, so a newer
  vnhook copy still finds what an older one hooked, and takes over its stubs.

## Locale

`Pal.dll` walks the text it draws with its C runtime's `_mbsnextc`, which
follows the code page for programs that aren't Unicode. On Windows set to a
language other than Japanese, that splits Shift-JIS characters, and the game
crashes (division by zero in `Pal.dll`) on the first line it draws. Once
`Pal.dll` has started, vnhook calls `_setmbcp(932)` in the C runtime of
`Pal.dll` and in that of the game (both are linked in statically, Visual C++
2013), so the game runs without Locale Emulator or a change of system
locale. The fix has to come before the first line: start the game through
`vnhook-inject --launch` (or the play script's `-Exe`), or inject it at the
title screen. The window title, set before the hook loads, stays garbled.
`Pal.dll` creates its fonts with the Shift-JIS character set, so system fonts
work.

## Overlay

`Pal.dll`'s system object (a global) starts with the renderer, which holds
the Direct3D 9 device. vnhook finds the global in the code that presents a
frame, waits for the renderer, and hands the device's address to the D3D9
overlay, which hooks `Present` in its vtable. The panel's bottom edge sits at
0.72 of the screen height, just above the name plate.

## Checked

Every string the script shows as a line, a speaker or an option (61,149) is
left with no markup by the cleaner. In the game, from a new start: the first
676 lines arrived in the script's order with their speakers and numbers, then
about 5,200 more along one route matched the script by number, across 18
menus (1 to 9 options, one hiding options already taken), a line drawn in
pieces, a quick load, the backlog screen (which sends nothing), the overlay
and takeover by a newer copy.
