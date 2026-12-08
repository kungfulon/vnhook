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
};

} // namespace vnhook
