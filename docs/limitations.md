# Limitations

What applies to a single game is in [Supported games](games.md#notes).

* Text drawn outside the message window (images, movies, text objects) isn't
  captured.
* KiriKiri: speakers and choices are captured only through macros listed in
  `kag_name` / `kag_choice`. Choices made of KAG text links (`[link]…[endlink]`)
  arrive as text. A line already on screen when the hook is injected is
  skipped; capture starts with the next one. In games with scene files,
  `storage` is empty until the story moves to another file.
* The DLL stays loaded until the game exits. Restart the game to load a new
  build.
* Even a good model misreads some lines: puns, insults with imagery
  (トナカイ野郎, "reindeer jerk"), and some omitted subjects (先に行っているわ is
  "I'll go on ahead"). Clean-up can't fix those. Delete the game's file in
  `cache/` to have lines translated again after changing the model or profile.
