# How the Unity hook works

Read from `Assembly-CSharp.dll` of Aokana's Steam version (Unity 2018.2, legacy
Mono runtime, 32-bit). NekoNyan's engine runs its own script format, and every
line of the script (`scripts/merge/*.bs5` in the game's `.dat` archives) holds
all four languages, separated by `␂` (U+2402) in the order of the language
setting:

```
␂【Girl】：...I need to go now.␂【女の子】：「……そろそろ、行かなきゃ」␂【女孩】：「……我差不多该走了」␂…
```

* `ScriptAokana.DoText` splits off the speakers and calls
  `UIAdv.ShowText(text, name, updateonly)` with both still multilingual. The
  message window shows the part for `EngineMain.lang`. Lines restored from the
  history or a save arrive the same way. A menu shows its prompt through
  `ShowText`, then calls `AdvChoice.ShowMenu(List<string>[] options per
  language, menu id)`.
* vnhook finds both methods through Mono's embedding API (`mono_class_from_name`,
  `mono_class_get_method_from_name`), has the JIT compile them if the game hasn't
  run them yet (`mono_compile_method`), and hooks their entries: the first
  instructions of the prologue (`push ebp / mov ebp, esp / push ebx …`) move
  into a stub that calls vnhook first. Every argument of a Mono method is on
  the stack. All of this runs on the game's main thread, the only one that
  calls those methods, through the `UnityWndClass` window.
* Strings are read directly (length at +8, UTF-16 at +12, checked against the
  runtime's string class), as are `List<string>` (its `_items` and `_size`
  fields) and arrays. The script position (`ScriptAokana.scrName` and
  `scrExecLine`) becomes `storage` and `line`.
* The text is cleaned the same way whether it came from the script or from the
  history: `\n` escapes become line breaks, and rich-text tags (`<i>`,
  `<color=…>`, `<T 0>`, which joins two speakers' lines) are dropped.
* The overlay hooks `IDXGISwapChain::Present`. It finds it through a
  throwaway swap chain on a hidden window, then hooks the function's entry, not
  the vtable. Steam's overlay hooks the function the vtable names whenever a
  swap chain is created; had the vtable pointed at vnhook, Steam would have
  wrapped vnhook while vnhook called into Steam, and every frame recursed until
  the stack overflowed. The entry usually holds a `jmp` from Steam's or
  Discord's overlay already; the stub runs vnhook's drawing and then takes the
  same jump. The panel is drawn with two small shaders compiled at run time
  (`D3DCompiler_47.dll`), and the Direct3D 11 state it touches is restored
  afterwards.

A newer vnhook copy injected into the same game repoints the earlier copy's
text hooks at itself, and its `Present` hook too, unless another overlay hooked
`Present` in between (then both copies draw).
