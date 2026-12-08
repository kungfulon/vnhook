// SiglusEngine-specific hook points.
#pragma once

#include "engine.h"

namespace vnhook {

class Broadcaster;

// Locates the engine's message routines by signature and hooks them. Events
// are published to `out`, which must outlive the process, and mirrored into
// overlay_model().
InstallReport install_siglus_hooks(Broadcaster& out);

} // namespace vnhook
