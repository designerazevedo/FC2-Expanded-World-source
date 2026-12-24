// Maos dos mortos (0.7 n): os dedos nao fazem parte do ragdoll e voltavam a mao aberta e esticada. A cada quadro,
// dobra os dedos de cada morto (ate 32 corpos) logo depois do trabalho de pose do jogo, como uma mao relaxada.
// O sentido e escolhido por mao (a esquerda e espelho da direita).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <unordered_map>
#include <iterator>
#include "fcse_api.h"
#include "dunia/entity.h"
#include "dunia/skeleton.h"
#include "dunia/game.h"
#include "dunia/ai.h"
namespace {
using namespace Dunia;
struct Morto { uint64_t id; DWORD quando; };
std::vector<Morto> g; CRITICAL_SECTION cs;
CFCXCountersComponentAI::DamageHealthFn o_dano = nullptr;
float g_ang = 0.5f; int g_eixo = 2;  // radianos por junta (0,5 aprovado nas fotos de 18/12) e eixo local
float Vida(void* c) { auto* k = Field<uint8_t*>(c, 0x44); return k ? Field<float>(k, 0x10) : 0.0f; }
void __fastcall Dano(void* c, void*, const uint8_t* s) {
    const float a = Vida(c); uint8_t* e = CEntityComponent::EntityOf(c);
    const uint64_t id = e ? CEntity::Id(e) : 0;
    o_dano(c, nullptr, s);
    if (a > 0 && Vida(c) <= 0 && id) { EnterCriticalSection(&cs); if (g.size() >= 32) g.erase(g.begin()); g.push_back({id, GetTickCount()}); LeaveCriticalSection(&cs); }
}
// matrizes 4x4 em linhas (vetor * matriz): modelo do filho = local * modelo do pai
void Mul(const float* a, const float* b, float* o) { for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { float s = 0; for (int k = 0; k < 4; k++) s += a[r * 4 + k] * b[k * 4 + c]; o[r * 4 + c] = s; } }
void Gira(int eixo, float t, float* m) {  // matriz de rotacao no eixo local
    for (int i = 0; i < 16; i++) m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    const float c = std::cos(t), s = std::sin(t); int a = (eixo + 1) % 3, b = (eixo + 2) % 3;
    m[a * 4 + a] = c; m[a * 4 + b] = s; m[b * 4 + a] = -s; m[b * 4 + b] = c;
}
std::unordered_map<uint8_t*, std::vector<float>> g_orig;  // local original de cada dedo (por osso)
[[maybe_unused]] void Dobra(uint8_t* sk) {
    const int n = CSkeletonObject::BoneCount(sk); if (n <= 0 || n > 300) return;
    std::vector<int> pai(n), filhos(n, 0), neto(n, 0);
    for (int i = 0; i < n; i++) { pai[i] = Field<int32_t>(CSkeletonObject::Bone(sk, i), CSkeletonObject::kBoneParent); if (pai[i] >= 0 && pai[i] < n) filhos[pai[i]]++; }
    for (int i = 0; i < n; i++) if (pai[i] >= 0 && pai[i] < n && filhos[i] > 0) neto[pai[i]]++;
    // mao: osso com 4 ou mais filhos que tem filhos (os dedos); dedo: descendente da mao
    std::vector<int> nivel(n, 0);  // 0 = nao e dedo; 1 = primeira junta do dedo...
    for (int i = 0; i < n; i++) { int p = pai[i], d = 1;
        while (p >= 0 && p < n && d < 6) { if (neto[p] >= 4) { nivel[i] = d; break; } p = pai[p]; d++; } }
    for (int i = 0; i < n; i++) if (nivel[i]) {   // em ordem: pais antes dos filhos (o esqueleto ja vem assim)
        uint8_t* b = CSkeletonObject::Bone(sk, i); const float* loc = reinterpret_cast<float*>(b + CSkeletonObject::kBoneLocal);
        bool polegar = false; { int p = pai[i]; int r = i; while (p >= 0 && nivel[p]) { r = p; p = pai[p]; } int primeiro = -1; for (int k = 0; k < n; k++) if (pai[k] == p) { primeiro = k; break; } polegar = (r == primeiro); }
        float R[16]; Gira(g_eixo, g_ang * (polegar ? 0.4f : 1.0f) * (nivel[i] == 1 ? 0.8f : 1.0f), R);
        float novo[16]; Mul(R, loc, novo);
        const float* pm = reinterpret_cast<float*>(CSkeletonObject::Bone(sk, pai[i]) + CSkeletonObject::kBoneModel);
        Mul(novo, pm, reinterpret_cast<float*>(b + CSkeletonObject::kBoneModel));
    }
}
void DobraPosada(uint8_t* sk);
std::unordered_map<uint8_t*, DWORD> g_esq; CRITICAL_SECTION cs2;
CSkeletonObject::UpdateFn o_sk = nullptr; long g_chamadas = 0;
void __fastcall Sk(void* sk, void* u) {
    bool meu = false; EnterCriticalSection(&cs2); meu = g_esq.count(static_cast<uint8_t*>(sk)) > 0; LeaveCriticalSection(&cs2);
    o_sk(sk, u);
    if (meu) DobraPosada(static_cast<uint8_t*>(sk));
}
CSkeletonObject::UpdateJobFn o_job = nullptr; long g_jobs = 0;
void Inv(const float* m, float* o) {  // inversa de matriz rigida (linhas)
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) o[r * 4 + c] = m[c * 4 + r];
    o[3] = o[7] = o[11] = 0; o[15] = 1;
    for (int c = 0; c < 3; c++) o[12 + c] = -(m[12] * o[c] + m[13] * o[4 + c] + m[14] * o[8 + c]);
}
// dobra os dedos nas matrizes posadas, ja montadas pelo trabalho do jogo
void DobraPosada(uint8_t* sk) {
    const int n = CSkeletonObject::BoneCount(sk); if (n <= 0 || n > 300) return;
    std::vector<int> pai(n), filhos(n, 0), neto(n, 0);
    for (int i = 0; i < n; i++) { pai[i] = Field<int32_t>(CSkeletonObject::Bone(sk, i), CSkeletonObject::kBoneParent); if (pai[i] >= 0 && pai[i] < n) filhos[pai[i]]++; }
    for (int i = 0; i < n; i++) if (pai[i] >= 0 && pai[i] < n && filhos[i] > 0) neto[pai[i]]++;
    std::vector<int> nivel(n, 0);
    for (int i = 0; i < n; i++) { int p = pai[i];
        if (p >= 0 && p < n && neto[p] == 5 && filhos[p] == 5) nivel[i] = 1;
        else if (p >= 0 && p < n && nivel[p] && nivel[p] < 3) nivel[i] = nivel[p] + 1; }
    std::vector<float> orig(static_cast<size_t>(n) * 16);
    for (int i = 0; i < n; i++) if (nivel[i] || (filhos[i] == 5 && neto[i] == 5)) { const float* m = reinterpret_cast<float*>(CSkeletonObject::Bone(sk, i) + CSkeletonObject::kBoneModel); for (int k = 0; k < 16; k++) orig[i * 16 + k] = m[k]; }
    std::vector<float> sinal(n, 1.0f); std::vector<int> ordem(n, 0);
    for (int h = 0; h < n; h++) { if (!(filhos[h] == 5 && neto[h] == 5)) continue;
        int f[5], c = 0; for (int k = 0; k < n && c < 5; k++) if (pai[k] == h) f[c++] = k; if (c < 5) continue;
        // cada dedo pelo nome do osso: na esquerda o polegar e o primeiro filho da mao, na direita e o ultimo
        static const uint32_t kNome[2][5] = {
            {FCSE::Crc32("L Thumb01"), FCSE::Crc32("L Index01"), FCSE::Crc32("L Middle01"), FCSE::Crc32("L Ring01"), FCSE::Crc32("L Pinky01")},
            {FCSE::Crc32("R Thumb01"), FCSE::Crc32("R Index01"), FCSE::Crc32("R Middle01"), FCSE::Crc32("R Ring01"), FCSE::Crc32("R Pinky01")}};
        for (int k = 0; k < 5; k++) { const uint32_t nome = Field<uint32_t>(CSkeletonObject::Bone(sk, f[k]), 0); ordem[f[k]] = 0;
            for (int d = 0; d < 5; d++) if (nome == kNome[0][d] || nome == kNome[1][d]) ordem[f[k]] = d; }
        // os eixos da mao direita sao o espelho (x, y, -z) dos da esquerda: girar em z no MESMO sentido fecha as duas
        const float sg = 1.0f;
        for (int k = 0; k < n; k++) { int r = k; while (r >= 0 && nivel[r] && pai[r] != h) r = pai[r]; if (r >= 0 && nivel[k] && pai[r] == h) sinal[k] = sg; }
    }
    for (int i = 0; i < n; i++) if (nivel[i]) {
        const int p = pai[i]; float* pm = reinterpret_cast<float*>(CSkeletonObject::Bone(sk, p) + CSkeletonObject::kBoneModel);
        if (!nivel[p]) for (int k = 0; k < 16; k++) orig[p * 16 + k] = pm[k];
        float ip[16], loc[16], R[16], t[16]; Inv(&orig[p * 16], ip); Mul(&orig[i * 16], ip, loc);
        bool polegar = false; { int q = p; while (nivel[q]) q = pai[q]; int r = i; while (nivel[pai[r]]) r = pai[r]; for (int k = 0; k < n; k++) if (pai[k] == q) { polegar = (k == r); break; } }
        int r0 = i; while (nivel[pai[r0]]) r0 = pai[r0];
        static const float kDedo[5] = {0.0f, 0.75f, 0.9f, 1.0f, 1.15f};  // polegar (sem dobra: o eixo dele e outro e ficava torto na direita), indicador ... minimo
        Gira(g_eixo, sinal[i] * g_ang * kDedo[ordem[r0] % 5] * (nivel[i] == 1 ? 0.7f : 1.0f), R); (void)polegar;
        Mul(R, loc, t); Mul(t, pm, reinterpret_cast<float*>(CSkeletonObject::Bone(sk, i) + CSkeletonObject::kBoneModel));
        ++g_chamadas;
    }
}
void __cdecl Job(void* ctx) {
    o_job(ctx);
    ++g_jobs;
    const uint32_t* job = *static_cast<uint32_t**>(ctx); if (!job) return;
    uint8_t* sk = reinterpret_cast<uint8_t*>(job[5 + job[0] + job[1] + job[2]]);
    bool meu = false; EnterCriticalSection(&cs2); meu = g_esq.count(sk) > 0; LeaveCriticalSection(&cs2);
    if (meu) DobraPosada(sk);
}
CCryEngine::UpdateFn o_up = nullptr;
void __fastcall Up(void* e, void* u, uint32_t fl) {
    o_up(e, u, fl);
    EnterCriticalSection(&cs2); for (auto it = g_esq.begin(); it != g_esq.end();) it = GetTickCount() - it->second > 3000 ? g_esq.erase(it) : std::next(it); LeaveCriticalSection(&cs2);
    EnterCriticalSection(&cs); std::vector<Morto> v = g; LeaveCriticalSection(&cs);
    for (auto& m : v) {
        if (GetTickCount() - m.quando < 150) continue;
        void* p = CEntitySystem::ProxyOf(m.id); if (!p) continue;
        if (uint8_t* e2 = CEntityProxy::EntityOf(p)) if (uint8_t* gr = CEntity::Component(e2, CGraphicComponent::kClassId))
            if (uint8_t* s = Slot<CGraphicComponent::GetSkeletonFn>(gr, CGraphicComponent::kGetSkeletonSlot)(gr)) { EnterCriticalSection(&cs2); g_esq[s] = GetTickCount(); LeaveCriticalSection(&cs2); }
        CEntityProxy::DecRef(p);
    }
}
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (!FCSE::Bind(api)) return false;
    InitializeCriticalSection(&cs); InitializeCriticalSection(&cs2);
    if (!api->Hook((void*)CSkeletonObject::UpdateJob.address(), (void*)&Job, (void**)&o_job)) FCSE::Logf("maos: trabalho do esqueleto nao achado");
    if (!api->Hook((void*)CSkeletonObject::Update.address(), (void*)&Sk, (void**)&o_sk)) FCSE::Logf("maos: reconstrucao do esqueleto nao achada");
    const bool ok = api->Hook((void*)CFCXCountersComponentAI::DamageHealth.address(), (void*)&Dano, (void**)&o_dano) &&
                    api->Hook((void*)CCryEngine::Update.address(), (void*)&Up, (void**)&o_up);
    FCSE::Logf("maos: %s", ok ? "ligado" : "falhou"); return ok;
}
