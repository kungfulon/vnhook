# How the KiriKiri hook works

Found on `ReLieF.exe` (KiriKiri Z 1.3.3.7, behind Steam's DRM stub, so the code
is read from memory rather than from the file). The game's own scripts are in
plain `data.xp3` / `japanese.xp3` archives.

* KiriKiri games run their scenario on **KAG**, a framework written in TJS (the
  engine's script language) that ships with each game. The `KAGParser` plugin
  expands macros and turns each scenario line into tags. The conductor hands
  each tag to a function in `kag.tagHandlers`. Text is drawn one character per
  `ch` tag, and a message ends with a click wait (`[l]` or `[p]`).
* Speakers and choices are up to the game. Re:LieF shows a name *image* for
  `@name src=日向子` and draws choice buttons for `@choice label="賛成"`, so
  neither appears as text. While a macro's tags run, the conductor's
  `macroParams` holds that call's arguments, so the hook reads them there.
* vnhook doesn't patch engine code. It finds the core's plugin interface, the
  `iTVPFunctionExporter` that the core passes to each plugin's `V2Link`.
  The core's call to `V2Link` follows its `GetProcAddress(…, "V2Link")`, so
  the hook searches for that string, then a `push` of an object whose vtable
  points into code. Through the interface it resolves `TVPExecuteScript` and
  `TJSCreateNativeClassMethod` by their plugin-ABI names. It defines a native
  function `vnhook_emit()` and runs a script (in `src/hook/kirikiri.cpp`) on
  the game's main thread. That thread owns the `TVPMainWindow` window, which
  vnhook subclasses to get a call onto it.
* The script wraps `ch`/`graph`/`hch`/`ruby`/`r`/`l`/`p`/`cm`/`ct`/`er` and the
  main conductor's `onTag`, and forwards events. A `ch` that returns -5 or -3
  wasn't drawn yet and will run again, so it isn't counted. Only text on the
  front page counts, and only from the scenario, not a menu. Saves don't
  change: they store the conductor's state and macros, not the handlers.
* The first character of a message comes with the rest of its scenario line
  (`curLineStr` from `curPos`). `KagText` (`src/hook/kag_text.*`) parses it
  (`[rb text=…]` becomes `base《reading》`; emphasis dots are dropped), so the
  whole line is published before it has finished typing out. At the click wait
  it checks the drawn text and sends an `update` if it differs.
* The overlay uses the draw device behind `kag.drawDevice.interface`. Its
  `IDirect3DDevice9*` field is the pointer whose vtable has 119 executable
  entries and that answers `QueryInterface(IID_IDirect3DDevice9)` (+0x44 on
  this build). KiriKiri Z renders into a desktop-sized back buffer and presents
  only the window-sized corner of it, so the panel is laid out in `Present`'s
  source rectangle.

Other KAG games need only their macro names, set in `vnhook.ini` as
`macro:attribute` lists (`none` turns one off). The defaults match Re:LieF:

```
kag_name   = name:src
kag_noname = noname
kag_choice = choice:label choice3:label choice4:label
```
