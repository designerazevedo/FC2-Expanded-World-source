// Lanterna de ombro. O mod Flashlight (Bajuh) cria a luz no olho do jogador, de onde nenhuma sombra aparece.
// Aqui, sem mudar aquele mod: a mesma luz vai para o ombro esquerdo, aponta para onde se olha com um leve atraso,
// ganha borda suave, mais alcance e facho visivel no ar. O facho corrigido e reenviado no canal flashlight.beam,
// para os soldados (Combat Overhaul) perceberem a luz exatamente onde ela esta.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <d3d9.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>
#include "fcse_api.h"
#include "engine/com.h"
#include "engine/memory.h"
#include "engine/ray.h"
#include "engine/scene_depth.h"
#include "engine/seqlock.h"
#include "engine/sky_pass.h"
#include "facho_ps.h"
#include "lente_ps.h"

void ApplyGrassSpotLightFix();

namespace {
using ThirdPerson::Field;
constexpr char kCanal[] = "flashlight.beam";
struct Aviso { uint32_t versao, acesa; float pos[3], dir[3], alcance, cone; };
struct Alca { int32_t i, g; };
using ModifyFn = uint8_t*(__fastcall*)(void* c, void*, Alca* h, bool f);
FCSE::Relocation<uint8_t*> g_farol{FCSE::Uplay(0x001AE6C0)};   // EnableFrontHeadlights: as mesmas chamadas do Flashlight
using CreateFn = Alca*(__fastcall*)(void* c, void*, Alca* h, bool f);
using DestroyFn = void(__fastcall*)(void* c, void*, int32_t i, int32_t g);
FCSE::Relocation<DestroyFn> g_destruir{FCSE::Uplay(0x00459550)};
ModifyFn o_modify = nullptr; CreateFn g_criar = nullptr;
Alca g_longe{-1, -1};                   // o feixe estreito, de longo alcance: uma segunda luz nossa
void* g_caixa = nullptr; Alca g_alca{-1, -1};
uintptr_t g_m0 = 0, g_m1 = 0;
// CSceneLight
constexpr ptrdiff_t kTipo = 0x04, kAcesa = 0x08, kCima = 0x24, kSombra = 0x48;
constexpr ptrdiff_t kPos = 0x0C, kDir = 0x18, kAlcance = 0x30, kCor = 0x34, kForca = 0x40, kFora = 0x5C, kDentro = 0x60;

// lampada a partir do olho (m): lado (negativo = esquerda), altura, a frente. Quanto mais longe do olho, mais sombra se ve:
// a 36 cm ela fica quase toda escondida atras de quem a projeta. O menu vai de Perto (0) a Longe (100).
constexpr float kPerto[2] = {-0.25f, -0.15f}, kLonge[2] = {-0.80f, -0.45f}, kFrente = 0.12f;
constexpr float kChao = 0.42f;          // agachado: a lampada desce no maximo esta parte da altura do olho
constexpr float kAlc = 38.0f, kGanho = 1.1f;
constexpr float kLongeAlc = 130.0f, kLongeFora = 0.30f, kLongeDentro = 0.07f, kLongeForca = 9.5f;   // 17 graus, centro de 4
constexpr float kAtraso = 0.055f;       // s
const float kQuente[3] = {1.0f, 0.955f, 0.86f}, kAzul[3] = {0.52f, 0.86f, 1.30f};   // cor da luz: 0 amarelada, 60 LED tatico, 100 azul
struct Tom { float c[3]; };
Tom Cor(int v) { Tom t; for (int i = 0; i < 3; i++) t.c[i] = kQuente[i] + (kAzul[i] - kQuente[i]) * 0.01f * v; return t; }

struct Facho { bool acesa; float pos[3], dir[3], fora, dentro, forca; };
ThirdPerson::Seqlock<Facho> g_facho;
std::atomic<int> g_ar{35}, g_lente{70}, g_tom{60}, g_sombra{70}; std::atomic<float> g_luz{0.3f}; std::atomic<bool> g_ombro{true};
bool g_dentro = false, g_seguindo = false; float g_dir[3];
std::chrono::steady_clock::time_point g_antes; double g_t = 0; float g_lampAnt[3];

float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void Norm(float* a) { float n = std::sqrt(Dot(a, a)); if (n > 1e-6f) for (int i = 0; i < 3; i++) a[i] /= n; }

uint8_t* __fastcall Modify(void* c, void* e, Alca* h, bool f) {
    const uintptr_t r = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (!g_m0) if (HMODULE m = GetModuleHandleW(L"flashlight.dll")) {
        auto* b = reinterpret_cast<uint8_t*>(m); auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + reinterpret_cast<IMAGE_DOS_HEADER*>(b)->e_lfanew);
        g_m0 = reinterpret_cast<uintptr_t>(b); g_m1 = g_m0 + nt->OptionalHeader.SizeOfImage;
    }
    if (g_m0 && r >= g_m0 && r < g_m1) { g_caixa = c; g_alca = *h; }
    return o_modify(c, e, h, f);
}

// Terceira pessoa: a camera fica atras do corpo, entao a lampada vai para o ombro esquerdo dele (osso L UpperArm).
FCSE::Relocation<uint8_t*> g_entrada{FCSE::Pattern("56 8B F1 74 0A 88 46 04 88 46 05 5E C2 08 00 8B 4E 20 3B C8 74 4A ?? ?? ?? ?? ?? F6 40 04 40 74 11")};
uint8_t* g_peao = nullptr; DWORD g_peaoEm = 0;                    // o personagem, visto a cada quadro no passo de controles
void Entrada(FCSE_MidHookContext* x) { g_peao = reinterpret_cast<uint8_t*>(x->ecx); g_peaoEm = GetTickCount(); }
bool OmbroDoCorpo(float* p) {
    if (!g_peao || GetTickCount() - g_peaoEm > 250) return false;
    uint8_t* dados = Field<uint8_t*>(g_peao, 0x10); if (!dados || (Field<uint8_t>(dados, 0x2D4) & 0x80)) return false;      // 0x80: primeira pessoa
    uint8_t* grafico = Field<uint8_t*>(dados, 0x0C); auto* ent = static_cast<uint8_t*>(FCSE::ApiPointer()->EntityData->EntityOf(g_peao));
    if (!grafico || !ent) return false;
    using EsqueletoFn = uint8_t*(__fastcall*)(uint8_t*);
    uint8_t* e = Field<EsqueletoFn*>(grafico, 0)[0x78 / 4](grafico); if (!e) return false;
    uint8_t* ossos = Field<uint8_t*>(e, 0x20); const uint32_t n = Field<uint32_t>(e, 0x2C); if (!ossos || n > 512) return false;
    for (uint32_t i = 0; i < n; i++) if (Field<uint32_t>(ossos + i * 0xA0, 0) == FCSE::Crc32("L UpperArm")) {
        const float* o = &Field<float>(ossos + i * 0xA0, 0x50) + 12; const float* m = &Field<float>(ent, 0x30);
        const float l[3] = {o[0], o[1] + 0.17f, o[2] + 0.05f};                       // na frente do ombro
        for (int k = 0; k < 3; k++) p[k] = m[12 + k] + l[0] * m[k] + l[1] * m[4 + k] + l[2] * m[8 + k];
        return std::isfinite(p[0] + p[1] + p[2]);
    }
    return false;
}

void TirarLonge() { if (g_longe.i != -1 && g_caixa) g_destruir(g_caixa, nullptr, g_longe.i, g_longe.g); g_longe = {-1, -1}; }
void Apagar() { TirarLonge(); g_facho.Publish(Facho{}); g_seguindo = false; g_alca = {-1, -1}; g_peao = nullptr; }

void Ouvir(const char*, const void* dado, size_t n, void*) {
    Aviso a; if (g_dentro || n != sizeof a) return;
    memcpy(&a, dado, sizeof a); if (a.versao != 1) return;
    if (!a.acesa) { Apagar(); return; }
    if (!g_ombro) { TirarLonge(); return; }
    if (g_alca.i == -1 || !g_caixa) return;
    const auto agora = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(agora - g_antes).count(), 0.0f, 0.1f); g_antes = agora; g_t += dt;
    // eixos da vista: a luz original esta no olho (+3 cm acima, 12 cm a direita)
    float d[3]; memcpy(d, a.dir, 12); Norm(d);
    float lado[3] = {d[1], -d[0], 0}; if (Dot(lado, lado) < 1e-4f) return; Norm(lado);
    const float cima[3] = {lado[1] * d[2] - lado[2] * d[1], lado[2] * d[0] - lado[0] * d[2], lado[0] * d[1] - lado[1] * d[0]};
    float olho[3], p[3], q[3];
    for (int i = 0; i < 3; i++) olho[i] = a.pos[i] - cima[i] * 0.03f - lado[i] * 0.12f;
    const float so = 0.01f * g_sombra, abaixo[3] = {0, 0, -1}, frente[3] = {-lado[1], lado[0], 0};
    const float pLado = kPerto[0] + (kLonge[0] - kPerto[0]) * so;
    const float pAlt = std::max(kPerto[1] + (kLonge[1] - kPerto[1]) * so, -kChao * ThirdPerson::Ray::Cast(olho, abaixo, 2.0f));
    // presa ao corpo: olhar para cima ou para baixo nao a tira do peito
    for (int i = 0; i < 3; i++) q[i] = lado[i] * pLado - abaixo[i] * pAlt + frente[i] * kFrente;
    float L = std::sqrt(Dot(q, q)), u[3] = {q[0] / L, q[1] / L, q[2] / L};
    const float livre = ThirdPerson::Ray::Cast(olho, u, L + 0.12f);          // encostado numa parede: a luz nao entra nela
    const float k = std::max(0.0f, std::min(L, livre - 0.12f));
    for (int i = 0; i < 3; i++) p[i] = olho[i] + u[i] * k;
    const bool fora3 = OmbroDoCorpo(p);
    // mira: o ponto a frente dos olhos, ou o que estiver mais perto
    const float vista = ThirdPerson::Ray::Cast(olho, d, kLongeAlc);
    const float ate = std::clamp(vista, fora3 ? 4.5f : 1.5f, 60.0f); float m[3];
    // o olho se acostuma: perto de uma parede a luz baixa, longe ela abre toda
    // mirando para cima, o centro pode passar por cima de um telhado que o feixe ainda acerta: olha tambem um pouco abaixo
    float alvo = vista;
    for (const float g : {0.07f, 0.15f}) {
        float e[3]; for (int i = 0; i < 3; i++) e[i] = d[i] - cima[i] * g; Norm(e);
        if (e[2] > -0.02f) alvo = std::min(alvo, ThirdPerson::Ray::Cast(olho, e, 40.0f));
    }
    static float s_vista = 10; s_vista += (std::min(alvo, 40.0f) - s_vista) * std::min(1.0f, dt * 5.0f);
    // olhando para o chao ela nao baixa tanto: a luz ja chega raspando, e sem forca a sombra some na terra escura
    const float chao = std::clamp((-d[2] - 0.12f) / 0.30f, 0.0f, 1.0f);
    const float perto = std::clamp(s_vista / 11.0f, 0.18f + 0.37f * chao, 1.0f), longe = std::clamp((s_vista - 2.0f) * (s_vista - 2.0f) / 784.0f, 0.01f, 1.0f);
    // parede a frente (olhar reto ou para cima, com algo ate ~25 m): a luz larga quase nao perde forca e estourava paredes claras
    const float parede = std::clamp((d[2] + 0.10f) / 0.10f, 0.0f, 1.0f) * std::clamp((30.0f - s_vista) / 10.0f, 0.0f, 1.0f);
    for (int i = 0; i < 3; i++) m[i] = olho[i] + d[i] * ate - p[i];
    Norm(m);
    // passos: o balanco do corpo mexe o facho
    float v = 0; for (int i = 0; i < 2; i++) v += (olho[i] - g_lampAnt[i]) * (olho[i] - g_lampAnt[i]);
    v = dt > 0.001f && g_seguindo ? std::min(std::sqrt(v) / dt, 6.0f) : 0.0f; memcpy(g_lampAnt, olho, 12);
    static float s_v = 0; s_v += (v - s_v) * std::min(1.0f, dt * 5.0f);
    const float am = 0.0025f + 0.0045f * s_v, fr = 1.2f + 1.35f * s_v; static double s_f = 0; s_f += dt * fr;
    const float bx = am * std::sin(static_cast<float>(std::fmod(s_f, 6283.185))), by = am * 0.7f * std::sin(static_cast<float>(std::fmod(2 * s_f, 6283.185)));
    for (int i = 0; i < 3; i++) m[i] += lado[i] * bx + cima[i] * by;
    Norm(m);
    if (!g_seguindo || Dot(m, g_dir) < 0.5f) { memcpy(g_dir, m, 12); g_seguindo = true; }
    else { const float w = 1.0f - std::exp(-dt / kAtraso); for (int i = 0; i < 3; i++) g_dir[i] += (m[i] - g_dir[i]) * w; Norm(g_dir); }
    // cone: centro forte e borda larga e macia, a partir do tamanho escolhido no menu do Flashlight
    const float fora = std::min(a.cone * 1.75f, 1.45f), dentro = a.cone * 0.35f;
    const Tom tom = Cor(g_tom);
    uint8_t* luz = o_modify(g_caixa, nullptr, &g_alca, true); if (!luz) return;
    memcpy(luz + kPos, p, 12); memcpy(luz + kDir, g_dir, 12); memcpy(luz + kCor, tom.c, 12);
    const float base = Field<float>(luz, kForca) / 3.0f;                      // 0 a 1: o acender do Flashlight
    float up[3]; memcpy(up, luz + kCima, 12);
    Field<float>(luz, kForca) *= kGanho * perto * (1.0f - 0.48f * parede); Field<float>(luz, kAlcance) = kAlc;
    Field<float>(luz, kFora) = fora; Field<float>(luz, kDentro) = dentro;
    Facho f{true, {}, {}, fora, dentro, Field<float>(luz, kForca)}; memcpy(f.pos, p, 12); memcpy(f.dir, g_dir, 12); g_facho.Publish(f);
    if (g_longe.i == -1) g_criar(g_caixa, nullptr, &g_longe, false);
    if (uint8_t* l = g_longe.i != -1 ? o_modify(g_caixa, nullptr, &g_longe, true) : nullptr) {
        Field<int32_t>(l, kTipo) = 3; Field<uint8_t>(l, kAcesa) = 1;
        memcpy(l + kPos, p, 12); memcpy(l + kDir, g_dir, 12); memcpy(l + kCima, up, 12); memcpy(l + kCor, tom.c, 12);
        Field<float>(l, kAlcance) = kLongeAlc; Field<float>(l, kForca) = kLongeForca * base * longe;
        Field<uint8_t>(l, kSombra) = 0;   // nunca pede: das duas so uma recebe sombra, a que vier antes na lista do motor, e a ordem muda ao religar
        Field<float>(l, kFora) = kLongeFora; Field<float>(l, kDentro) = kLongeDentro;
    }
    // os soldados veem a luz onde ela esta; o cone avisado e a parte clara (a borda quase apagada nao conta)
    memcpy(a.pos, p, 12); memcpy(a.dir, g_dir, 12); a.cone = vista > 40.0f ? 0.30f : (fora + dentro) * 0.5f; a.alcance = vista > 40.0f ? 100.0f : 38.0f;
    g_dentro = true; FCSE::ApiPointer()->Send(kCanal, &a, sizeof a); g_dentro = false;
}

// luz do ambiente + sol/lua do quadro (mesmo ponto lido pelo Combat Overhaul): o desenho da lente some de dia
FCSE::Relocation<uint8_t*> g_luzPronta{FCSE::Pattern("?? ?? ?? ?? ?? ?? ?? ?? ?? 0F 28 8C 24 B0 00 00 00 F3 0F 11 44 24 1C F3 0F 11 44 24 18")};
void LuzPronta(FCSE_MidHookContext* x) {
    auto* l = reinterpret_cast<uint8_t*>(x->esp + 0x70);
    auto b = [&](ptrdiff_t em) { const float* c = reinterpret_cast<const float*>(l + em); return .3f * c[0] + .59f * c[1] + .11f * c[2]; };
    const float t = b(0x40) * Field<float>(l, 0x30) + std::max(b(0x10), b(0x20)) * Field<float>(l, 0x04);
    if (std::isfinite(t)) g_luz = t;
}
// ---- facho no ar (thread do desenho)
IDirect3DDevice9* g_dono = nullptr; IDirect3DPixelShader9 *g_ps = nullptr, *g_psL = nullptr; bool g_recusou = false;
void Desenhar(const ThirdPerson::SkyPass::Pass& s) {
    static const bool medir = GetEnvironmentVariableW(L"EW_LANTERNA_FPS", nullptr, 0) != 0;
    if (medir) { static DWORD t1 = GetTickCount(); static int n = 0; n++; const DWORD x = GetTickCount() - t1; Facho q{};
        if (x >= 2000) { g_facho.Latest(q); FCSE::Logf("fps %.1f %s", n * 1000.0 / x, q.acesa ? "acesa" : "apagada"); t1 += x; n = 0; } }
    Facho f; if (!g_facho.Latest(f) || !f.acesa) return;
    IDirect3DTexture9* prof = ThirdPerson::SceneDepth::Texture(s.viewport.Width, s.viewport.Height); if (!prof) return;
    IDirect3DDevice9* d = s.device;
    if (d != g_dono) { ThirdPerson::Release(g_ps); ThirdPerson::Release(g_psL); g_dono = d; g_recusou = false; }
    if (!g_ps && !g_recusou) {
        std::vector<DWORD> t(sizeof(g_facho_ps) / 4); memcpy(t.data(), g_facho_ps, t.size() * 4);
        std::vector<DWORD> u(sizeof(g_lente_ps) / 4); memcpy(u.data(), g_lente_ps, u.size() * 4);
        g_recusou = FAILED(d->CreatePixelShader(t.data(), &g_ps)) || FAILED(d->CreatePixelShader(u.data(), &g_psL)); FCSE::Logf("facho no ar: shader %s", g_recusou ? "recusado" : "pronto");
    }
    if (!g_ps || !g_psL) return;
    IDirect3DStateBlock9* salvo = nullptr; if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &salvo))) return;
    const auto& v = s.view; static const auto t0 = std::chrono::steady_clock::now();
    const float tempo = std::fmod(std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count(), 1000.0f);
    const Tom tom = Cor(g_tom);
    float c[] = {v.halfWidth, v.halfHeight, v.viewDistance, 0.0009f * g_ar * f.forca,
        v.right[0], v.right[1], v.right[2], 0, v.up[0], v.up[1], v.up[2], 0, v.forward[0], v.forward[1], v.forward[2], 0,
        f.pos[0] - v.eye[0], f.pos[1] - v.eye[1], f.pos[2] - v.eye[2], 20.0f,
        f.dir[0], f.dir[1], f.dir[2], std::cos(f.fora * 0.42f), tom.c[0], tom.c[1], tom.c[2], std::cos(f.dentro * 0.5f),
        v.eye[0], v.eye[1], v.eye[2], tempo};
    d->SetPixelShaderConstantF(0, c, sizeof c / 16); d->SetPixelShader(g_ps); d->SetVertexShader(nullptr); d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetTexture(0, prof);
    for (auto [e, x] : {std::pair{D3DSAMP_ADDRESSU, (DWORD)D3DTADDRESS_CLAMP}, {D3DSAMP_ADDRESSV, (DWORD)D3DTADDRESS_CLAMP}, {D3DSAMP_MAGFILTER, (DWORD)D3DTEXF_POINT},
                        {D3DSAMP_MINFILTER, (DWORD)D3DTEXF_POINT}, {D3DSAMP_MIPFILTER, (DWORD)D3DTEXF_NONE}, {D3DSAMP_SRGBTEXTURE, (DWORD)FALSE}}) d->SetSamplerState(0, e, x);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0); d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    for (auto [e, x] : {std::pair{D3DRS_ZENABLE, (DWORD)D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, (DWORD)FALSE}, {D3DRS_STENCILENABLE, (DWORD)FALSE}, {D3DRS_CULLMODE, (DWORD)D3DCULL_NONE},
                        {D3DRS_FOGENABLE, (DWORD)FALSE}, {D3DRS_SCISSORTESTENABLE, (DWORD)FALSE}, {D3DRS_CLIPPLANEENABLE, (DWORD)0}, {D3DRS_SRGBWRITEENABLE, (DWORD)FALSE},
                        {D3DRS_ALPHATESTENABLE, (DWORD)FALSE}, {D3DRS_ALPHABLENDENABLE, (DWORD)TRUE}, {D3DRS_BLENDOP, (DWORD)D3DBLENDOP_ADD}, {D3DRS_SRCBLEND, (DWORD)D3DBLEND_ONE},
                        {D3DRS_DESTBLEND, (DWORD)D3DBLEND_ONE}, {D3DRS_COLORWRITEENABLE, (DWORD)7}}) d->SetRenderState(e, x);
    const float l = s.viewport.X - .5f, t = s.viewport.Y - .5f, r = l + s.viewport.Width, b = t + s.viewport.Height;
    const float q[4][6] = {{l, t, 0, 1, 0, 0}, {r, t, 0, 1, 1, 0}, {l, b, 0, 1, 0, 1}, {r, b, 0, 1, 1, 1}};
    const float noite = std::clamp(1.0f - (g_luz - 0.6f) / 1.0f, 0.0f, 1.0f);
    if (g_lente && noite > 0) {                                   // desenho da lente: 2 x cena x desenho
        const float mc = c[27], mt = c[31]; c[27] = std::tan(f.fora * 0.5f); c[31] = 0.01f * g_lente * noite;
        d->SetPixelShaderConstantF(0, c, sizeof c / 16); d->SetPixelShader(g_psL);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_DESTCOLOR); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_SRCCOLOR);
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, 24);
        c[27] = mc; c[31] = mt; d->SetPixelShaderConstantF(0, c, sizeof c / 16); d->SetPixelShader(g_ps);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    }
    if (g_ar) d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, 24);
    salvo->Apply(); salvo->Release();
}
void __cdecl MudaOmbro(const FCSE_SettingValue* v, void*) { g_ombro = v->asCheckbox; if (!g_ombro) g_facho.Publish(Facho{}); }
void __cdecl MudaSombra(const FCSE_SettingValue* v, void*) { g_sombra = v->asSlider; }
void __cdecl MudaTom(const FCSE_SettingValue* v, void*) { g_tom = v->asSlider; }
void __cdecl MudaLente(const FCSE_SettingValue* v, void*) { g_lente = v->asSlider; }
void __cdecl MudaAr(const FCSE_SettingValue* v, void*) { g_ar = v->asSlider; }
}

extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION || !FCSE::Bind(api)) return false;
    const uint8_t* h = g_farol.get();
    if (!h || h[0x41] != 0xB9 || h[0x5F] != 0xE8 || h[0x46] != 0xE8 || !g_destruir) { FCSE::Logf("lanterna: chamadas da luz nao encontradas; fica a lanterna original"); return false; }
    void* alvo = const_cast<uint8_t*>(h) + 0x5F + 5 + *reinterpret_cast<const int32_t*>(h + 0x60);
    g_criar = reinterpret_cast<CreateFn>(const_cast<uint8_t*>(h) + 0x46 + 5 + *reinterpret_cast<const int32_t*>(h + 0x47));
    if (!api->Hook(alvo, reinterpret_cast<void*>(&Modify), reinterpret_cast<void**>(&o_modify))) return false;
    ThirdPerson::Ray::Install();
    if (ThirdPerson::SceneDepth::Install()) ThirdPerson::SkyPass::Install(&Desenhar);
    ApplyGrassSpotLightFix();
    if (!g_entrada || !api->MidHook(g_entrada.get() + 0x16, &Entrada)) FCSE::Logf("controles nao encontrados: em terceira pessoa a luz sai da camera");
    if (!g_luzPronta || !api->MidHook(g_luzPronta.get(), &LuzPronta)) FCSE::Logf("luz do quadro nao encontrada: o desenho da lente fica igual de dia");
    api->Listen(kCanal, &Ouvir, nullptr);
    const bool pt = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE;
    const FCSE_Setting s[] = {{pt ? "Lanterna no ombro" : "Shoulder-mounted flashlight", FCSE_CHECKBOX(true), &MudaOmbro, nullptr},
                              {pt ? "Facho visivel no ar" : "Visible beam in the air", FCSE_SLIDER(35), &MudaAr, nullptr, nullptr, 0, 0, 100},
                              {pt ? "Desenho da lente (aneis)" : "Lens pattern (rings)", FCSE_SLIDER(70), &MudaLente, nullptr, nullptr, 0, 0, 100},
                              {pt ? "Cor da luz (amarelada a azul)" : "Light colour (warm to blue)", FCSE_SLIDER(60), &MudaTom, nullptr, nullptr, 0, 0, 100},
                              {pt ? "Tamanho das sombras" : "Shadow size (lamp distance)", FCSE_SLIDER(70), &MudaSombra, nullptr, nullptr, 0, 0, 100}};
    api->RegisterSettings(pt ? "Lanterna de ombro" : "Shoulder flashlight", s, 5);
    FCSE::Logf("lanterna de ombro pronta"); return true;
}
