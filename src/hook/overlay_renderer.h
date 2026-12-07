// Draws overlay_model() into the game's frames. One implementation per
// graphics API; SiglusEngine uses Direct3D 9 (overlay_d3d9.cpp).
#pragma once

#include <string>

#include "overlay.h"

namespace vnhook {

// `device_slot` is the address of the engine variable holding its
// IDirect3DDevice9*. The renderer attaches once the device exists and
// re-attaches if the engine recreates it. It draws the panel when
// style.enabled, and paces presents to `frame_limit` fps when non-zero.
bool start_overlay_renderer(void* const* device_slot, const OverlayStyle& style, int frame_limit, std::string& err);

} // namespace vnhook
