// Koi x Shin Ai Kanojo (DMM download edition): AMUSE CRAFT's PAL engine,
// koikake.exe running the script and Pal.dll drawing with Direct3D 9. The
// game has no English, so its lines go to the translator.
#pragma once

#include <functional>

#include "engine.h"

namespace vnhook {

class Broadcaster;

// True when the host program is the PAL game this hook knows (its backlog
// routine is found by signature).
bool is_pal();

// Hooks the game on a background thread (Pal.dll may not be loaded yet),
// then calls `done` (on that thread) with the outcome. Also switches the C
// runtimes of the game and of Pal.dll to code page 932: on a system whose
// code page for non-Unicode programs isn't Japanese, Pal.dll otherwise
// crashes on the first line it draws. Events are published to `out`, which
// must outlive the process, and mirrored into overlay_model().
void install_pal_hooks(Broadcaster& out, std::function<void(const InstallReport&)> done);

} // namespace vnhook
