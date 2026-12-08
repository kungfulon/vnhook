// Draws overlay_model() into the game's frames. One implementation per
// graphics API: SiglusEngine and KiriKiri Z use Direct3D 9 (overlay_d3d9.cpp),
// Unity games Direct3D 11 (overlay_dxgi.cpp).
#pragma once

#include <cstddef>
#include <string>

#include "overlay.h"

namespace vnhook {

// `device_slot` is the address of the engine variable holding its
// IDirect3DDevice9*. The renderer attaches once the device exists and
// re-attaches if the engine recreates it. It draws the panel when
// style.enabled, and paces presents to `frame_limit` fps when non-zero.
bool start_overlay_renderer(void* const* device_slot, const OverlayStyle& style, int frame_limit, std::string& err);

// For games that present through DXGI: hooks IDXGISwapChain::Present and
// draws on the swap chains of Direct3D 11 devices. Same options as above.
bool start_dxgi_overlay_renderer(const OverlayStyle& style, int frame_limit, std::string& err);

// Address of the IDirect3DDevice9* field within the first `size` bytes of an
// engine object, or nullptr. Run on the thread that uses the device.
void* const* find_d3d9_device_field(const void* object, size_t size);

} // namespace vnhook
