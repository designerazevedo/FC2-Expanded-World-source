// Iluminacao global em tela (FC2 Expanded World). No passo do ceu (cena do mundo completa, arma ainda nao desenhada):
// copia a cena, junta a luz rebatida em meia resolucao e soma na cena. Opcoes: "Iluminacao global" (liga) e forca.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include <atomic>
#include <cstring>
#include <vector>
#include "fcse_api.h"
#include "engine/com.h"
#include "engine/scene_depth.h"
#include "engine/sky_pass.h"
#include "luz_vs.h"
#include "luz_juntar.h"
#include "luz_somar.h"
#include "luz_arma.h"
#include "luz_fxaa.h"
#include "luz_molhado.h"
#include "luz_nitidez.h"
#include "sky_overhaul_weather.h"
bool LuzPasses(ThirdPerson::SkyPass::PassFn onPass, void (*onComposite)(IDirect3DDevice9*));   // passes.cpp
namespace {
std::atomic<bool> g_liga{true}, g_fxaa{true};
std::atomic<int> g_forca{100}, g_raio{50}, g_limite{40};
IDirect3DDevice9* g_disp = nullptr;
IDirect3DVertexShader9* g_vs = nullptr;
IDirect3DPixelShader9 *g_junta = nullptr, *g_soma = nullptr, *g_arma = nullptr, *g_aa = nullptr, *g_molhado = nullptr, *g_nitidez = nullptr;
std::atomic<int> g_nit{50};
std::atomic<bool> g_chuvaLiga{true}; float g_molhou = 0; ULONGLONG g_ultimo = 0;
const SkyOverhaul_WeatherAPI* Clima() {
    static const SkyOverhaul_WeatherAPI* api = [] {
        HMODULE m = GetModuleHandleA("SkyOverhaul.dll"); if (!m) return (const SkyOverhaul_WeatherAPI*)nullptr;
        auto get = reinterpret_cast<SkyOverhaul_GetWeatherAPIFn>(GetProcAddress(m, "SkyOverhaul_GetWeatherAPI"));
        const SkyOverhaul_WeatherAPI* a = get ? get() : nullptr;
        return a && a->apiVersion == SKYOVERHAUL_WEATHER_API_VERSION ? a : nullptr;
    }();
    return api;
}
// molha em ~1,5 min de chuva forte, seca em ~10 min
void Molhar() {
    const ULONGLONG agora = GetTickCount64(); float dt = g_ultimo ? (agora - g_ultimo) / 1000.0f : 0; g_ultimo = agora; if (dt > 1) dt = 1;
    float chuva = 0; if (const auto* a = Clima()) { SkyOverhaul_WeatherState s{}; a->Read(&s); if (s.live) chuva = s.rain; }
    if (chuva > 0.05f) g_molhou += dt * chuva / 90.0f; else g_molhou -= dt / 600.0f;
    g_molhou = g_molhou < 0 ? 0 : g_molhou > 1 ? 1 : g_molhou;
}
IDirect3DTexture9* g_tela = nullptr; D3DFORMAT g_telaFmt = D3DFMT_UNKNOWN; UINT g_telaW = 0, g_telaH = 0;
float g_c1[4] = {}; bool g_temLuz = false;
// o motor alterna dois alvos do mundo (8 bits e HDR): uma copia para cada formato
struct Copia { D3DFORMAT fmt = D3DFMT_UNKNOWN; IDirect3DTexture9* t = nullptr; };
Copia g_copias[2]; IDirect3DTexture9* g_copia = nullptr; IDirect3DTexture9* g_luz = nullptr;
UINT g_w = 0, g_h = 0;
bool g_recusou = false; unsigned g_quadro = 0;

void Soltar() { for (Copia& c : g_copias) { ThirdPerson::Release(c.t); c.fmt = D3DFMT_UNKNOWN; } g_copia = nullptr; ThirdPerson::Release(g_luz); g_w = g_h = 0; }
template <class T> bool Criar(IDirect3DDevice9* d, const DWORD* b, size_t n, T** o);
template <> bool Criar(IDirect3DDevice9* d, const DWORD* b, size_t, IDirect3DVertexShader9** o) { return SUCCEEDED(d->CreateVertexShader(b, o)); }
template <> bool Criar(IDirect3DDevice9* d, const DWORD* b, size_t, IDirect3DPixelShader9** o) { return SUCCEEDED(d->CreatePixelShader(b, o)); }

struct Vert { float x, y, z, w, u, v; };
void Quadro(IDirect3DDevice9* d, UINT w, UINT h) {
    // posicao ja em espaco de corte; meio pixel de ajuste do D3D9
    const float ox = -1.0f / w, oy = 1.0f / h;
    const Vert q[4] = {{-1 + ox, 1 + oy, 0, 1, 0, 0}, {1 + ox, 1 + oy, 0, 1, 1, 0}, {-1 + ox, -1 + oy, 0, 1, 0, 1}, {1 + ox, -1 + oy, 0, 1, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(Vert));
}
void Amostra(IDirect3DDevice9* d, DWORD s, IDirect3DBaseTexture9* t, bool linear) {
    d->SetTexture(s, t);
    const DWORD f = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
    d->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); d->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(s, D3DSAMP_MAGFILTER, f); d->SetSamplerState(s, D3DSAMP_MINFILTER, f); d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
}

void Desenhar(const ThirdPerson::SkyPass::Pass& s) {
    g_temLuz = false;
    if (!g_liga || g_forca <= 0) return;
    IDirect3DDevice9* d = s.device; const UINT W = s.viewport.Width, H = s.viewport.Height;
    if (d != g_disp) { ThirdPerson::Release(g_vs); ThirdPerson::Release(g_junta); ThirdPerson::Release(g_soma); ThirdPerson::Release(g_arma); ThirdPerson::Release(g_aa); ThirdPerson::Release(g_molhado); ThirdPerson::Release(g_nitidez); ThirdPerson::Release(g_tela); g_telaW = 0; Soltar(); g_disp = d; g_recusou = false; }
    if (g_recusou) return;
    if (!g_vs) {
        g_recusou = !Criar(d, reinterpret_cast<const DWORD*>(g_luz_vs), 0, &g_vs) || !Criar(d, reinterpret_cast<const DWORD*>(g_luz_juntar), 0, &g_junta) ||
                    !Criar(d, reinterpret_cast<const DWORD*>(g_luz_somar), 0, &g_soma) || !Criar(d, reinterpret_cast<const DWORD*>(g_luz_arma), 0, &g_arma) ||
                    !Criar(d, reinterpret_cast<const DWORD*>(g_luz_fxaa), 0, &g_aa) || !Criar(d, reinterpret_cast<const DWORD*>(g_luz_molhado), 0, &g_molhado) ||
                    !Criar(d, reinterpret_cast<const DWORD*>(g_luz_nitidez), 0, &g_nitidez);
        FCSE::Logf("luzglobal: shaders %s", g_recusou ? "recusados" : "prontos"); if (g_recusou) return;
    }
    IDirect3DTexture9* prof = ThirdPerson::SceneDepth::Texture(W, H); if (!prof) return;
    ThirdPerson::Surface alvo; if (FAILED(d->GetRenderTarget(0, &alvo.surface)) || !alvo.surface) return;
    D3DSURFACE_DESC dd{}; alvo.surface->GetDesc(&dd);
    if (dd.Width != W || dd.Height != H) return;
    if (W != g_w || H != g_h) {
        Soltar();
        if (FAILED(d->CreateTexture(W / 2, H / 2, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &g_luz, nullptr))) {
            Soltar(); g_recusou = true; FCSE::Logf("luzglobal: sem memoria para %ux%u", W, H); return;
        }
        g_w = W; g_h = H;
    }
    g_copia = nullptr;
    for (Copia& c : g_copias) if (c.t && c.fmt == dd.Format) g_copia = c.t;
    if (!g_copia) {
        Copia& c = g_copias[0].t ? g_copias[1] : g_copias[0];
        ThirdPerson::Release(c.t);
        if (FAILED(d->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, dd.Format, D3DPOOL_DEFAULT, &c.t, nullptr))) { g_recusou = true; FCSE::Logf("luzglobal: sem memoria"); return; }
        c.fmt = dd.Format; g_copia = c.t; FCSE::Logf("luzglobal: copia %ux%u formato %u", W, H, (unsigned)dd.Format);
    }
    ThirdPerson::Surface copia, luz; g_copia->GetSurfaceLevel(0, &copia.surface); g_luz->GetSurfaceLevel(0, &luz.surface);
    if (FAILED(d->StretchRect(alvo.surface, nullptr, copia.surface, nullptr, D3DTEXF_NONE))) return;

    IDirect3DStateBlock9* salvo = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &salvo))) return;
    const auto& v = s.view;
    const float c[8] = {1.0f / W, 1.0f / H, v.halfWidth, v.halfHeight, v.viewDistance, g_raio / 10.0f, g_forca / 100.0f * 2.0f, (std::max)(g_limite.load(), 1) / 100.0f};
    std::memcpy(g_c1, c + 4, sizeof g_c1);
    d->SetVertexShader(g_vs); d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    d->SetPixelShaderConstantF(0, c, 2);
    for (auto [e, x] : {std::pair{D3DRS_ZENABLE, (DWORD)D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, (DWORD)FALSE}, {D3DRS_STENCILENABLE, (DWORD)FALSE},
                        {D3DRS_CULLMODE, (DWORD)D3DCULL_NONE}, {D3DRS_FOGENABLE, (DWORD)FALSE}, {D3DRS_SCISSORTESTENABLE, (DWORD)FALSE},
                        {D3DRS_CLIPPLANEENABLE, (DWORD)0}, {D3DRS_SRGBWRITEENABLE, (DWORD)FALSE}, {D3DRS_ALPHATESTENABLE, (DWORD)FALSE},
                        {D3DRS_ALPHABLENDENABLE, (DWORD)FALSE}, {D3DRS_COLORWRITEENABLE, (DWORD)15}}) d->SetRenderState(e, x);
    Amostra(d, 0, g_copia, false); Amostra(d, 1, prof, false);
    // passo 1: meia resolucao
    d->SetRenderTarget(0, luz.surface);
    D3DVIEWPORT9 meia{0, 0, W / 2, H / 2, 0, 1}; d->SetViewport(&meia);
    d->SetPixelShader(g_junta); Quadro(d, W / 2, H / 2);
    // passo 2: soma na cena
    d->SetRenderTarget(0, alvo.surface); d->SetViewport(&s.viewport);
    Amostra(d, 0, g_copia, false); Amostra(d, 2, g_luz, true);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    d->SetPixelShader(g_soma); Quadro(d, W, H);
    d->SetTexture(0, nullptr); d->SetTexture(1, nullptr); d->SetTexture(2, nullptr);
    salvo->Apply(); salvo->Release();
    g_temLuz = true;
}
// Fim da imagem do mundo (back buffer, 8 bits, antes da interface): luz rebatida na arma e antisserrilhado.
void Fim(IDirect3DDevice9* d) {
    if (d != g_disp || !g_vs || g_recusou) return;
    const bool arma = g_temLuz && g_luz; g_temLuz = false;
    Molhar(); const bool molhado = arma && g_chuvaLiga && g_molhou > 0.01f;   // precisa da distancia de visao deste quadro
    if (!arma && !g_fxaa && !molhado && g_nit <= 0) return;
    ThirdPerson::Surface bb; if (FAILED(d->GetRenderTarget(0, &bb.surface)) || !bb.surface) return;
    D3DSURFACE_DESC dd{}; bb.surface->GetDesc(&dd); const UINT W = dd.Width, H = dd.Height;
    if (!g_tela || g_telaFmt != dd.Format || g_telaW != W || g_telaH != H) {
        ThirdPerson::Release(g_tela);
        if (FAILED(d->CreateTexture(W, H, 1, D3DUSAGE_RENDERTARGET, dd.Format, D3DPOOL_DEFAULT, &g_tela, nullptr))) { g_recusou = true; return; }
        g_telaFmt = dd.Format; g_telaW = W; g_telaH = H;
    }
    ThirdPerson::Surface tela; g_tela->GetSurfaceLevel(0, &tela.surface);
    IDirect3DTexture9* prof = (arma || molhado) ? ThirdPerson::SceneDepth::Texture(W, H) : nullptr;
    IDirect3DStateBlock9* salvo = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &salvo))) return;
    const float c2[4] = {1.0f / W, 1.0f / H, g_forca / 100.0f * 0.6f, g_molhou};
    D3DVIEWPORT9 vp{0, 0, W, H, 0, 1}; d->SetViewport(&vp);
    d->SetVertexShader(g_vs); d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    for (auto [e, x] : {std::pair{D3DRS_ZENABLE, (DWORD)D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, (DWORD)FALSE}, {D3DRS_STENCILENABLE, (DWORD)FALSE},
                        {D3DRS_CULLMODE, (DWORD)D3DCULL_NONE}, {D3DRS_FOGENABLE, (DWORD)FALSE}, {D3DRS_SCISSORTESTENABLE, (DWORD)FALSE},
                        {D3DRS_CLIPPLANEENABLE, (DWORD)0}, {D3DRS_SRGBWRITEENABLE, (DWORD)FALSE}, {D3DRS_ALPHATESTENABLE, (DWORD)FALSE},
                        {D3DRS_ALPHABLENDENABLE, (DWORD)FALSE}, {D3DRS_COLORWRITEENABLE, (DWORD)7}}) d->SetRenderState(e, x);
    d->SetPixelShaderConstantF(1, g_c1, 1); d->SetPixelShaderConstantF(2, c2, 1);
    if (prof && molhado && SUCCEEDED(d->StretchRect(bb.surface, nullptr, tela.surface, nullptr, D3DTEXF_NONE))) {
        Amostra(d, 0, g_tela, false); Amostra(d, 1, prof, false); d->SetPixelShader(g_molhado); Quadro(d, W, H);
    }
    if (prof && arma && SUCCEEDED(d->StretchRect(bb.surface, nullptr, tela.surface, nullptr, D3DTEXF_NONE))) {
        Amostra(d, 0, g_tela, false); Amostra(d, 1, prof, false); Amostra(d, 2, g_luz, true);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
        d->SetPixelShader(g_arma); Quadro(d, W, H);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    }
    if (g_fxaa && SUCCEEDED(d->StretchRect(bb.surface, nullptr, tela.surface, nullptr, D3DTEXF_NONE))) {
        Amostra(d, 0, g_tela, true); d->SetPixelShader(g_aa); Quadro(d, W, H);
    }
    if (g_nit > 0 && SUCCEEDED(d->StretchRect(bb.surface, nullptr, tela.surface, nullptr, D3DTEXF_NONE))) {
        const float cn[4] = {1.0f / W, 1.0f / H, g_nit / 100.0f, 0}; d->SetPixelShaderConstantF(2, cn, 1);
        Amostra(d, 0, g_tela, false); d->SetPixelShader(g_nitidez); Quadro(d, W, H);
    }
    d->SetTexture(0, nullptr); d->SetTexture(1, nullptr); d->SetTexture(2, nullptr);
    salvo->Apply(); salvo->Release();
}
void __cdecl MudaLiga(const FCSE_SettingValue* v, void*) { g_liga = v->asCheckbox; }
void __cdecl MudaFxaa(const FCSE_SettingValue* v, void*) { g_fxaa = v->asCheckbox; }
void __cdecl MudaNit(const FCSE_SettingValue* v, void*) { g_nit = v->asSlider; }
void __cdecl MudaChuva(const FCSE_SettingValue* v, void*) { g_chuvaLiga = v->asCheckbox; }
void __cdecl MudaForca(const FCSE_SettingValue* v, void*) { g_forca = v->asSlider; }
void __cdecl MudaRaio(const FCSE_SettingValue* v, void*) { g_raio = v->asSlider; }
void __cdecl MudaLimite(const FCSE_SettingValue* v, void*) { g_limite = v->asSlider; }
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION || !FCSE::Bind(api)) return false;
    if (!ThirdPerson::SceneDepth::Install() || !LuzPasses(&Desenhar, &Fim)) { FCSE::Logf("luzglobal: sem o passo do ceu"); return false; }
    const bool pt = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE;
    const FCSE_Setting s[] = {{pt ? "Iluminacao global" : "Global illumination", FCSE_CHECKBOX(true), &MudaLiga},
                              {pt ? "Forca da luz rebatida (%)" : "Bounced light strength (%)", FCSE_SLIDER(100), &MudaForca, nullptr, nullptr, 0, 0, 200},
                              {pt ? "Alcance da luz rebatida" : "Bounced light reach", FCSE_SLIDER(50), &MudaRaio, nullptr, nullptr, 0, 5, 80, nullptr, 0, FCSE_SettingFlag_Hidden},
                              {pt ? "Limite da luz rebatida (menos tracos)" : "Bounced light limit (fewer streaks)", FCSE_SLIDER(40), &MudaLimite, nullptr, nullptr, 0, 5, 100},
                              {pt ? "Antisserrilhado FXAA" : "FXAA anti-aliasing", FCSE_CHECKBOX(true), &MudaFxaa},
                              {pt ? "Roupa molhada na chuva" : "Wet clothes in rain", FCSE_CHECKBOX(true), &MudaChuva},
                              {pt ? "Nitidez (%)" : "Sharpening (%)", FCSE_SLIDER(50), &MudaNit, nullptr, nullptr, 0, 0, 100}};
    api->RegisterSettings(pt ? "Iluminacao global" : "Global illumination", s, 7);
    FCSE::Logf("luzglobal pronto"); return true;
}
