// Direct3D 9 overlay: hooks IDirect3DDevice9::Present on the game's device
// (vtable slot), and before each present draws one textured quad holding the
// translation panel. Text is rasterised with GDI into a premultiplied-alpha
// texture whenever the content changes.
//
// Works on Microsoft's d3d9 and on Wine's wined3d / DXVK, which all expose
// the same COM vtable.
#include "overlay_renderer.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>
#include <mmsystem.h>  // timeBeginPeriod

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>

#include "../common/utf.h"
#include "frame_limit.h"
#include "log.h"
#include "platform.h"

#if defined(__GNUC__)
#  define VNHOOK_ALIGN_STACK __attribute__((force_align_arg_pointer))
#else
#  define VNHOOK_ALIGN_STACK
#endif

namespace vnhook {

namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
constexpr int kPresentSlot = 17;  // IDirect3DDevice9::Present
constexpr int kMaxTables = 8;

struct Rgb {
    float r, g, b;
};
constexpr Rgb kPanel{0.06f, 0.07f, 0.11f};
constexpr Rgb kNameColor{1.0f, 0.84f, 0.55f};
constexpr Rgb kTextColor{1.0f, 1.0f, 1.0f};
constexpr Rgb kChoiceColor{0.67f, 0.83f, 1.0f};

struct Vertex {
    float x, y, z, rhw, u, v;
};
constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_TEX1;

struct PatchedTable {
    void** vtable;
    PresentFn original;
};
PatchedTable g_tables[kMaxTables];
std::atomic<int> g_table_count{0};

void* const* g_slot = nullptr;
bool g_draw_panel = true;
// Only the game's render thread presents, so the pacer needs no locking.
FramePacer g_pacer;

class Renderer {
public:
    explicit Renderer(const OverlayStyle& s) : style_(s) {}
    // `src` is Present's source rectangle: the part of the back buffer shown.
    void draw(IDirect3DDevice9* dev, const RECT* src);

private:
    bool toggle_pressed();
    void rasterize();
    bool upload(IDirect3DDevice9* dev);
    void render(IDirect3DDevice9* dev, IDirect3DSurface9* backbuffer, int x, int y);
    void release_texture();

    OverlayStyle style_;
    bool visible_ = true;
    bool key_down_ = false;
    uint64_t version_ = 0;
    OverlayContent content_;
    bool dirty_ = true;
    bool uploaded_ = false;
    int screen_x_ = 0, screen_y_ = 0, screen_w_ = 0, screen_h_ = 0;  // presented area
    std::vector<uint32_t> pixels_;  // premultiplied A8R8G8B8
    int pw_ = 0, ph_ = 0;
    IDirect3DDevice9* tex_device_ = nullptr;
    IDirect3DTexture9* tex_ = nullptr;
    int tw_ = 0, th_ = 0;
};

Renderer* g_renderer = nullptr;

int pow2(int v) {
    int p = 1;
    while (p < v) p <<= 1;
    return p;
}

std::wstring wide(const std::string& utf8) {
    std::u16string w = utf8_to_utf16(utf8);
    return std::wstring(w.begin(), w.end());
}

bool Renderer::toggle_pressed() {
    if (!style_.toggle_key) return false;
    const bool down = (GetAsyncKeyState(style_.toggle_key) & 0x8000) != 0;
    const bool pressed = down && !key_down_;
    key_down_ = down;
    if (!pressed) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void Renderer::draw(IDirect3DDevice9* dev, const RECT* src) {
    if (toggle_pressed()) visible_ = !visible_;
    if (overlay_model().changed_since(version_, content_)) dirty_ = true;
    if (!visible_ || content_.empty()) return;

    IDirect3DSurface9* bb = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    D3DSURFACE_DESC desc;
    if (FAILED(bb->GetDesc(&desc))) {
        bb->Release();
        return;
    }
    // KiriKiri Z renders into a desktop-sized back buffer and presents only
    // the window-sized corner of it.
    RECT area{0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    if (src) IntersectRect(&area, &area, src);
    if (IsRectEmpty(&area)) area = {0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    screen_x_ = area.left;
    screen_y_ = area.top;
    if (area.right - area.left != screen_w_ || area.bottom - area.top != screen_h_) {
        screen_w_ = area.right - area.left;
        screen_h_ = area.bottom - area.top;
        dirty_ = true;
    }
    if (dev != tex_device_) {
        release_texture();
        tex_device_ = dev;
    }
    if (dirty_) {
        rasterize();
        dirty_ = false;
        uploaded_ = false;
    }
    if (pw_ > 0 && (uploaded_ || upload(dev))) {
        const int x = (screen_w_ - pw_) / 2;
        int y = static_cast<int>(std::lround(style_.y * screen_h_));
        if (style_.anchor_bottom) y -= ph_;
        y = std::max(0, std::min(y, screen_h_ - ph_));
        render(dev, bb, screen_x_ + x, screen_y_ + y);
    }
    bb->Release();
}

void Renderer::rasterize() {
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
    const std::wstring face = wide(style_.font);

    auto make_font = [&](int px, int weight) {
        return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, face.c_str());
    };
    HFONT body = make_font(font_px, FW_NORMAL);
    HFONT label = make_font(font_px * 17 / 20, FW_BOLD);

    std::vector<Block> blocks;
    if (!content_.name.empty()) blocks.push_back({wide(content_.name), label, kNameColor});
    if (!content_.text.empty()) blocks.push_back({wide(content_.text), body, kTextColor});
    for (size_t i = 0; i < content_.choices.size(); ++i) {
        const std::string& c = content_.choices[i];
        blocks.push_back({wide(std::to_string(i + 1) + ". " + (c.empty() ? "\xE2\x80\xA6" : c)), body, kChoiceColor});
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
    DeleteObject(body);
    DeleteObject(label);
    DeleteDC(dc);
}

bool Renderer::upload(IDirect3DDevice9* dev) {
    const int need_w = pow2(pw_), need_h = pow2(ph_);
    if (!tex_ || need_w > tw_ || need_h > th_) {
        release_texture();
        if (FAILED(dev->CreateTexture(need_w, need_h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex_, nullptr))) {
            tex_ = nullptr;
            return false;
        }
        tw_ = need_w;
        th_ = need_h;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(tex_->LockRect(0, &lr, nullptr, 0))) return false;
    for (int y = 0; y < th_; ++y) {
        auto* row = static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
        if (y < ph_) {
            std::memcpy(row, &pixels_[static_cast<size_t>(y) * pw_], static_cast<size_t>(pw_) * 4);
            std::memset(row + pw_ * 4, 0, static_cast<size_t>(tw_ - pw_) * 4);
        } else {
            std::memset(row, 0, static_cast<size_t>(tw_) * 4);
        }
    }
    tex_->UnlockRect(0);
    uploaded_ = true;
    return true;
}

void Renderer::render(IDirect3DDevice9* dev, IDirect3DSurface9* backbuffer, int x, int y) {
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;
    IDirect3DSurface9* old_rt = nullptr;
    dev->GetRenderTarget(0, &old_rt);
    dev->SetRenderTarget(0, backbuffer);  // also resets the viewport to the full back buffer

    if (SUCCEEDED(dev->BeginScene())) {
        dev->SetVertexShader(nullptr);
        dev->SetPixelShader(nullptr);
        dev->SetFVF(kFvf);
        dev->SetTexture(0, tex_);
        dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);  // premultiplied alpha
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

        // -0.5 aligns texels with pixels under D3D9's pixel-centre convention.
        const float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x0 + pw_, y1 = y0 + ph_;
        const float u = static_cast<float>(pw_) / tw_, v = static_cast<float>(ph_) / th_;
        const Vertex quad[4] = {
            {x0, y0, 0, 1, 0, 0}, {x1, y0, 0, 1, u, 0}, {x0, y1, 0, 1, 0, v}, {x1, y1, 0, 1, u, v}};
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
        dev->EndScene();
    }

    if (old_rt) {
        dev->SetRenderTarget(0, old_rt);
        old_rt->Release();
    }
    saved->Apply();
    saved->Release();
}

void Renderer::release_texture() {
    if (tex_) tex_->Release();
    tex_ = nullptr;
    tw_ = th_ = 0;
    uploaded_ = false;
}

PresentFn original_present(IDirect3DDevice9* dev) {
    void** vt = *reinterpret_cast<void***>(dev);
    const int n = g_table_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        if (g_tables[i].vtable == vt) return g_tables[i].original;
    }
    return nullptr;
}

// Waits `d`: sleeps most of it, then yields until the deadline, because a
// plain sleep can overshoot by a millisecond or more.
void wait_precisely(FramePacer::clock::duration d) {
    using namespace std::chrono;
    const auto deadline = FramePacer::clock::now() + d;
    if (d > milliseconds(2)) std::this_thread::sleep_for(d - milliseconds(1));
    while (FramePacer::clock::now() < deadline) std::this_thread::yield();
}

VNHOOK_ALIGN_STACK HRESULT STDMETHODCALLTYPE hooked_present(IDirect3DDevice9* dev, const RECT* src, const RECT* dst,
                                                            HWND wnd, const RGNDATA* dirty) {
    if (dev == *g_slot) {
        if (g_draw_panel) {
            try {
                g_renderer->draw(dev, src);
            } catch (...) {
            }
        }
        if (g_pacer.enabled()) wait_precisely(g_pacer.before_present(FramePacer::clock::now()));
    }
    PresentFn orig = original_present(dev);
    return orig ? orig(dev, src, dst, wnd, dirty) : D3DERR_INVALIDCALL;
}

// Patches Present in the vtable of whatever device the engine currently
// holds. Polls so that a recreated device is picked up too.
void attach_loop() {
    void* const hook = reinterpret_cast<void*>(&hooked_present);
    for (;;) {
        // The slot may be a field of a heap object (KiriKiri's draw device).
        auto* dev = plat::readable(g_slot, sizeof(void*))
                        ? static_cast<IDirect3DDevice9*>(*const_cast<void* const volatile*>(g_slot))
                        : nullptr;
        if (dev && plat::readable(dev, sizeof(void*))) {
            void** vt = *reinterpret_cast<void***>(dev);
            if (plat::readable(vt + kPresentSlot, sizeof(void*)) && vt[kPresentSlot] != hook) {
                const int n = g_table_count.load();
                if (n < kMaxTables) {
                    g_tables[n] = {vt, reinterpret_cast<PresentFn>(vt[kPresentSlot])};
                    g_table_count.store(n + 1, std::memory_order_release);
                    if (plat::patch_code(vt + kPresentSlot, &hook, sizeof(hook))) {
                        log_line("overlay attached to the Direct3D 9 device");
                    } else {
                        log_line("overlay: cannot patch the device vtable");
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

constexpr int kDeviceMethods = 119;  // IDirect3DDevice9
const GUID kIidDevice9 = {0xd0223b96, 0xbf7a, 0x43fd, {0x92, 0xbd, 0xa4, 0x3b, 0x0d, 0x82, 0xb9, 0xeb}};

// A COM object whose vtable is long enough to be a device. Read-only: a
// method of an unknown C++ object must not be called. Hooks such as Steam's
// overlay may move the vtable or some of its entries out of d3d9.dll.
bool may_be_device(const void* p) {
    if (!plat::readable(p, sizeof(void*))) return false;
    void* const* vt = *static_cast<void* const* const*>(p);
    if (!plat::readable(vt, kDeviceMethods * sizeof(void*))) return false;
    for (int i = 0; i < kDeviceMethods; ++i) {
        if (!plat::executable(vt[i])) return false;
    }
    return true;
}

} // namespace

void* const* find_d3d9_device_field(const void* object, size_t size) {
    if (!plat::readable(object, size)) return nullptr;
    auto* fields = static_cast<void* const*>(object);
    for (size_t i = 0; i < size / sizeof(void*); ++i) {
        if (!may_be_device(fields[i])) continue;
        // Textures and other d3d9 objects can pass the vtable test; only a
        // device answers to IDirect3DDevice9.
        auto* unknown = static_cast<IUnknown*>(fields[i]);
        void* dev = nullptr;
        if (SUCCEEDED(unknown->QueryInterface(kIidDevice9, &dev)) && dev) {
            static_cast<IUnknown*>(dev)->Release();
            return fields + i;
        }
    }
    return nullptr;
}

bool start_overlay_renderer(void* const* device_slot, const OverlayStyle& style, int frame_limit, std::string& err) {
    if (!device_slot) {
        err = "no Direct3D device location";
        return false;
    }
    g_slot = device_slot;
    g_draw_panel = style.enabled;
    g_pacer = FramePacer(frame_limit);
    // Windows' default timer resolution (~15.6 ms) would make every paced
    // frame sleep too long; 1 ms holds a 60 fps schedule.
    if (frame_limit > 0) timeBeginPeriod(1);
    g_renderer = new Renderer(style);
    std::thread(attach_loop).detach();
    return true;
}

} // namespace vnhook
