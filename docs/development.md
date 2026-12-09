# Development

## Source layout

```
src/common/     portable C++17: UTF-16/8, JSON, HTTP/1.1, sockets, signature scan, config
src/hook/       platform.h + platform_win32.cpp: the only OS interface of the hook
                callhook.*      x86 call-site and entry hooks (stubs emitted as bytes, no inline asm);
                                callhook_x64.cpp: the 64-bit entry hooks
                siglus.*        engine signatures and text/name/choice handlers
                kirikiri.*      KiriKiri: KAG script hook (TJS), events -> messages, Yuzusoft scene lines
                tjs.*           calls into KiriKiri's script engine via its plugin interface
                kag_text.*      rebuilds KAG messages from per-character events (portable)
                scn_text.*      undoes the markup of Yuzusoft's scene-file lines (portable)
                aokana.*        Aokana (Unity): text and choice hooks on its script engine
                aokana_text.*   splits its multilingual lines and undoes markup (portable)
                mono.*          Unity's Mono runtime through its embedding API
                luca.*          Summer Pockets REFLECTION BLUE (LUCA System, 64-bit): text and choice hooks
                luca_text.*     splits off its speakers and undoes markup (portable)
                pal.*           Koi x Shin Ai Kanojo (AMUSE CRAFT's PAL): backlog and choice hooks,
                                Shift-JIS fix for its C runtimes
                pal_text.*      undoes its markup (portable)
                overlay.*       what the panel shows (portable model + style)
                overlay_panel.* the panel rasterized with GDI, shared by the renderers
                overlay_d3d9.cpp  Direct3D 9 Present hook (SiglusEngine, KiriKiri, PAL)
                overlay_dxgi.cpp  DXGI Present hook, Direct3D 11 drawing (Unity, LUCA System)
                server.*, log.*, hook_main.*, dllmain.cpp
src/translate/  profile, LLM client (streaming SSE), output clean-up, cache, translator main
src/inject/     Win32 injector (CreateRemoteThread + LoadLibraryW)
profiles/       per-game prompt + glossary (anemoi.ini, relief.ini, koikake.ini; the games with an official English need none)
config/         default vnhook.ini / vnhook-translate.ini
```

## Tests

```
cmake --build build --config Release
ctest --test-dir build -C Release        # or run build\bin\Release\vnhook-tests.exe
```

The 32-bit build compiles the hook for SiglusEngine, KiriKiri, Aokana and PAL,
the 64-bit build (`build64`, `-A x64`) for Summer Pockets REFLECTION BLUE;
both run the portable tests. The call-site and entry stub tests run in a Windows
build of either bitness, each for its own stubs. vnlearn has its own tests;
see [vnlearn internals](vnlearn/internals.md).
