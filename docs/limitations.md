# Limitations

* Text drawn other ways (images, movies, custom object strings) isn't captured.
* KiriKiri: speakers and choices are captured only through macros listed in
  `kag_name` / `kag_choice`. Choices made of KAG text links (`[link]…[endlink]`)
  arrive as text. A line already on screen when the hook is injected is
  skipped; capture starts with the next one.
* The DLL stays loaded until the game exits. Restart the game to load a new
  build.
* Senren＊Banka and Riddle Joker: only the Steam versions on Windows were
  tested. Other Yuzusoft games with scene files should work the same way; without an
  official English their lines go to the translator, and the overlay on
  their draw device is untested. Injected in the middle of a scene, the hook
  sends an empty `storage` until the story moves to another scene file.
* OPPAI Academy: only the Steam version on Windows was tested. The speaker
  label for the protagonist is always the default name, even if you rename him.
* Aokana: only the Steam version (Unity, Mono, Direct3D 11) on Windows was
  tested. Other Unity games are detected as Unity, and then report that
  Aokana's script classes are missing.
* Summer Pockets REFLECTION BLUE: only the Steam version 1.4.2.2 on Windows
  was tested, with the 64-bit build; that build hooks no other engine. Lines
  that don't go through the message window aren't captured: the opening
  narration ("Long ago."), the notices of a title earned and other text the
  script only puts in the backlog (226 lines). Menus list every option, also
  one the game hides until a condition is met. Lines come with `scene` and
  `line` -1.
* Summer Pockets Sunnyside Stories: only 1.1.142.1 on Windows was tested. The
  poem that opens the first story and the one in the epilogue (about a dozen
  lines each) are drawn as text objects outside the message window and aren't
  captured.
* Koi x Shin Ai Kanojo: only the DMM download edition on Windows was tested,
  with the game's program taken out of its SoftDenchi launcher. Started
  through the launcher, the game runs as a second process that the launcher
  extracts; that is untested. Lines come with `scene` -1 and `line` the
  message's number in the game's string table. On a system that isn't set to
  Japanese the hook must be in the game before its first line (see
  [the engine notes](engines/pal.md#locale)), and the window title stays
  garbled.
* Even the 14B misreads some lines: puns (馬だけに), insults with imagery
  (トナカイ野郎, "reindeer jerk"), and some omitted subjects (先に行っているわ is
  "I'll go on ahead"). Clean-up can't fix those. Delete `cache/anemoi.jsonl`
  to have lines translated again after changing the model or profile.
