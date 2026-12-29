// Direct3D 9 overlay: hooks IDirect3DDevice9::Present on the game's device
// (vtable slot), and before each present draws one textured quad holding the
// translation panel (overlay_panel.h).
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

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#include "frame_limit.h"
#include "log.h"
#include "overlay_panel.h"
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
constexpr int kMaxTables = 64;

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
    explicit Renderer(const OverlayStyle& s) : panel_(s) {}
    // `src` is Present's source rectangle: the part of the back buffer shown.
    void draw(IDirect3DDevice9* dev, const RECT* src);

private:
    bool upload(IDirect3DDevice9* dev);
    void render(IDirect3DDevice9* dev, IDirect3DSurface9* backbuffer, int x, int y);
    void release_texture();

    OverlayPanel panel_;
    bool uploaded_ = false;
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

void Renderer::draw(IDirect3DDevice9* dev, const RECT* src) {
    if (!panel_.poll()) return;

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
    if (dev != tex_device_) {
        release_texture();
        tex_device_ = dev;
    }
    if (panel_.layout(area.right - area.left, area.bottom - area.top)) {
        if (panel_.take_changed()) uploaded_ = false;
        if (uploaded_ || upload(dev)) render(dev, bb, area.left + panel_.x(), area.top + panel_.y());
    }
    bb->Release();
}

bool Renderer::upload(IDirect3DDevice9* dev) {
    const int pw = panel_.width(), ph = panel_.height();
    const std::vector<uint32_t>& pixels = panel_.pixels();
    const int need_w = pow2(pw), need_h = pow2(ph);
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
        if (y < ph) {
            std::memcpy(row, &pixels[static_cast<size_t>(y) * pw], static_cast<size_t>(pw) * 4);
            std::memset(row + pw * 4, 0, static_cast<size_t>(tw_ - pw) * 4);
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
        const int pw = panel_.width(), ph = panel_.height();
        const float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x0 + pw, y1 = y0 + ph;
        const float u = static_cast<float>(pw) / tw_, v = static_cast<float>(ph) / th_;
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

// Notes the vtable's own Present. A vtable that lost the hook keeps its first
// one: what stands there now may be another overlay's hook that calls ours.
bool remember_table(void** vt) {
    const int n = g_table_count.load();
    for (int i = 0; i < n; ++i) {
        if (g_tables[i].vtable == vt) return true;
    }
    if (n == kMaxTables) return false;
    g_tables[n] = {vt, reinterpret_cast<PresentFn>(vt[kPresentSlot])};
    g_table_count.store(n + 1, std::memory_order_release);
    return true;
}

// Patches Present in the vtable of whatever device the engine currently
// holds. Polls so that a recreated device is picked up too, and one whose
// vtable was restored: SiglusEngine games lose the hook that way many times in
// a session.
void attach_loop() {
    void* const hook = reinterpret_cast<void*>(&hooked_present);
    bool told_full = false;
    for (;;) {
        // The slot may be a field of a heap object (KiriKiri's draw device).
        auto* dev = plat::readable(g_slot, sizeof(void*))
                        ? static_cast<IDirect3DDevice9*>(*const_cast<void* const volatile*>(g_slot))
                        : nullptr;
        if (dev && plat::readable(dev, sizeof(void*))) {
            void** vt = *reinterpret_cast<void***>(dev);
            if (plat::readable(vt + kPresentSlot, sizeof(void*)) && vt[kPresentSlot] != hook) {
                const int known = g_table_count.load();
                if (remember_table(vt)) {
                    if (plat::patch_code(vt + kPresentSlot, &hook, sizeof(hook))) {
                        if (g_table_count.load() > known) log_line("overlay attached to the Direct3D 9 device");
                    } else {
                        log_line("overlay: cannot patch the device vtable");
                    }
                } else if (!told_full) {
                    told_full = true;
                    log_line("overlay: too many Direct3D devices");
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
