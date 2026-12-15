# Wine, Linux and macOS

* The hook and injector use only documented kernel32/user32/gdi32/ws2_32 calls
  and the d3d9 COM interface. Wine implements these, and the overlay works with
  both wined3d and DXVK. Run `wine vnhook-inject.exe` in the game's prefix, or
  `wine vnhook-inject.exe --launch SiglusEngine.exe`.
* `vnhook-translate` and `vnhook-client` build natively on Linux and macOS
  (https:// needs libcurl; see [Hosted APIs](translation.md#hosted-apis-openai-and-others)). Wine maps Winsock to host sockets,
  so they reach the hook at `127.0.0.1:47100`, and LM Studio / llama.cpp on the
  host directly.
* Cross-compile the Windows parts with MinGW-w64:
  `cmake -B build-win32 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake`.
  The 64-bit hook for Summer Pockets REFLECTION BLUE was not tried under Wine,
  nor was Koi x Shin Ai Kanojo.
* `vnhook-launcher`, the [game library](launcher.md), builds natively too and
  runs the injector and the game through Wine: set the Wine program and prefix
  in Settings, or per game on its Game tab. Put the cross-compiled hook in an
  `x86/` folder next to it, or keep it in the checkout's `build-win32`, where
  it finds it. A Steam game that runs with Proton uses its own prefix
  (`steamapps/compatdata/<appid>/pfx`) and the wine of that Proton, read from
  the prefix's `config_info` (the Wine program in Settings would update the
  prefix to its own version). A Wine program set on the game's Game tab is
  used as is. The launcher was not yet tried on Linux or macOS.
* Under Wine on an Apple Silicon Mac, 32-bit games crash or hang at random:
  "page fault on read access to 00002DC1 at" an address in wow64cpu.dll, or
  "Exception frame is not in stack limits" (WineHQ bug 60494). When Wine
  switches to 64-bit code for a system call, Rosetta 2 sometimes keeps running
  in 32-bit mode. Writing to code that has already run and then calling
  FlushInstructionCache sets it off every time; CrossOver blames a race with
  Wine's signals for the rest. The hook fixes this in the
  game's own process as soon as it loads, before it writes any code, and the
  injector fixes its own process the same way. It changes Wine's switch to the
  one CrossOver uses (lcall in, lretq back) in that process only; the Wine
  prefix is left as it is. `vnhook.log` says `Rosetta 2 fix: applied`. It
  only applies under Wine on Rosetta 2, and only to wow64cpu.dll code it
  recognizes (checked against Wine 11.23); anything else is logged and left
  alone.
  `VNHOOK_ROSETTA_FIX=0` in the environment turns it off. A crash before the
  hook loads isn't covered: `vnhook-inject --launch` loads it once the game
  first waits for input.
* Install a font Wine can use for `overlay_font`, or set it to one you have
  (e.g. `DejaVu Sans`). GDI substitutes a fallback otherwise.
