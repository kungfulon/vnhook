#include "overlay_panel.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "../common/utf.h"

namespace vnhook {

namespace {

struct Rgb {
    float r, g, b;
};
constexpr Rgb kPanel{0.06f, 0.07f, 0.11f};
constexpr Rgb kNameColor{1.0f, 0.84f, 0.55f};
constexpr Rgb kTextColor{1.0f, 1.0f, 1.0f};
constexpr Rgb kChoiceColor{0.67f, 0.83f, 1.0f};

std::wstring wide(const std::string& utf8) {
    std::u16string w = utf8_to_utf16(utf8);
    return std::wstring(w.begin(), w.end());
}

// Kana, kanji, and Japanese punctuation and full-width forms.
bool has_japanese(const std::wstring& s) {
    for (wchar_t c : s) {
        if ((c >= 0x3000 && c <= 0x30FF) || (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xFF00 && c <= 0xFFEF)) return true;
    }
    return false;
}

} // namespace

bool OverlayPanel::toggle_pressed() {
    if (!style_.toggle_key) return false;
    const bool down = (GetAsyncKeyState(style_.toggle_key) & 0x8000) != 0;
    const bool pressed = down && !key_down_;
    key_down_ = down;
    if (!pressed) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

bool OverlayPanel::poll() {
    if (toggle_pressed()) visible_ = !visible_;
    if (overlay_model().changed_since(version_, content_)) dirty_ = true;
    return visible_ && !content_.empty();
}

bool OverlayPanel::layout(int w, int h) {
    if (w != screen_w_ || h != screen_h_) {
        screen_w_ = w;
        screen_h_ = h;
        dirty_ = true;
    }
    if (dirty_) {
        rasterize();
        dirty_ = false;
        changed_ = true;
    }
    if (pw_ <= 0) return false;
    x_ = (screen_w_ - pw_) / 2;
    y_ = static_cast<int>(std::lround(style_.y * screen_h_));
    if (style_.anchor_bottom) y_ -= ph_;
    y_ = std::max(0, std::min(y_, screen_h_ - ph_));
    return true;
}

bool OverlayPanel::take_changed() {
    const bool c = changed_;
    changed_ = false;
    return c;
}

void OverlayPanel::rasterize() {
    struct Block {
        std::wstring text;
        HFONT font;
        Rgb color;
        int top = 0, height = 0;
    };
    const int font_px = std::max(10, static_cast<int>(std::lround(style_.font_size * screen_h_)));
    const int panel_w = std::max(120, static_cast<int>(std::lround(style_.width * screen_w_)));
    const int pad = std::max(4, font_px * 3 / 5);
    const int gap = std::max(2, font_px / 4);
    const int inner_w = panel_w - 2 * pad;
    const UINT flags = DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL;

    auto make_font = [&](const std::string& face, int px, int weight) {
        return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, wide(face).c_str());
    };
    // [Japanese][label]
    HFONT fonts[2][2] = {
        {make_font(style_.font, font_px, FW_NORMAL), make_font(style_.font, font_px * 17 / 20, FW_BOLD)},
        {make_font(style_.font_ja, font_px, FW_NORMAL), make_font(style_.font_ja, font_px * 17 / 20, FW_BOLD)}};
    auto block = [&](const std::string& utf8, bool label, const Rgb& color) {
        std::wstring text = wide(utf8);
        HFONT font = fonts[has_japanese(text) ? 1 : 0][label ? 1 : 0];
        return Block{std::move(text), font, color};
    };

    std::vector<Block> blocks;
    if (!content_.name.empty()) blocks.push_back(block(content_.name, true, kNameColor));
    if (!content_.text.empty()) blocks.push_back(block(content_.text, false, kTextColor));
    for (size_t i = 0; i < content_.choices.size(); ++i) {
        const std::string& c = content_.choices[i];
        blocks.push_back(block(std::to_string(i + 1) + ". " + (c.empty() ? "\xE2\x80\xA6" : c), false, kChoiceColor));
    }

    HDC dc = CreateCompatibleDC(nullptr);
    int y = pad;
    for (auto& b : blocks) {
        SelectObject(dc, b.font);
        RECT r{0, 0, inner_w, 0};
        DrawTextW(dc, b.text.c_str(), static_cast<int>(b.text.size()), &r, flags | DT_CALCRECT);
        b.top = y;
        b.height = r.bottom - r.top;
        y += b.height + gap;
    }
    const int panel_h = y - gap + pad;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = panel_w;
    bi.bmiHeader.biHeight = -panel_h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    pw_ = ph_ = 0;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(dc, bmp);
        std::memset(bits, 0, static_cast<size_t>(panel_w) * panel_h * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        for (const auto& b : blocks) {
            SelectObject(dc, b.font);
            RECT r{pad, b.top, pad + inner_w, b.top + b.height};
            DrawTextW(dc, b.text.c_str(), static_cast<int>(b.text.size()), &r, flags);
        }
        GdiFlush();

        // White-on-black grayscale text: any channel is the glyph coverage.
        const auto* src = static_cast<const uint32_t*>(bits);
        std::vector<float> cov(static_cast<size_t>(panel_w) * panel_h);
        for (size_t i = 0; i < cov.size(); ++i) {
            uint32_t p = src[i];
            cov[i] = static_cast<float>(std::max({(p >> 16) & 0xFF, (p >> 8) & 0xFF, p & 0xFF})) / 255.0f;
        }
        std::vector<Rgb> row_color(panel_h, kTextColor);
        for (const auto& b : blocks) {
            for (int r = b.top; r < std::min(panel_h, b.top + b.height); ++r) row_color[r] = b.color;
        }

        // Composite: rounded panel, then a soft drop shadow, then the text.
        pixels_.assign(cov.size(), 0);
        const float radius = static_cast<float>(pad);
        const int shadow = std::max(1, font_px / 14);
        const float bg_alpha = static_cast<float>(style_.opacity);
        for (int py = 0; py < panel_h; ++py) {
            for (int px = 0; px < panel_w; ++px) {
                const float cx = px + 0.5f, cy = py + 0.5f;
                const float dx = std::max({radius - cx, cx - (panel_w - radius), 0.0f});
                const float dy = std::max({radius - cy, cy - (panel_h - radius), 0.0f});
                const float edge = std::min(1.0f, std::max(0.0f, radius - std::sqrt(dx * dx + dy * dy) + 0.5f));
                float a = bg_alpha * (dx > 0 && dy > 0 ? edge : 1.0f);
                float r = kPanel.r * a, g = kPanel.g * a, bl = kPanel.b * a;

                const float s = (px >= shadow && py >= shadow)
                                    ? 0.85f * cov[static_cast<size_t>(py - shadow) * panel_w + (px - shadow)]
                                    : 0.0f;
                r *= 1 - s; g *= 1 - s; bl *= 1 - s;
                a = s + a * (1 - s);

                const float t = cov[static_cast<size_t>(py) * panel_w + px];
                const Rgb& c = row_color[py];
                r = c.r * t + r * (1 - t);
                g = c.g * t + g * (1 - t);
                bl = c.b * t + bl * (1 - t);
                a = t + a * (1 - t);

                auto byte = [](float v) { return static_cast<uint32_t>(std::lround(std::min(1.0f, v) * 255.0f)); };
                pixels_[static_cast<size_t>(py) * panel_w + px] =
                    (byte(a) << 24) | (byte(r) << 16) | (byte(g) << 8) | byte(bl);
            }
        }
        pw_ = panel_w;
        ph_ = panel_h;
        SelectObject(dc, old);
        DeleteObject(bmp);
    }
    for (auto& row : fonts) {
        for (HFONT f : row) DeleteObject(f);
    }
    DeleteDC(dc);
}

} // namespace vnhook
