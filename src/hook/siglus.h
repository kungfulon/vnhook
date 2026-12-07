// SiglusEngine-specific hook points.
#pragma once

#include <string>
#include <vector>

namespace vnhook {

class Broadcaster;

struct InstallReport {
    std::vector<std::string> installed;  // ids of active hooks
    std::vector<std::string> errors;
    // Engine variable holding its IDirect3DDevice9*, for the overlay.
    void* const* d3d_device_slot = nullptr;
};

// Locates the engine's message routines by signature and hooks them. Events
// are published to `out`, which must outlive the process, and mirrored into
// overlay_model().
InstallReport install_siglus_hooks(Broadcaster& out);

} // namespace vnhook
