// Letreiro de neon do Mike's Bar. Os tubos de vidro estao no modelo do predio; aqui, a noite, eles acendem:
// brilho e halo desenhados no passo do ceu, com a profundidade da cena, e luzes do motor que pintam a placa e o telhado.
// A letra "e" tem mau contato: falha em intervalos sorteados, e de vez em quando a energia do letreiro todo cai um instante.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>
#include "fcse_api.h"
#include "engine/com.h"
#include "engine/memory.h"
#include "engine/scene_depth.h"
#include "engine/sky_pass.h"
#include "malha.h"
#include "neon_vs.h"
#include "neon_ps.h"
namespace {
using ThirdPerson::Field;
struct Alca { int32_t i, g; };
using CreateFn = Alca*(__fastcall*)(void*, void*, Alca*, bool);
using ModifyFn = uint8_t*(__fastcall*)(void*, void*, Alca*, bool);
using DestroyFn = void(__fastcall*)(void*, void*, int32_t, int32_t);
using UpdateFn = void(__fastcall*)(void*, void*);
using NomeFn = const char*(__fastcall*)(uint8_t*);
FCSE::Relocation<uint8_t*> g_farol{FCSE::Uplay(0x001AE6C0)};
FCSE::Relocation<DestroyFn> g_destruir{FCSE::Uplay(0x00459550)};
FCSE::Relocation<UpdateFn> g_update{FCSE::Uplay(0x0065AEA0)}; UpdateFn o_update = nullptr;
FCSE::Relocation<uint8_t*(__cdecl*)()> g_terminal{FCSE::Uplay(0x00831870)}, g_mundo{FCSE::Uplay(0x002A1480)};
FCSE::Relocation<bool(__cdecl*)()> g_carregando{FCSE::Uplay(0x0032D710)};
FCSE::Relocation<NomeFn> g_nome{FCSE::Uplay(0x002A28C0)};
FCSE::Relocation<uint8_t*> g_ambiente{FCSE::Pattern("8B 35 ?? ?? ?? ?? 51 8B CE E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? F2 0F 10 42 38")};
void* g_caixa = nullptr; CreateFn g_criar = nullptr; ModifyFn g_mexer = nullptr;

struct Bar { const char* mundo; float p[3], graus; };
constexpr Bar kBares[] = {{"world1", {2613.25f, 2127.96f, 18.0f}, -13.0f}, {"world2", {3309.52f, 1563.05f, 18.0f}, -107.0f}};
constexpr float kN[3] = {0.069f, 0.995f, -0.066f};                    // frente da placa
constexpr float kLuzes[2][3] = {{1.0f, 6.42f, 6.2f}, {2.7f, 6.30f, 6.25f}};
constexpr float kRosa[3] = {1.0f, 0.05f, 0.46f}, kLuzCor[3] = {1.0f, 0.03f, 0.42f};
std::atomic<int> g_bar{-1}, g_brilho{60}, g_falhas{50}; std::atomic<float> g_boas{0}, g_ruim{0};
std::atomic<float> g_olho[3];
Alca g_luz[2] = {{-1, -1}, {-1, -1}}; void* g_dono = nullptr;

void Mundo(const Bar& b, const float* m, float* w, bool ponto) {
    const float a = b.graus * 0.01745329f, c = std::cos(a), s = std::sin(a);
    w[0] = m[0] * c - m[1] * s; w[1] = m[0] * s + m[1] * c; w[2] = m[2]; if (ponto) for (int i = 0; i < 3; i++) w[i] += b.p[i];
}
void TirarLuzes() { for (Alca& l : g_luz) { if (l.i != -1) g_destruir(g_caixa, nullptr, l.i, l.g); l = {-1, -1}; } }

// ritmo da falha: trechos (duracao em s, nivel) tocados um atras do outro
struct Trecho { float s, n; };
constexpr Trecho kA[] = {{.08f, .1f}, {.10f, 1}, {.06f, .25f}, {.12f, 1}, {.24f, .05f}, {.06f, .9f}, {.49f, .04f}, {.05f, .7f}, {.12f, .1f}};
constexpr Trecho kB[] = {{.06f, .3f}, {.09f, 1}, {.05f, .1f}};
constexpr Trecho kC[] = {{.05f, .5f}, {.05f, 1}, {.9f, .03f}, {.04f, .6f}, {.07f, .05f}, {.05f, 1}, {.05f, .2f}};
struct Tocador { const Trecho* t = nullptr; size_t n = 0, i = 0; float s = 0;
    void Toca(const Trecho* a, size_t k) { t = a; n = k; i = 0; s = a[0].s; }
    float Anda(float dt) { if (!t) return 1; s -= dt; while (s <= 0) { if (++i >= n) { t = nullptr; return 1; } s += t[i].s; } return t[i].n; } };
constexpr Trecho kQueda[] = {{.06f, .45f}, {.10f, 1}, {.04f, .7f}};
std::mt19937 g_dado{std::random_device{}()};
float Sorte(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_dado); }

void Quadro() {
    static auto antes = std::chrono::steady_clock::now(); const auto agora = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(agora - antes).count(), 0.0f, 0.1f); antes = agora;
    uint8_t* t = g_terminal(); void* jog = t ? Field<void*>(t, 4) : nullptr;
    if (jog != g_dono) { TirarLuzes(); g_dono = jog; g_bar = -1; }
    if (!jog || g_carregando()) { g_bar = -1; return; }
    static float espera = 0; static int bar = -1;
    if ((espera -= dt) <= 0) {
        espera = 1; bar = -1; const char* n = g_nome(g_mundo());
        for (int i = 0; n && i < 2; i++) if (!_stricmp(n, kBares[i].mundo)) bar = i;
    }
    const uint8_t* amb = **reinterpret_cast<const uint8_t* const* const*>(g_ambiente.get() + 16);
    const float h = amb ? Field<float>(const_cast<uint8_t*>(amb), 0x260) / 3600.0f : 12.0f;
    const bool noite = h >= 20.5f || h < 5.25f;
    static float aceso = 0; static bool era = false; static Tocador e, tudo; static float prox = 3, proxT = 20, fase = 0;
    if (noite && !era) e.Toca(kA, std::size(kA)), tudo.Toca(kC, std::size(kC));      // acende engasgando, como neon velho
    era = noite; aceso = noite ? 1.0f : 0.0f; fase = std::fmod(fase + dt, 1000.0f);
    const float freq = 0.02f * g_falhas;
    if (freq > 0 && (prox -= dt * freq) <= 0) { const float q = Sorte(0, 1); q < .4f ? e.Toca(kA, std::size(kA)) : q < .7f ? e.Toca(kB, std::size(kB)) : e.Toca(kC, std::size(kC)); prox = Sorte(3, 11); }
    if (freq > 0 && (proxT -= dt * freq) <= 0) { tudo.Toca(kQueda, std::size(kQueda)); proxT = Sorte(14, 40); }
    const float b = aceso * tudo.Anda(dt) * (1 - .035f * (.5f + .5f * std::sin(fase * 67)) - .025f * (.5f + .5f * std::sin(fase * 43)));
    const float r = b * e.Anda(dt); g_boas = b; g_ruim = r; g_bar = noite ? bar : -1;
    float d2 = 0; if (bar >= 0) for (int i = 0; i < 3; i++) { const float x = g_olho[i] - kBares[bar].p[i]; d2 += x * x; }
    if (!noite || bar < 0 || !g_brilho || d2 > 140.0f * 140.0f) { TirarLuzes(); return; }
    constexpr int tipo = 1; constexpr float forca = 140;           // 1 = irradia para todos os lados
    for (int k = 0; k < 2; k++) {
        if (g_luz[k].i == -1) g_criar(g_caixa, nullptr, &g_luz[k], false);
        uint8_t* l = g_luz[k].i != -1 ? g_mexer(g_caixa, nullptr, &g_luz[k], true) : nullptr; if (!l) { g_luz[k] = {-1, -1}; continue; }
        float m[3], p[3], f[3]; for (int i = 0; i < 3; i++) m[i] = kLuzes[k][i] + kN[i] * 0.7f; Mundo(kBares[bar], m, p, true);
        for (int i = 0; i < 3; i++) m[i] = -kN[i]; Mundo(kBares[bar], m, f, false); const float cima[3] = {0, 0, 1};
        Field<int32_t>(l, 0x04) = tipo; Field<uint8_t>(l, 0x08) = 1; memcpy(l + 0x0C, p, 12); memcpy(l + 0x18, f, 12); memcpy(l + 0x24, cima, 12);
        Field<float>(l, 0x30) = 5.8f; memcpy(l + 0x34, kLuzCor, 12); Field<float>(l, 0x40) = 0.01f * forca * g_brilho / 60.0f * (k ? .7f * b + .3f * r : b);
        Field<uint8_t>(l, 0x48) = 0; Field<float>(l, 0x4C) = 1.0f; Field<float>(l, 0x5C) = 2.6f; Field<float>(l, 0x60) = 1.2f;
    }
}
void __fastcall Update(void* s, void* e) { o_update(s, e); Quadro(); }

IDirect3DDevice9* g_disp = nullptr; IDirect3DVertexShader9* g_vs = nullptr; IDirect3DPixelShader9* g_ps = nullptr; bool g_recusou = false;
struct Malha { const float* v; UINT nv; const unsigned short* i; UINT nt; };
#define MM(a, b) Malha{a, sizeof a / 24, b, sizeof b / 6}
const Malha kBoas[] = {MM(v0, vi0), MM(v1, vi1), MM(v2, vi2)}, kRuim[] = {MM(r0, ri0), MM(r1, ri1), MM(r2, ri2)};
void Desenhar(const ThirdPerson::SkyPass::Pass& s) {
    const auto& v = s.view; for (int i = 0; i < 3; i++) g_olho[i] = v.eye[i];
    const int bar = g_bar; if (bar < 0 || !g_brilho) return;
    const Bar& B = kBares[bar]; const float cm[3] = {1.8f, 6.4f, 6.2f}; float c[3]; Mundo(B, cm, c, true); for (int i = 0; i < 3; i++) c[i] -= v.eye[i];
    const float dist = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if (dist > 600 || c[0] * v.forward[0] + c[1] * v.forward[1] + c[2] * v.forward[2] < -4) return;
    IDirect3DTexture9* prof = ThirdPerson::SceneDepth::Texture(s.viewport.Width, s.viewport.Height); if (!prof) return;
    IDirect3DDevice9* d = s.device;
    if (d != g_disp) { ThirdPerson::Release(g_vs); ThirdPerson::Release(g_ps); g_disp = d; g_recusou = false; }
    if (!g_vs && !g_recusou) {
        std::vector<DWORD> a(sizeof(g_neon_vs) / 4), b(sizeof(g_neon_ps) / 4); memcpy(a.data(), g_neon_vs, a.size() * 4); memcpy(b.data(), g_neon_ps, b.size() * 4);
        g_recusou = FAILED(d->CreateVertexShader(a.data(), &g_vs)) || FAILED(d->CreatePixelShader(b.data(), &g_ps)); FCSE::Logf("neon: shader %s", g_recusou ? "recusado" : "pronto");
    }
    if (!g_vs || !g_ps) return;
    IDirect3DStateBlock9* salvo = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &salvo))) return;
    const float a = B.graus * 0.01745329f, co = std::cos(a), se = std::sin(a), W = (float)s.viewport.Width, H = (float)s.viewport.Height;
    float k[28] = {co, -se, 0, B.p[0] - v.eye[0], se, co, 0, B.p[1] - v.eye[1], 0, 0, 1, B.p[2] - v.eye[2],
        v.right[0], v.right[1], v.right[2], 1 / v.halfWidth, v.up[0], v.up[1], v.up[2], 1 / v.halfHeight, v.forward[0], v.forward[1], v.forward[2], 2 * v.halfHeight / H,
        0, -1 / W, 1 / H, 0.016f};
    const float tela[4] = {1 / W, 1 / H, 0, 0};
    d->SetVertexShader(g_vs); d->SetPixelShader(g_ps); d->SetFVF(D3DFVF_XYZ | D3DFVF_NORMAL); d->SetPixelShaderConstantF(2, tela, 1); d->SetTexture(0, prof);
    for (auto [e, x] : {std::pair{D3DSAMP_ADDRESSU, (DWORD)D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, (DWORD)D3DTADDRESS_CLAMP}, {D3DSAMP_MAGFILTER, (DWORD)D3DTEXF_POINT},
                        {D3DSAMP_MINFILTER, (DWORD)D3DTEXF_POINT}, {D3DSAMP_MIPFILTER, (DWORD)D3DTEXF_NONE}, {D3DSAMP_SRGBTEXTURE, (DWORD)FALSE}}) d->SetSamplerState(0, e, x);
    for (auto [e, x] : {std::pair{D3DRS_ZENABLE, (DWORD)D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, (DWORD)FALSE}, {D3DRS_STENCILENABLE, (DWORD)FALSE}, {D3DRS_CULLMODE, (DWORD)D3DCULL_NONE},
                        {D3DRS_FOGENABLE, (DWORD)FALSE}, {D3DRS_SCISSORTESTENABLE, (DWORD)FALSE}, {D3DRS_CLIPPLANEENABLE, (DWORD)0}, {D3DRS_SRGBWRITEENABLE, (DWORD)FALSE},
                        {D3DRS_ALPHATESTENABLE, (DWORD)FALSE}, {D3DRS_ALPHABLENDENABLE, (DWORD)TRUE}, {D3DRS_BLENDOP, (DWORD)D3DBLENDOP_ADD}, {D3DRS_SRCBLEND, (DWORD)D3DBLEND_ONE},
                        {D3DRS_DESTBLEND, (DWORD)D3DBLEND_ONE}, {D3DRS_COLORWRITEENABLE, (DWORD)7}}) d->SetRenderState(e, x);
    const int lod = dist < 25 ? 0 : dist < 60 ? 1 : 2; const float ganho = g_brilho / 60.0f;
    for (int p = 0; p < 3; p++) {                            // tubo, halo curto, halo largo
        const float raio[] = {0, .035f, .11f}, f[] = {1.35f, .55f, .22f}, ex[] = {.5f, 1.6f, 2.2f};
        k[24] = raio[p]; d->SetVertexShaderConstantF(0, k, 7);
        for (int q = 0; q < 2; q++) {
            const float n = ganho * f[p] * (q ? g_ruim : g_boas); const Malha& m = (q ? kRuim : kBoas)[lod];
            const float cor[8] = {kRosa[0] * n, kRosa[1] * n, kRosa[2] * n, v.viewDistance, p ? 0 : .15f * n, p ? 0 : .30f * n, p ? 0 : .28f * n, ex[p]};
            d->SetPixelShaderConstantF(0, cor, 2); d->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, m.nv, m.nt, m.i, D3DFMT_INDEX16, m.v, 24);
        }
    }
    salvo->Apply(); salvo->Release();
}
void __cdecl MudaBrilho(const FCSE_SettingValue* v, void*) { g_brilho = v->asSlider; }
void __cdecl MudaFalhas(const FCSE_SettingValue* v, void*) { g_falhas = v->asSlider; }
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION || !FCSE::Bind(api)) return false;
    const uint8_t* h = g_farol.get();
    if (!h || h[0x41] != 0xB9 || h[0x46] != 0xE8 || h[0x5F] != 0xE8 || !g_destruir || !g_update || !g_terminal || !g_mundo || !g_nome || !g_carregando || !g_ambiente) { FCSE::Logf("neon: funcoes do jogo nao encontradas; letreiro fica apagado"); return false; }
    g_caixa = *reinterpret_cast<void* const*>(h + 0x42);
    g_criar = reinterpret_cast<CreateFn>(const_cast<uint8_t*>(h) + 0x46 + 5 + *reinterpret_cast<const int32_t*>(h + 0x47));
    g_mexer = reinterpret_cast<ModifyFn>(const_cast<uint8_t*>(h) + 0x5F + 5 + *reinterpret_cast<const int32_t*>(h + 0x60));
    if (!ThirdPerson::SceneDepth::Install() || !ThirdPerson::SkyPass::Install(&Desenhar)) return false;
    if (!api->Hook(reinterpret_cast<void*>(g_update.get()), reinterpret_cast<void*>(&Update), reinterpret_cast<void**>(&o_update))) return false;
    const bool pt = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE;
    const FCSE_Setting s[] = {{pt ? "Brilho do neon" : "Neon brightness", FCSE_SLIDER(60), &MudaBrilho, nullptr, nullptr, 0, 0, 100},
                              {pt ? "Falhas" : "Flicker", FCSE_SLIDER(50), &MudaFalhas, nullptr, nullptr, 0, 0, 100}};
    api->RegisterSettings(pt ? "Neon do Mike's Bar" : "Mike's Bar neon", s, 2);
    FCSE::Logf("neon pronto"); return true;
}
