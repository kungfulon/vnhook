# Development

## Source layout

```
src/common/     portable C++17: UTF-16/8, JSON, HTTP/1.1, sockets, signature scan, config
src/hook/       platform.h + platform_win32.cpp: the only OS interface of the hook
                callhook.*      x86 call-site and entry hooks (stubs emitted as bytes, no inline asm)
                siglus.*        engine signatures and text/name/choice handlers
                kirikiri.*      KiriKiri: KAG script hook (TJS), events -> messages, Yuzusoft scene lines
                tjs.*           calls into KiriKiri's script engine via its plugin interface
                kag_text.*      rebuilds KAG messages from per-character events (portable)
                scn_text.*      undoes the markup of Yuzusoft's scene-file lines (portable)
                aokana.*        Aokana (Unity): text and choice hooks on its script engine
                aokana_text.*   splits its multilingual lines and undoes markup (portable)
                mono.*          Unity's Mono runtime through its embedding API
                overlay.*       what the panel shows (portable model + style)
                overlay_panel.* the panel rasterized with GDI, shared by the renderers
                overlay_d3d9.cpp  Direct3D 9 Present hook (SiglusEngine, KiriKiri)
                overlay_dxgi.cpp  DXGI Present hook, Direct3D 11 drawing (Unity)
                server.*, log.*, hook_main.*, dllmain.cpp
src/translate/  profile, LLM client (streaming SSE), output clean-up, cache, translator main
src/inject/     Win32 injector (CreateRemoteThread + LoadLibraryW)
profiles/       per-game prompt + glossary (anemoi.ini, relief.ini; Aokana and Senren＊Banka need none)
config/         default vnhook.ini / vnhook-translate.ini
```

## Tests

```
cmake --build build --config Release
ctest --test-dir build -C Release        # or run build\bin\Release\vnhook-tests.exe
```

The x86 hook tests (call-site and entry stubs) run only in a 32-bit Windows
build. vnlearn has its own tests; see [vnlearn internals](vnlearn/internals.md).
