// DXGI overlay for Direct3D 11 games (Unity): hooks IDXGISwapChain::Present,
// and before each present draws the panel (overlay_panel.h) as one textured
// quad on the back buffer.
//
// The game's swap chain isn't known up front, but every swap chain DXGI makes
// shares one Present: the hook creates a throwaway device and swap chain on a
// hidden window to find it, and hooks its entry (callhook.h), ahead of the
// Steam and Discord overlays that usually hook it already. The vtable is left
// alone: Steam's overlay hooks whatever Present the vtable names whenever a
// swap chain is created, so a vtable pointing at our hook would make it wrap
// us while we call it, and every frame would recurse until the stack ran out.
//
// Shaders are compiled at run time with D3DCompiler_47.dll (part of Windows,
// and of Wine), so the hook links no Direct3D library. The pipeline state the
// draw touches is saved and restored around it, as Dear ImGui's Direct3D 11
// backend does.
#include "overlay_renderer.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <mmsystem.h>  // timeBeginPeriod

#include <string>
#include <vector>

#include "callhook.h"
#include "frame_limit.h"
#include "log.h"
#include "overlay_panel.h"

namespace vnhook {

namespace {

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                   UINT, UINT, ID3DBlob**, ID3DBlob**);
constexpr int kPresentSlot = 8;  // IDXGISwapChain::Present

bool g_draw_panel = true;
// Only the game's render thread presents, so the pacer needs no locking.
FramePacer g_pacer;

// A quad covering the viewport, which is set to the panel's rectangle; the
// texture has the panel's size, so point sampling maps texels to pixels.
const char kShader[] = R"(
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs_main(uint id : SV_VertexID) {
    V o;
    o.uv = float2(id & 1, id >> 1);
    o.pos = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1);
    return o;
}
Texture2D panel : register(t0);
SamplerState point_clamp : register(s0);
float4 ps_main(V v) : SV_Target { return panel.Sample(point_clamp, v.uv); }
)";

template <class T>
void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

CompileFn load_compiler() {
    for (const wchar_t* name : {L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll"}) {
        if (HMODULE m = LoadLibraryW(name)) {
            if (auto fn = reinterpret_cast<CompileFn>(GetProcAddress(m, "D3DCompile"))) return fn;
        }
    }
    return nullptr;
}

bool compile(const char* entry, const char* target, ID3DBlob** out) {
    static const CompileFn fn = load_compiler();
    if (!fn) {
        log_line("overlay: no Direct3D shader compiler (d3dcompiler_47.dll)");
        return false;
    }
    ID3DBlob* errors = nullptr;
    const HRESULT hr = fn(kShader, sizeof(kShader) - 1, "vnhook", nullptr, nullptr, entry, target, 0, 0, out, &errors);
    if (errors) {
        log_line(std::string("overlay: shader: ") + static_cast<const char*>(errors->GetBufferPointer()));
        errors->Release();
    }
    return SUCCEEDED(hr);
}

// Views of a typeless back buffer need a concrete format.
DXGI_FORMAT view_format(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}

// The pipeline state the draw changes, taken before it and put back after.
class SavedState {
public:
    explicit SavedState(ID3D11DeviceContext* ctx) : ctx_(ctx) {
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs_, &dsv_);
        ctx->RSGetScissorRects(&scissor_count_, scissors_);
        ctx->RSGetViewports(&viewport_count_, viewports_);
        ctx->RSGetState(&raster_);
        ctx->OMGetBlendState(&blend_, blend_factor_, &sample_mask_);
        ctx->OMGetDepthStencilState(&depth_, &stencil_ref_);
        ctx->PSGetShaderResources(0, 1, &srv_);
        ctx->PSGetSamplers(0, 1, &sampler_);
        ps_count_ = vs_count_ = gs_count_ = kInstances;
        ctx->PSGetShader(&ps_, ps_inst_, &ps_count_);
        ctx->VSGetShader(&vs_, vs_inst_, &vs_count_);
        ctx->GSGetShader(&gs_, gs_inst_, &gs_count_);
        ctx->HSGetShader(&hs_, nullptr, nullptr);
        ctx->DSGetShader(&ds_, nullptr, nullptr);
        ctx->IAGetPrimitiveTopology(&topology_);
        ctx->IAGetInputLayout(&layout_);
    }

    ~SavedState() {
        ctx_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs_, dsv_);
        ctx_->RSSetScissorRects(scissor_count_, scissors_);
        ctx_->RSSetViewports(viewport_count_, viewports_);
        ctx_->RSSetState(raster_);
        ctx_->OMSetBlendState(blend_, blend_factor_, sample_mask_);
        ctx_->OMSetDepthStencilState(depth_, stencil_ref_);
        ctx_->PSSetShaderResources(0, 1, &srv_);
        ctx_->PSSetSamplers(0, 1, &sampler_);
        ctx_->PSSetShader(ps_, ps_inst_, ps_count_);
        ctx_->VSSetShader(vs_, vs_inst_, vs_count_);
        ctx_->GSSetShader(gs_, gs_inst_, gs_count_);
        ctx_->HSSetShader(hs_, nullptr, 0);
        ctx_->DSSetShader(ds_, nullptr, 0);
        ctx_->IASetPrimitiveTopology(topology_);
        ctx_->IASetInputLayout(layout_);

        for (auto*& v : rtvs_) release(v);
        release(dsv_);
        release(raster_);
        release(blend_);
        release(depth_);
        release(srv_);
        release(sampler_);
        release(ps_);
        release(vs_);
        release(gs_);
        release(hs_);
        release(ds_);
        for (UINT i = 0; i < ps_count_; ++i) release(ps_inst_[i]);
        for (UINT i = 0; i < vs_count_; ++i) release(vs_inst_[i]);
        for (UINT i = 0; i < gs_count_; ++i) release(gs_inst_[i]);
        release(layout_);
    }

    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

private:
    static constexpr UINT kInstances = 256;
    static constexpr UINT kRects = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;

    ID3D11DeviceContext* ctx_;
    ID3D11RenderTargetView* rtvs_[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv_ = nullptr;
    UINT scissor_count_ = kRects, viewport_count_ = kRects;
    D3D11_RECT scissors_[kRects] = {};
    D3D11_VIEWPORT viewports_[kRects] = {};
    ID3D11RasterizerState* raster_ = nullptr;
    ID3D11BlendState* blend_ = nullptr;
    FLOAT blend_factor_[4] = {};
    UINT sample_mask_ = 0;
    ID3D11DepthStencilState* depth_ = nullptr;
    UINT stencil_ref_ = 0;
    ID3D11ShaderResourceView* srv_ = nullptr;
    ID3D11SamplerState* sampler_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11GeometryShader* gs_ = nullptr;
    ID3D11HullShader* hs_ = nullptr;
    ID3D11DomainShader* ds_ = nullptr;
    ID3D11ClassInstance* ps_inst_[kInstances] = {};
    ID3D11ClassInstance* vs_inst_[kInstances] = {};
    ID3D11ClassInstance* gs_inst_[kInstances] = {};
    UINT ps_count_ = 0, vs_count_ = 0, gs_count_ = 0;
    D3D11_PRIMITIVE_TOPOLOGY topology_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11InputLayout* layout_ = nullptr;
};

class Renderer {
public:
    explicit Renderer(const OverlayStyle& s) : panel_(s) {}
    void draw(IDXGISwapChain* sc);

private:
    bool init(ID3D11Device* dev);
    bool upload(ID3D11Device* dev, ID3D11DeviceContext* ctx);
    void render(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv);
    void release_all();

    OverlayPanel panel_;
    ID3D11Device* dev_ = nullptr;  // the device the resources below belong to
    bool usable_ = false;          // they could be created
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11SamplerState* sampler_ = nullptr;
    ID3D11BlendState* blend_ = nullptr;
    ID3D11RasterizerState* raster_ = nullptr;
    ID3D11DepthStencilState* depth_ = nullptr;
    ID3D11Texture2D* tex_ = nullptr;
    ID3D11ShaderResourceView* srv_ = nullptr;
    int tw_ = 0, th_ = 0;
    bool uploaded_ = false;
};

Renderer* g_renderer = nullptr;

bool Renderer::init(ID3D11Device* dev) {
    ID3DBlob* vsb = nullptr;
    ID3DBlob* psb = nullptr;
    bool ok = compile("vs_main", "vs_4_0", &vsb) && compile("ps_main", "ps_4_0", &psb) &&
              SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_)) &&
              SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_));
    release(vsb);
    release(psb);
    if (!ok) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;

    D3D11_BLEND_DESC bd{};
    auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = TRUE;
    rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;  // premultiplied alpha
    rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;

    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dd.StencilEnable = FALSE;

    return SUCCEEDED(dev->CreateSamplerState(&sd, &sampler_)) && SUCCEEDED(dev->CreateBlendState(&bd, &blend_)) &&
           SUCCEEDED(dev->CreateRasterizerState(&rd, &raster_)) &&
           SUCCEEDED(dev->CreateDepthStencilState(&dd, &depth_));
}

void Renderer::release_all() {
    release(vs_);
    release(ps_);
    release(sampler_);
    release(blend_);
    release(raster_);
    release(depth_);
    release(srv_);
    release(tex_);
    release(dev_);
    tw_ = th_ = 0;
    uploaded_ = false;
    usable_ = false;
}

bool Renderer::upload(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    const int w = panel_.width(), h = panel_.height();
    if (!tex_ || w != tw_ || h != th_) {
        release(srv_);
        release(tex_);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(w);
        td.Height = static_cast<UINT>(h);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex_)) ||
            FAILED(dev->CreateShaderResourceView(tex_, nullptr, &srv_))) {
            release(srv_);
            release(tex_);
            return false;
        }
        tw_ = w;
        th_ = h;
    }
    // The panel is BGRA; RGBA is the order every feature level can sample.
    const std::vector<uint32_t>& bgra = panel_.pixels();
    std::vector<uint32_t> rgba(bgra.size());
    for (size_t i = 0; i < bgra.size(); ++i) {
        const uint32_t p = bgra[i];
        rgba[i] = (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
    }
    ctx->UpdateSubresource(tex_, 0, nullptr, rgba.data(), static_cast<UINT>(w) * 4, 0);
    return true;
}

void Renderer::render(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv) {
    SavedState saved(ctx);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const D3D11_VIEWPORT vp{static_cast<float>(panel_.x()), static_cast<float>(panel_.y()),
                            static_cast<float>(panel_.width()), static_cast<float>(panel_.height()), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(raster_);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(vs_, nullptr, 0);
    ctx->PSSetShader(ps_, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &srv_);
    ctx->PSSetSamplers(0, 1, &sampler_);
    const FLOAT factor[4] = {0, 0, 0, 0};
    ctx->OMSetBlendState(blend_, factor, 0xFFFFFFFF);
    ctx->OMSetDepthStencilState(depth_, 0);
    ctx->Draw(4, 0);
}

void Renderer::draw(IDXGISwapChain* sc) {
    if (!panel_.poll()) return;
    ID3D11Device* dev = nullptr;
    // Direct3D 10 and 12 swap chains have no Direct3D 11 device.
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return;
    if (dev != dev_) {
        release_all();
        dev_ = dev;
        dev_->AddRef();
        usable_ = init(dev);
        log_line(usable_ ? "overlay attached to the Direct3D 11 device"
                         : "overlay: cannot set up drawing on the Direct3D 11 device");
    }
    ID3D11Texture2D* bb = nullptr;
    if (usable_ && SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
        D3D11_TEXTURE2D_DESC desc;
        bb->GetDesc(&desc);
        if (panel_.layout(static_cast<int>(desc.Width), static_cast<int>(desc.Height))) {
            ID3D11DeviceContext* ctx = nullptr;
            dev->GetImmediateContext(&ctx);
            if (panel_.take_changed()) uploaded_ = false;
            if (!uploaded_) uploaded_ = upload(dev, ctx);
            // A view per frame: holding one would keep the buffer alive
            // through the game's ResizeBuffers, which then fails.
            D3D11_RENDER_TARGET_VIEW_DESC rd{};
            rd.Format = view_format(desc.Format);
            rd.ViewDimension = desc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS
                                                         : D3D11_RTV_DIMENSION_TEXTURE2D;
            ID3D11RenderTargetView* rtv = nullptr;
            if (uploaded_ && SUCCEEDED(dev->CreateRenderTargetView(bb, &rd, &rtv))) {
                render(ctx, rtv);
                rtv->Release();
            }
            ctx->Release();
        }
        bb->Release();
    }
    dev->Release();
}

// IDXGISwapChain::Present(this, SyncInterval, Flags), before it runs.
void VNHOOK_HANDLER on_present(void*, Regs* r) {
    auto* sc = reinterpret_cast<IDXGISwapChain*>(static_cast<uintptr_t>(entry_arg(r, 0)));
    if (entry_arg(r, 2) & DXGI_PRESENT_TEST) return;
    if (g_draw_panel) {
        try {
            g_renderer->draw(sc);
        } catch (...) {
        }
    }
    if (g_pacer.enabled()) wait_precisely(g_pacer.before_present(FramePacer::clock::now()));
}

// The vtable DXGI gives every swap chain, taken from a throwaway one.
void* const* swap_chain_vtable(std::string& err) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    auto create = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(
                              GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"))
                        : nullptr;
    if (!create) {
        err = "Direct3D 11 is not available";
        return nullptr;
    }
    HWND wnd = CreateWindowExW(0, L"STATIC", L"vnhook", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    if (!wnd) {
        err = "cannot create a window for the probe swap chain";
        return nullptr;
    }
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferDesc.Width = 16;
    sd.BufferDesc.Height = 16;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = wnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = create(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) break;
    }
    void** vt = SUCCEEDED(hr) && sc ? *reinterpret_cast<void***>(sc) : nullptr;
    release(sc);
    release(ctx);
    release(dev);
    DestroyWindow(wnd);
    if (!vt) err = "cannot create a probe swap chain";
    return vt;
}

} // namespace

bool start_dxgi_overlay_renderer(const OverlayStyle& style, int frame_limit, std::string& err) {
    void* const* vt = swap_chain_vtable(err);
    if (!vt) return false;
    g_draw_panel = style.enabled;
    g_pacer = FramePacer(frame_limit);
    if (frame_limit > 0) timeBeginPeriod(1);
    g_renderer = new Renderer(style);
    bool took_over = false;
    if (!hook_entry(static_cast<uint8_t*>(vt[kPresentSlot]), on_present, nullptr, took_over, err)) {
        err = "IDXGISwapChain::Present: " + err;
        return false;
    }
    log_line(took_over ? "overlay: took over IDXGISwapChain::Present from an earlier vnhook copy"
                       : "overlay: hooked IDXGISwapChain::Present");
    return true;
}

} // namespace vnhook
