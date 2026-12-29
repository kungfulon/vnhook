# How the SiglusEngine hook works

Found by static analysis of `SiglusEngine.exe` 1.1.141.3 (addresses for the
unrelocated image at 0x400000):

* `0x67E9C0` is the scene interpreter. Opcode `0x02` pushes string literals,
  decoded from `Scene.pck` with `XOR 0x7087*index`. Opcode `0x31` (text) calls
  the message window's `print` (`0x65A5B0`), and `0x32` (name) calls
  `set_name` (`0x659EF0`). `mwnd.*` script commands reach the same methods.
* Both pass their `std::wstring` to `0x659A80`, which expands name variables
  such as `＊Ａ` in place (thiscall, `ECX = std::wstring*`, no stack
  arguments). The selection builders (`0x65B4A0` for `sel`, `0x65B990` for
  `selbtn`) run each option through it too.
* The message window's `ruby` command (case 12 of its command handler,
  `0x553E80`) runs the reading through the same routine when it opens a
  furigana span (`0x554687`). A furigana line is printed as
  `print("愛に…男、")`, `ruby("ティアーズブラッド")`, `print("速川麦")`,
  `ruby()`.
* vnhook retargets those five `call 0x659A80` instructions to a generated stub:
  `push ecx / call original / pop ecx / pushfd / pushad / call handler / popad /
  popfd / ret`. The handler reads the MSVC `std::wstring` (16-byte SSO buffer,
  size, capacity) after expansion.
* The text signature also yields the global holding the scene number (`+0x340`)
  and read-flag line (`+0x344`). Next to it, `print` appends every piece to the
  message-so-far buffer (`+0x2FC`), which the message window clears on a new
  page. `MessageAssembler` (`src/hook/message.*`) compares that buffer with its
  own copy to tell a continuation from a new message, attaches readings, and
  publishes a message once it has been unchanged for 40 ms. The window procedure's `Present` call yields
  the device global (`0x4E2A090`) for the overlay.

The same signatures match 1.1.142.1 (Summer Pockets Sunnyside Stories) without
changes: the text call is at `0x6633B3`, name `0x662F60`, ruby `0x555687`,
choices `0x6642D2` and `0x664817`, all to expand at `0x6627F0`; the offsets of
the scene, line and buffer are the same. The scene number is the scene's index
in `Scene.pck`, whose header lists the scene names as plain UTF-16.

While a game runs, its Direct3D device's `Present` entry is put back to the
original now and then (nine times in the first minute of Sunnyside Stories), so
the overlay checks it twice a second and hooks it again.

Every hooked call must resolve to the same expand routine inside the game
image. This guards against false matches and double injection. To support
another build, find the `0x31`/`0x32` cases in the interpreter (search for the
`imul …, 7087h` string decoder) and update the patterns in
`src/hook/siglus.cpp`.
