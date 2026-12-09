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
* Install a font Wine can use for `overlay_font`, or set it to one you have
  (e.g. `DejaVu Sans`). GDI substitutes a fallback otherwise.
