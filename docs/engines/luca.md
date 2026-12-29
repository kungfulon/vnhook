# How the LUCA System hook works

Read from Summer Pockets REFLECTION BLUE (Steam, 1.4.2.2): Prototype's LUCA
System engine, 64-bit, Direct3D 11. Steam's DRM keeps the program's code
encrypted on disk and decrypts it when the game starts, so the hook looks for
its signatures only once that is done.

`files/SCRIPT.PAK` holds the compiled scenario. Every MESSAGE instruction
(opcode `0x24`) carries its line three times: Japanese (UTF-16), English
(UTF-8) and Simplified Chinese (UTF-16). The speaker comes first, between at
signs:

```
@羽依里@「傷ついた渡り鳥といったところか」
@Hairi@❝A wounded migratory bird, I guess.❞
@羽依里@“大约是一只受了伤的候鸟吧。”
```

A SELECT (`0x28`) holds a choice menu, one string per language with the
options separated by `$d`.

* The interpreter reads a message's three strings into an array of string
  views and passes it to the message window's `show(window, views[3])`, which
  draws `views[language]`. `language` is a global: 0 Japanese, 1 English,
  2 Chinese. The settings and the left+right click switch change it. A view is
  40 bytes: begin, end (at the terminator), then an encoding byte (2 = UTF-8,
  anything else UTF-16). Lines restored when the game goes back to a choice
  pass through `show()` again.
* A menu's views go to the choice task, as the fifth argument of the function
  that opens it.
* vnhook finds both functions by their first instructions and hooks their
  entries. The x64 entry stub saves the registers, including XMM0-XMM5, calls
  vnhook, then runs the displaced instructions and jumps back. It sits within
  2 GB of the function, so a 5-byte `jmp rel32` reaches it. The signatures
  skip the first five bytes, so a newer vnhook copy still finds a function the
  older one hooked, and takes over its stub. The language global comes from
  the instruction in `show()` that indexes the array with it.
* The text is cleaned the same way for every language (`luca_text.h`).
  Readings (`$[base$/reading$]`, with `_` between the readings of each
  character) go inline as `base《reading》`. Emphasis dots (`$A4・・・`) and
  emphasis (`$[$b…$]`) leave the plain text. Size, colour, alignment and indent
  codes and script variables (`$(110)`) are dropped, and `$n` becomes a line
  break. When two speakers say a line together, it comes once, then `$d$w` and
  the line again for the second voice; vnhook keeps the first copy. The English
  quotes `❝❞` `❛❜` become `“”` `‘’`, and its small hyphen `﹣` a plain one. A
  menu option may start with the condition that shows it (`[(#6046),]`), which
  is dropped, so a menu lists every option, also one the game hides.
* The overlay shows the language the game doesn't (Japanese while it shows
  English or Chinese, English while it shows Japanese). The server's tick
  checks the language global, so the panel switches as soon as the player
  does. Like the [Unity](aokana.md) hook's, it hooks the entry of `IDXGISwapChain::Present`, which
  on 64-bit Windows usually starts with the Steam overlay's `jmp rel32`.

Checked against all 96,776 messages and 185 menus of the script: the cleaned
text has no markup left. Debug scripts whose English slot repeats the Japanese
get no official translation.

Text that is not a MESSAGE isn't captured: the opening narration ("Long
ago."), the notices of a title earned, and other lines that the LOG_BEGIN
instruction (`0x2b`, 226 in the script) only records in the backlog.
