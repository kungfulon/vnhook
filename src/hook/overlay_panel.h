// The panel every overlay renderer draws: overlay_model() rasterised with GDI
// into a premultiplied-alpha bitmap, redone only when the content or the
// screen size changes. Also owns the show/hide hotkey. Used from the thread
// that presents frames.
#pragma once

#include <cstdint>
#include <vector>

#include "overlay.h"

namespace vnhook {

class OverlayPanel {
public:
    explicit OverlayPanel(const OverlayStyle& s) : style_(s) {}

    // Once per frame: polls the hotkey and the model. False when there is
    // nothing to draw (hidden, or no content).
    bool poll();
    // Lays the panel out on a presented area of w x h pixels, rasterising it
    // again if needed. False if there is no bitmap.
    bool layout(int w, int h);
    // True once after the bitmap changed, so the renderer uploads it again.
    bool take_changed();

    // Premultiplied A8R8G8B8 (BGRA in memory), width() * height(), top-down.
    const std::vector<uint32_t>& pixels() const { return pixels_; }
    int width() const { return pw_; }
    int height() const { return ph_; }
    // Top-left corner of the panel within the presented area.
    int x() const { return x_; }
    int y() const { return y_; }

private:
    bool toggle_pressed();
    void rasterize();

    OverlayStyle style_;
    bool visible_ = true;
    bool key_down_ = false;
    uint64_t version_ = 0;
    OverlayContent content_;
    bool dirty_ = true;
    bool changed_ = false;
    int screen_w_ = 0, screen_h_ = 0;
    std::vector<uint32_t> pixels_;
    int pw_ = 0, ph_ = 0;
    int x_ = 0, y_ = 0;
};

} // namespace vnhook
