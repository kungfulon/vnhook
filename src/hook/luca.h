// Summer Pockets REFLECTION BLUE (Steam): Prototype's LUCA System engine,
// 64-bit. Its script carries the Japanese, the official English and Chinese
// of every line, and the game shows one of them, so the hook hands out the
// Japanese with the English, and the overlay shows the language the game
// doesn't.
#pragma once

#include <functional>

#include "engine.h"
#include "overlay.h"

namespace vnhook {

class Broadcaster;

// Hooks the game on a background thread once Steam's DRM has unpacked its
// code, then calls `done` (on that thread) with the outcome. Events are
// published to `out`, which must outlive the process, and mirrored into
// overlay_model(). Call before out.serve(): it also watches the game's
// language setting from the server's tick.
void install_luca_hooks(Broadcaster& out, OfficialOverlay overlay, std::function<void(const InstallReport&)> done);

} // namespace vnhook
