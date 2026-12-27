#include "render.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <vector>
template <class T> static void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
static const char HLSL[] = R"(
cbuffer C : register(b0) { float4 rect, uvr, size, opt; };
Texture2D tx : register(t0); SamplerState ss : register(s0);
struct B { float4 p : SV_Position; float2 uv : TEXCOORD0; };
B vs(uint i : SV_VertexID) { float2 c = float2(i & 1, i >> 1); B o; o.p = float4(lerp(rect.xy, rect.zw, c), 0, 1); o.uv = lerp(uvr.xy, uvr.zw, c); return o; }
float4 blit_ps(B i) : SV_Target { return tx.SampleLevel(ss, i.uv / size.xy, 0) * float4(opt.xxx, 1); }
float3 T(float2 p) { int2 q = int2(clamp(p, float2(0, 0), size.xy - 1)); return tx.Load(int3(q, 0)).rgb; }
float D(float3 a, float3 b) { float3 d = a - b; return abs(dot(d, float3(0.299, 0.587, 0.114))) * 3 + abs(dot(d, float3(-0.169, -0.331, 0.5))) + abs(dot(d, float3(0.5, -0.419, -0.081))); }
bool same(float3 a, float3 b) { return D(a, b) < 0.12; }
// One corner of a pixel: does an edge run across it, and how much of the neighbour's colour belongs here?
// (the edge rules of Hyllus' xBR, level 2)
float4 corner(float2 c, float2 f, float2 X, float2 Y, float aa) {
    float3 E = T(c), F = T(c + X), H = T(c + Y), I = T(c + X + Y), B_ = T(c - Y), D_ = T(c - X), C_ = T(c + X - Y), G = T(c - X + Y);
    float3 F4 = T(c + 2 * X), H5 = T(c + 2 * Y), I4 = T(c + 2 * X + Y), I5 = T(c + X + 2 * Y);
    float w1 = D(E, C_) + D(E, G) + D(I, H5) + D(I, F4) + 4 * D(H, F);
    float w2 = D(H, D_) + D(H, I5) + D(F, I4) + D(F, B_) + 4 * D(E, I);
    if (w1 >= w2 || same(E, F) || same(E, H)) return float4(E, 0);
    bool ok = (!same(F, B_) && !same(F, C_)) || (!same(H, D_) && !same(H, G)) || (same(E, I) && ((!same(F, F4) && !same(F, I4)) || (!same(H, H5) && !same(H, I5)))) || same(E, G) || same(E, C_);
    if (!ok) return float4(E, 0);
    float2 q = float2(dot(f, X), dot(f, Y)) + 0.5;
    float a = smoothstep(1.5 - aa, 1.5 + aa, q.x + q.y);
    if (2 * D(F, G) <= D(H, C_) && !same(E, G) && !same(D_, G)) a = max(a, smoothstep(1 - aa, 1 + aa, 0.5 * q.x + q.y));
    if (D(F, G) >= 2 * D(H, C_) && !same(E, C_) && !same(B_, C_)) a = max(a, smoothstep(1 - aa, 1 + aa, q.x + 0.5 * q.y));
    return float4(D(E, F) <= D(E, H) ? F : H, a);
}
float4 draw_ps(B i) : SV_Target {
    float2 p = i.uv, c = floor(p), f = p - c - 0.5; float3 o;
    if (opt.y > 1.5) {
        float aa = clamp(0.75 / size.w, 0.05, 0.5); o = T(c);
        float4 a = corner(c, f, float2(1, 0), float2(0, 1), aa), b = corner(c, f, float2(0, -1), float2(1, 0), aa), d = corner(c, f, float2(-1, 0), float2(0, -1), aa), e = corner(c, f, float2(0, 1), float2(-1, 0), aa);
        o = lerp(o, a.rgb, a.a); o = lerp(o, b.rgb, b.a); o = lerp(o, d.rgb, d.a); o = lerp(o, e.rgb, e.a);
    } else if (opt.y > 0.5) o = tx.SampleLevel(ss, p / size.xy, 0).rgb;
    else { float2 k = max(size.zw, 1), g = clamp((abs(f) - 0.5) * k + 0.5, 0, 0.5) * sign(f); o = tx.SampleLevel(ss, (c + 0.5 + g) / size.xy, 0).rgb; }   // sharp pixels, only their borders blended
    if (opt.z > 0) { float s = abs(f.y) * 2; o *= lerp(1.12, 0.55, s * s); }
    return float4(o, 1);
}
)";
static ID3D11Device* dev; static ID3D11DeviceContext* ctx; static IDXGISwapChain* swap; static ID3D11RenderTargetView *back, *r_hi;
static ID3D11VertexShader* vs; static ID3D11PixelShader *blit, *draw; static ID3D11Buffer* cb; static ID3D11SamplerState* lin; static ID3D11BlendState *bl_none, *bl_alpha; static ID3D11RasterizerState* rs;
static ID3D11Texture2D *t_low, *t_hi, *t_ui; static ID3D11ShaderResourceView *s_low, *s_hi, *s_ui; static int win_w, win_h, hi_w, hi_h, ui_w, ui_h; static std::wstring shot;

static bool texture(int w, int h, UINT bind, ID3D11Texture2D*& t, ID3D11ShaderResourceView*& s) {
    drop(s); drop(t); D3D11_TEXTURE2D_DESC d{}; d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | bind;
    return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &t)) && SUCCEEDED(dev->CreateShaderResourceView(t, nullptr, &s));
}
static bool shader(const char* entry, const char* model, ID3DBlob** out, std::string& err) {
    ID3DBlob* e = nullptr; const HRESULT h = D3DCompile(HLSL, sizeof HLSL - 1, "comixzone", nullptr, nullptr, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &e);
    if (FAILED(h)) err = std::string(entry) + ": " + (e ? (const char*)e->GetBufferPointer() : "shader compile failed"); drop(e); return SUCCEEDED(h);
}
void render_resize(int w, int h) {
    if (!swap || w < 1 || h < 1 || (w == win_w && h == win_h)) return; win_w = w; win_h = h; ctx->OMSetRenderTargets(0, nullptr, nullptr); drop(back);
    swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0); ID3D11Texture2D* t = nullptr; if (SUCCEEDED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&t))) { dev->CreateRenderTargetView(t, nullptr, &back); drop(t); }
}
bool render_init(HWND wnd, std::string& err) {
    DXGI_SWAP_CHAIN_DESC sd{}; sd.BufferCount = 2; sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow = wnd; sd.SampleDesc.Count = 1; sd.Windowed = TRUE;
    HRESULT h = E_FAIL; const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    for (auto eff : { DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_DISCARD }) for (auto drv : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP }) if (FAILED(h)) { sd.SwapEffect = eff; h = D3D11CreateDeviceAndSwapChain(nullptr, drv, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 3, D3D11_SDK_VERSION, &sd, &swap, &dev, nullptr, &ctx); }
    if (FAILED(h)) { char b[64]; snprintf(b, sizeof b, "Direct3D 11 (0x%08lx)", (unsigned long)h); err = b; return false; }
    IDXGIDevice1* gd = nullptr; if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&gd))) { gd->SetMaximumFrameLatency(1); drop(gd); }
    IDXGIFactory* fac = nullptr; if (SUCCEEDED(swap->GetParent(__uuidof(IDXGIFactory), (void**)&fac))) { fac->MakeWindowAssociation(wnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES); drop(fac); }
    ID3DBlob *a = nullptr, *b = nullptr, *c = nullptr; if (!shader("vs", "vs_4_0", &a, err) || !shader("blit_ps", "ps_4_0", &b, err) || !shader("draw_ps", "ps_4_0", &c, err)) return false;
    dev->CreateVertexShader(a->GetBufferPointer(), a->GetBufferSize(), nullptr, &vs); dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &blit); dev->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, &draw); drop(a); drop(b); drop(c);
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 64; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, nullptr, &cb);
    D3D11_SAMPLER_DESC sm{}; sm.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sm.AddressU = sm.AddressV = sm.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sm, &lin);
    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; dev->CreateRasterizerState(&rd, &rs);
    auto blend = [](bool on) { D3D11_BLEND_DESC d{}; auto& r = d.RenderTarget[0]; r.BlendEnable = on; r.SrcBlend = r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlend = r.DestBlendAlpha = on ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ZERO; r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD; r.RenderTargetWriteMask = 15; ID3D11BlendState* s = nullptr; dev->CreateBlendState(&d, &s); return s; };
    bl_none = blend(false); bl_alpha = blend(true);
    if (!vs || !blit || !draw || !cb || !lin || !rs || !bl_none || !bl_alpha || !texture(TEX_W, TEX_H, 0, t_low, s_low)) { err = "Direct3D 11 resources"; return false; }
    RECT r; GetClientRect(wnd, &r); render_resize(r.right, r.bottom); return back != nullptr;
}
bool render_set_lines(int lines) {
    ID3D11ShaderResourceView* n = nullptr; ctx->PSSetShaderResources(0, 1, &n); ctx->OMSetRenderTargets(0, nullptr, nullptr); drop(r_hi);
    hi_h = lines; hi_w = lines == TEX_H ? TEX_W : (int)std::lround(lines * 4 / 3. * TEX_W / 320);
    return texture(hi_w, hi_h, D3D11_BIND_RENDER_TARGET, t_hi, s_hi) && SUCCEEDED(dev->CreateRenderTargetView(t_hi, nullptr, &r_hi));
}
static void quad(ID3D11PixelShader* ps, ID3D11ShaderResourceView* s, float tw, float th, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, float w, float h, float sx, float sy, float a, float b, float c) {
    const float k[16] = { x0 / tw * 2 - 1, 1 - y0 / th * 2, x1 / tw * 2 - 1, 1 - y1 / th * 2, u0, v0, u1, v1, w, h, sx, sy, a, b, c, 0 };
    ctx->UpdateSubresource(cb, 0, nullptr, k, 0, 0); ctx->PSSetShader(ps, nullptr, 0); ctx->PSSetShaderResources(0, 1, &s); ctx->Draw(4, 0);
}
static void save_shot() {
    ID3D11Texture2D *t = nullptr, *c = nullptr; if (FAILED(swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&t))) return; D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0; D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &c))) { ctx->CopyResource(c, t); if (SUCCEEDED(ctx->Map(c, 0, D3D11_MAP_READ, 0, &m))) { const int W = d.Width, H = d.Height; std::vector<uint8_t> o(size_t(W) * H * 4);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { const uint8_t* s = (uint8_t*)m.pData + y * m.RowPitch + x * 4; uint8_t* q = &o[(size_t(y) * W + x) * 4]; q[0] = s[2]; q[1] = s[1]; q[2] = s[0]; q[3] = 255; }
        BITMAPFILEHEADER fh{}; BITMAPINFOHEADER ih{}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = DWORD(fh.bfOffBits + o.size()); ih.biSize = sizeof ih; ih.biWidth = W; ih.biHeight = -H; ih.biPlanes = 1; ih.biBitCount = 32; if (FILE* f = _wfopen(shot.c_str(), L"wb")) { fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f); fwrite(o.data(), 1, o.size(), f); fclose(f); } ctx->Unmap(c, 0); } }
    drop(c); drop(t); shot.clear();
}
bool render_shot(std::wstring p) { shot = p; return true; }
bool render_present(const Picture& p, int sync) {
    if (!back || !r_hi) return true;
    ctx->UpdateSubresource(t_low, 0, nullptr, p.px, TEX_W * 4, 0);
    if (p.ui && (p.ui_changed || !t_ui)) { const int w = p.ui_at.right - p.ui_at.left, h = p.ui_at.bottom - p.ui_at.top; if (!t_ui || w != ui_w || h != ui_h) { ui_w = w; ui_h = h; texture(w, h, 0, t_ui, s_ui); } if (t_ui) ctx->UpdateSubresource(t_ui, 0, nullptr, p.ui, w * 4, 0); }
    ctx->IASetInputLayout(nullptr); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx->VSSetShader(vs, nullptr, 0); ctx->VSSetConstantBuffers(0, 1, &cb); ctx->PSSetConstantBuffers(0, 1, &cb); ctx->PSSetSamplers(0, 1, &lin); ctx->RSSetState(rs); ctx->OMSetBlendState(bl_none, nullptr, ~0u);
    ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none);
    D3D11_VIEWPORT hv{ 0, 0, (float)hi_w, (float)hi_h, 0, 1 }, wv{ 0, 0, (float)win_w, (float)win_h, 0, 1 }; ctx->OMSetRenderTargets(1, &r_hi, nullptr); ctx->RSSetViewports(1, &hv);
    quad(draw, s_low, (float)hi_w, (float)hi_h, 0, 0, (float)hi_w, (float)hi_h, 0, 0, TEX_W, TEX_H, TEX_W, TEX_H, (float)hi_w / TEX_W, (float)hi_h / TEX_H, 1, (float)p.style, p.scan && hi_h >= 448 ? 1.f : 0.f);
    ctx->PSSetShaderResources(0, 1, &none); ctx->OMSetRenderTargets(1, &back, nullptr); ctx->RSSetViewports(1, &wv); const float black[4] = { 0, 0, 0, 1 }; ctx->ClearRenderTargetView(back, black);
    const float gw = float(p.game.right - p.game.left), u = (float)hi_w / TEX_W, sd = p.side, x0 = p.game.left - sd * gw / 320, x1 = p.game.right + sd * gw / 320;
    quad(blit, s_hi, (float)win_w, (float)win_h, x0, (float)p.game.top, x1, (float)p.game.bottom, (TEX_SIDE - sd) * u, 0, (TEX_SIDE + 320 + sd) * u, (float)hi_h, (float)hi_w, (float)hi_h, 1, 1, p.dim, 0, 0);
    if (p.ui && s_ui) { ctx->OMSetBlendState(bl_alpha, nullptr, ~0u); quad(blit, s_ui, (float)win_w, (float)win_h, (float)p.ui_at.left, (float)p.ui_at.top, (float)p.ui_at.right, (float)p.ui_at.bottom, 0, 0, (float)ui_w, (float)ui_h, (float)ui_w, (float)ui_h, 1, 1, 1, 0, 0); }
    if (!shot.empty()) save_shot();
    const HRESULT h = swap->Present(sync, 0); return h != DXGI_ERROR_DEVICE_REMOVED && h != DXGI_ERROR_DEVICE_RESET;
}
