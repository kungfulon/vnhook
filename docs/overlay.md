# In-game overlay

The hook finds the engine's `IDirect3DDevice9*` by signature and patches
`Present` in the device's vtable (for Aokana and Summer Pockets REFLECTION
BLUE, `IDXGISwapChain::Present`; see [Aokana](engines/aokana.md)). Before each frame is presented it draws one
textured quad: the panel, rasterized with GDI (anti-aliased, premultiplied
alpha) whenever the content changes. All device state is saved and restored
around it. The panel is cleared when a new line appears, and fills in when that
line's translation arrives. Translations for lines no longer on screen are
ignored.

Style is set in `vnhook.ini` next to the DLL (read at injection time):

```
overlay_font = Segoe UI
overlay_font_ja = Meiryo UI ; for Japanese text: …… mid-line, not on the baseline
overlay_font_size = 0.034   ; text height, fraction of screen height
overlay_width = 0.78
overlay_anchor = bottom     ; panel's bottom edge at overlay_y (or top edge with "top")
overlay_y =                 ; empty: above the game's message window and name plate
                            ; (0.70 anemoi, 0.65 Re:LieF, 0.67 Aokana,
                            ; 0.70 Summer Pockets REFLECTION BLUE
                            ; and Sunnyside Stories,
                            ; 0.72 Koi x Shin Ai Kanojo)
overlay_opacity = 0.75
overlay_toggle_key = F9     ; F1-F24, a letter/digit, 0x.., or none
overlay_language = auto     ; Aokana, Summer Pockets REFLECTION BLUE: the panel shows
                            ; the language the game doesn't (or en, ja)
overlay = 1                 ; 0 disables the overlay entirely
frame_limit = 0             ; cap frames per second (0 = off), see below
```

`vnhook.ini` is copied next to the DLL only once, so an older copy may still
set `overlay_y = 0.70`; empty it to get each game's own position.

`frame_limit` paces `Present` from the same hook. SiglusEngine syncs to the
display, so on a 120 Hz screen it draws about 100 frames a second of a mostly
still picture. Under Wine on an Apple Silicon Mac (Rosetta + wined3d) that
measured 210% CPU; `frame_limit = 60` held 59.9 fps at about 80%. Wine's
`csmt` setting (`HKCU\Software\Wine\Direct3D`, DWORD `csmt` = 0) alone brought
the uncapped game to 125%; with the cap it makes no measurable difference.

`overlay-preview out.bmp --bg frame.raw 1440 810 --ini vnhook.ini` renders the
overlay over a raw BGRA screenshot, so you can tune these without the game.
