// overlay-preview: renders the in-game overlay on an off-screen Direct3D 9
// device, through the same Present hook the game uses, and saves the frame as
// a BMP. For checking layout and style changes without running the game.
//
//   overlay-preview OUT.bmp [--bg RAW W H] [--ini vnhook.ini]
//
// RAW is a top-down BGRA dump of a game screenshot (W x H pixels).
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "../src/common/config.h"
#include "../src/hook/overlay.h"
#include "../src/hook/overlay_renderer.h"

using namespace vnhook;

namespace {

IDirect3DDevice9* g_device = nullptr;  // plays the engine's device variable

struct Vertex {
    float x, y, z, rhw, u, v;
};

bool save_bmp(const char* path, const uint8_t* bgra, int w, int h, int pitch) {
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = -h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + static_cast<DWORD>(w * h * 4);
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    f.write(reinterpret_cast<const char*>(&ih), sizeof(ih));
    for (int y = 0; y < h; ++y) f.write(reinterpret_cast<const char*>(bgra + static_cast<size_t>(y) * pitch), w * 4);
    return static_cast<bool>(f);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: overlay-preview OUT.bmp [--bg RAW W H] [--ini vnhook.ini]\n");
        return 2;
    }
    const char* out_path = argv[1];
    std::string bg_path, ini_path;
    int w = 1440, h = 810;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--bg") && i + 3 < argc) {
            bg_path = argv[++i];
            w = std::atoi(argv[++i]);
            h = std::atoi(argv[++i]);
        } else if (!std::strcmp(argv[i], "--ini") && i + 1 < argc) {
            ini_path = argv[++i];
        }
    }
    auto cfg = read_config_file(ini_path);
    OverlayStyle style =
        parse_overlay_style(cfg["overlay"], cfg["overlay_font"], cfg["overlay_font_ja"], cfg["overlay_font_size"],
                            cfg["overlay_width"], cfg["overlay_anchor"], cfg["overlay_y"], cfg["overlay_opacity"],
                            cfg["overlay_toggle_key"]);

    // A hidden window is enough for a windowed device.
    HWND wnd = CreateWindowExW(0, L"STATIC", L"overlay-preview", WS_OVERLAPPEDWINDOW, 0, 0, w, h, nullptr, nullptr,
                               nullptr, nullptr);
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;  // keeps the back buffer readable after Present
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = w;
    pp.BackBufferHeight = h;
    pp.hDeviceWindow = wnd;
    if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                         &pp, &g_device))) {
        std::fprintf(stderr, "cannot create a Direct3D 9 device\n");
        return 1;
    }

    IDirect3DTexture9* bg = nullptr;
    if (!bg_path.empty()) {
        std::ifstream f(bg_path, std::ios::binary);
        std::vector<char> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (raw.size() >= static_cast<size_t>(w) * h * 4 &&
            SUCCEEDED(g_device->CreateTexture(w, h, 1, 0, D3DFMT_X8R8G8B8, D3DPOOL_MANAGED, &bg, nullptr))) {
            D3DLOCKED_RECT lr;
            bg->LockRect(0, &lr, nullptr, 0);
            for (int y = 0; y < h; ++y)
                std::memcpy(static_cast<char*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch,
                            &raw[static_cast<size_t>(y) * w * 4], static_cast<size_t>(w) * 4);
            bg->UnlockRect(0);
        }
    }

    std::string err;
    if (!start_overlay_renderer(reinterpret_cast<void* const*>(&g_device), style, 0, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    OverlayModel& m = overlay_model();
    m.on_text(1);
    m.on_translation(1, "Rikka",
                     "\"There's a place in town that's like an after-school daycare. I look after the kids there and "
                     "help out with odd jobs.\"");
    if (cfg.count("preview_choices")) {
        m.on_choice(2, 0);
        m.on_choice(3, 1);
        m.on_translation(2, "", "Go to the observatory");
        m.on_translation(3, "", "Head back to the school");
    }

    // The renderer attaches to the device asynchronously; keep presenting.
    for (int frame = 0; frame < 60; ++frame) {
        g_device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(40, 60, 110), 1.0f, 0);
        if (bg && SUCCEEDED(g_device->BeginScene())) {
            const float x1 = w - 0.5f, y1 = h - 0.5f;
            const Vertex q[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {x1, -0.5f, 0, 1, 1, 0}, {-0.5f, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
            g_device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
            g_device->SetTexture(0, bg);
            g_device->SetRenderState(D3DRS_LIGHTING, FALSE);
            g_device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            g_device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vertex));
            g_device->EndScene();
        }
        g_device->Present(nullptr, nullptr, nullptr, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    IDirect3DSurface9* back = nullptr;
    IDirect3DSurface9* sys = nullptr;
    g_device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    g_device->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);
    if (!back || !sys || FAILED(g_device->GetRenderTargetData(back, sys))) {
        std::fprintf(stderr, "cannot read back the frame\n");
        return 1;
    }
    D3DLOCKED_RECT lr;
    sys->LockRect(&lr, nullptr, D3DLOCK_READONLY);
    bool ok = save_bmp(out_path, static_cast<const uint8_t*>(lr.pBits), w, h, lr.Pitch);
    sys->UnlockRect();
    std::printf("%s %s (%dx%d)\n", ok ? "saved" : "failed to save", out_path, w, h);
    return ok ? 0 : 1;
}
