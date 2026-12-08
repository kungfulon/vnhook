// What an engine module reports once its hooks are in place.
#pragma once

#include <string>
#include <vector>

namespace vnhook {

struct InstallReport {
    std::string engine;                  // shown to clients, e.g. "SiglusEngine"
    std::vector<std::string> installed;  // ids of active hooks
    std::vector<std::string> errors;
    // Engine variable holding its IDirect3DDevice9*, for the overlay.
    void* const* d3d_device_slot = nullptr;
    // The game presents through DXGI (Direct3D 10/11, e.g. Unity).
    bool dxgi = false;
    // Where the overlay clears the game's message window and name plate
    // (overlay_y), used when vnhook.ini leaves it empty; 0 for the default.
    double overlay_y = 0;
};

} // namespace vnhook
