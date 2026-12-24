// Sangue e corpos: todo tiro que acerta um corpo respinga atras e pinga no chao, todo morto deixa uma poca em volta do corpo, e a
// fisica (ragdoll) recebe a forca inteira da bala. Usa as pecas do Combat Overhaul (src/engine); os ganchos se somam.
#include "engine/bullets.h"
#include "engine/damage.h"
#include "engine/game.h"
#include "engine/impacts.h"
#include "engine/memory.h"
#include "engine/ray.h"
#include "fcse_api.h"
#include "dunia/entity.h"
#include "dunia/game.h"
#include "dunia/skeleton.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>
using namespace CombatOverhaul;
namespace CombatOverhaul::Impacts {
void SpawnOnEntity(const void* record, uint64_t entity, uint32_t part, uint32_t material, const float p[3], const float n[3], const float up[3]);
}
namespace {
// Com o Blood Diamond 2 no jogo, respingos, pocas e corpos queimados sao dele; os nossos so valem sem ele.
bool ComBD() { static const bool ha = GetModuleHandleW(L"BloodDiamond.dll") != nullptr; return ha; }   // perguntado ja em jogo, com todos os plugins carregados
Bullets::ApplyBulletFn o_bala = nullptr;
Bullets::SpawnPuffFn o_acerto = nullptr;
Damage::StimHandlerFn o_dano = nullptr;
constexpr uint32_t kJato = FCSE::Crc32("Sangue.Jato"), kGotas = FCSE::Crc32("Sangue.Gotas"), kPoca = FCSE::Crc32("Sangue.Poca"), kFerida = FCSE::Crc32("Sangue.Ferida"), kFeridaP = FCSE::Crc32("Sangue.FeridaP");
thread_local const float* t_dir = nullptr;
DWORD g_janela = 0; constexpr uint32_t g_carne = 10; int g_chumbo = 0, g_marcas = 0, g_acertos = 0, g_mortos = 0, g_total = 0;

bool Cabe() {                                   // espingarda: no maximo 6 marcas a cada 0,15 s
    const DWORD t = GetTickCount();
    if (t - g_janela > 150) { g_janela = t; g_marcas = 0; }
    return g_marcas++ < 6;
}
float Acaso(float a) { return a * (2.0f * rand() / RAND_MAX - 1.0f); }
void Marca(uint32_t nome, const float de[3], float x, float y, float z, float alcance) {
    const float n = std::sqrt(x * x + y * y + z * z);
    if (!(n > 0.001f)) return;
    const float d[3] = {x / n, y / n, z / n};
    Ray::Hit s;
    if (Ray::FirstSurface(de, d, alcance, s)) { Impacts::SpawnDecal(Impacts::Record(nome), s); g_total++; }
}
// Buraco de bala no corpo, vivo ou morto, em qualquer personagem menos o jogador (a marca ficaria presa na tela).
// O jogo prende a marca ao lugar da entidade e nao ao osso: se o soldado se agacha ela cai na cabeca, na arma ou some, e
// por isso a original so dura 1 s. Aqui a ferida guarda o lugar em relacao ao osso atingido e e posta de novo a cada
// quadro, com vida de um quadro so, no lugar em que o osso esta.
struct Ferida { uint64_t id; uint32_t parte, material; int osso; float p[3], n[3], u[3]; DWORD quando; bool fina; float ant[3]; bool temAnt; };
std::vector<Ferida> g_lista; std::mutex g_ml; int g_feridas = 0;
constexpr size_t kMaximo = 120; constexpr int kPorCorpo = 14; constexpr DWORD kDura = 180000; constexpr float kLonge = 60.0f;
// A marca e projetada para dentro a partir do ponto dado: a roupa fica para fora do contorno que a bala acerta.
// A marca fica perto da roupa; quem a poe na frente dela e o sombreador (Lab/v06/visual_src/marca_frente.py).
constexpr float kFora = .0f;   // 6 cm para fora faziam a marca boiar vista de lado
// matrizes 4x4 em linhas (vetor * matriz), rigidas
void Ponto(const float* m, const float* a, float* o) { for (int c = 0; c < 3; c++) o[c] = a[0] * m[c] + a[1] * m[4 + c] + a[2] * m[8 + c] + m[12 + c]; }
void Direcao(const float* m, const float* a, float* o) { for (int c = 0; c < 3; c++) o[c] = a[0] * m[c] + a[1] * m[4 + c] + a[2] * m[8 + c]; }
void PontoInv(const float* m, const float* a, float* o) { const float d[3] = {a[0] - m[12], a[1] - m[13], a[2] - m[14]}; for (int r = 0; r < 3; r++) o[r] = d[0] * m[r * 4] + d[1] * m[r * 4 + 1] + d[2] * m[r * 4 + 2]; }
void DirecaoInv(const float* m, const float* a, float* o) { for (int r = 0; r < 3; r++) o[r] = a[0] * m[r * 4] + a[1] * m[r * 4 + 1] + a[2] * m[r * 4 + 2]; }
bool Normaliza(float* v) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (!(l > 1e-4f)) return false; for (int i = 0; i < 3; i++) v[i] /= l; return true; }
uint8_t* Esqueleto(void* e) {
    uint8_t* g = Dunia::CEntity::Component(e, Dunia::CGraphicComponent::kClassId);
    uint8_t* s = g ? Dunia::Slot<Dunia::CGraphicComponent::GetSkeletonFn>(g, Dunia::CGraphicComponent::kGetSkeletonSlot)(g) : nullptr;
    const int n = s ? Dunia::CSkeletonObject::BoneCount(s) : 0;
    return n > 0 && n <= 300 ? s : nullptr;
}
const float* Osso(uint8_t* s, int i) { return reinterpret_cast<const float*>(Dunia::CSkeletonObject::Bone(s, i) + Dunia::CSkeletonObject::kBoneModel); }
float Esc(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
// O contorno fisico e mais largo que o corpo desenhado: tiro de raspao deixava a marca no ar, ao lado do braco ou da perna.
// Aqui o ponto vem para perto do eixo do osso (so para o lado) e a marca vira um pouco para fora do membro. Devolve se o membro e fino.
bool Encostar(const float* a, const float* b, float* p, float* n) {
    float v[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}; const float c = std::sqrt(Esc(v, v)); if (!Normaliza(v)) return false;
    float r[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]}; float t = Esc(r, v); t = t < 0 ? 0 : t > c ? c : t;
    for (int k = 0; k < 3; k++) r[k] -= v[k] * t;
    const float raio = std::sqrt(Esc(r, r)); const bool fina = raio < .105f;
    float d[3]; const float nv = Esc(n, v); for (int k = 0; k < 3; k++) d[k] = n[k] - v[k] * nv;      // contra a bala, atravessado no osso
    if (Esc(d, d) < .09f || !Normaliza(d) || raio < .01f) return fina;
    const float f = Esc(r, d), rv = Esc(r, v); float l[3]; for (int k = 0; k < 3; k++) l[k] = r[k] - d[k] * f - v[k] * rv;
    const float lado = std::sqrt(Esc(l, l)), maximo = raio * (fina ? .40f : .72f);
    if (lado > maximo) {
        const float e = maximo / lado, fundo = fina ? std::sqrt(raio * raio - maximo * maximo) * .9f : f;
        for (int k = 0; k < 3; k++) p[k] += l[k] * (e - 1) + d[k] * (fundo > f ? fundo - f : 0);
        for (int k = 0; k < 3; k++) l[k] *= e;
    }
    for (int k = 0; k < 3; k++) n[k] = n[k] + l[k] / raio * .7f;
    Normaliza(n); return fina;
}
// O osso cujo segmento (pai -> filho) passa mais perto do ponto: o pai e quem gira esse pedaco do corpo.
int OssoPerto(uint8_t* s, const float* p, int& filho) {
    const int n = Dunia::CSkeletonObject::BoneCount(s); int melhor = -1; float menor = 1e9f;
    for (int i = 0; i < n; i++) {
        const int pai = Dunia::Field<int32_t>(Dunia::CSkeletonObject::Bone(s, i), Dunia::CSkeletonObject::kBoneParent);
        if (pai < 0 || pai >= n) continue;
        const float *a = Osso(s, pai) + 12, *b = Osso(s, i) + 12; float ab = 0, ap = 0, d = 0;
        for (int k = 0; k < 3; k++) { ab += (b[k] - a[k]) * (b[k] - a[k]); ap += (p[k] - a[k]) * (b[k] - a[k]); }
        const float t = ab > 1e-6f ? (ap < 0 ? 0 : ap > ab ? 1 : ap / ab) : 0;
        for (int k = 0; k < 3; k++) { const float x = p[k] - a[k] - t * (b[k] - a[k]); d += x * x; }
        if (d < menor) { menor = d; melhor = pai; filho = i; }
    }
    return melhor;
}
constexpr bool kFeridasPlanas = false;
void Ferir3D(const Ray::Hit& h) {
    if (!kFeridasPlanas) return;        // feridas de bala agora sao do Blood Diamond (pintadas na roupa e na pele)
    static DWORD janela = 0; static int n = 0;
    const DWORD t = GetTickCount();
    if (t - janela > 150) { janela = t; n = 0; }
    if (n >= 10) return;
    uint8_t* corpo = Ray::Body(h); const void* dono = corpo ? Game::OwnerOf(corpo) : nullptr;
    if (!dono || Game::IsPlayerEntity(dono)) return;
    uint8_t* s = Esqueleto(const_cast<void*>(dono)); if (!s) return;
    const float* w = reinterpret_cast<const float*>(&Dunia::CEntity::Matrix(dono));
    float pm[3], nm[3], um[3], nw[3] = {-t_dir[0], -t_dir[1], -t_dir[2]}; if (!Normaliza(nw)) return;
    const int e = nw[2] > .7f || nw[2] < -.7f ? 1 : 2; float uw[3] = {0, 0, 0}; uw[e] = 1;
    { const float q = nw[e]; for (int i = 0; i < 3; i++) uw[i] -= nw[i] * q; } if (!Normaliza(uw)) return;
    PontoInv(w, h.point, pm); DirecaoInv(w, nw, nm); DirecaoInv(w, uw, um);
    int filho = -1; Ferida f{Game::FullId(dono), h.part, h.material, OssoPerto(s, pm, filho), {}, {}, {}, t, false, {}, false}; if (f.osso < 0) return;
    f.fina = Encostar(Osso(s, f.osso) + 12, Osso(s, filho) + 12, pm, nm);
    { const float q = Esc(um, nm); for (int i = 0; i < 3; i++) um[i] -= nm[i] * q; } if (!Normaliza(um)) return;
    const float* b = Osso(s, f.osso); PontoInv(b, pm, f.p); DirecaoInv(b, nm, f.n); DirecaoInv(b, um, f.u);
    n++; g_feridas++;
    std::lock_guard<std::mutex> l(g_ml);
    int dele = 0, velha = -1; for (size_t i = 0; i < g_lista.size(); i++) if (g_lista[i].id == f.id) { dele++; if (velha < 0) velha = static_cast<int>(i); }
    if (dele >= kPorCorpo) g_lista.erase(g_lista.begin() + velha); else if (g_lista.size() >= kMaximo) g_lista.erase(g_lista.begin());
    g_lista.push_back(f);
}
void Feridas() {
    std::lock_guard<std::mutex> l(g_ml); const DWORD t = GetTickCount();
    static DWORD ultimo = 0; const bool parou = t - ultimo > 4000; ultimo = t;
    if (parou) { g_lista.clear(); return; }                       // carregou outro jogo: os soldados voltam inteiros
    void* eu = Game::PlayerEntity(); if (!eu) return; float pe[3]; Game::Position(eu, pe); pe[2] += 1.6f;
    const void *grande = Impacts::Record(kFerida), *pequena = Impacts::Record(kFeridaP); if (!pequena) pequena = grande;
    for (size_t i = 0; i < g_lista.size();) {
        Ferida& f = g_lista[i]; bool fora = t - f.quando > kDura;
        if (!fora) {
            void* px = Dunia::CEntitySystem::ProxyOf(f.id); uint8_t* e = Dunia::CEntityProxy::EntityOf(px);
            uint8_t* s = e ? Esqueleto(e) : nullptr;
            if (!e) fora = true;
            else if (s && f.osso < Dunia::CSkeletonObject::BoneCount(s)) {
                const float* w = reinterpret_cast<const float*>(&Dunia::CEntity::Matrix(e)); const float* b = Osso(s, f.osso);
                float a[3], p[3], n[3], u[3];
                Ponto(b, f.p, a); Ponto(w, a, p); Direcao(b, f.n, a); Direcao(w, a, n); Direcao(b, f.u, a); Direcao(w, a, u);
                // a marca so aparece no quadro seguinte: vai adiante o mesmo tanto que andou, para nao ficar para tras do corpo
                float adiante[3] = {}, q[3]; if (f.temAnt) for (int k = 0; k < 3; k++) adiante[k] = p[k] - f.ant[k];
                const float salto = std::sqrt(Esc(adiante, adiante)); for (int k = 0; k < 3; k++) { f.ant[k] = p[k]; q[k] = pe[k] - p[k]; } f.temAnt = true;
                // quase de perfil a marca (plana) passaria da borda do corpo: some
                if (Game::Distance(p, pe) < kLonge && Normaliza(n) && Normaliza(u) && (!Normaliza(q) || Esc(q, n) > (f.fina ? .62f : .50f))) {
                    for (int k = 0; k < 3; k++) p[k] += n[k] * kFora + (salto < .3f ? adiante[k] : 0);
                    Impacts::SpawnOnEntity(f.fina ? pequena : grande, f.id, f.parte, f.material, p, n, u);
                }
            }
            Dunia::CEntityProxy::DecRef(px);
        }
        if (fora) g_lista.erase(g_lista.begin() + i); else i++;
    }
}
// Poca: todo morto, por qualquer causa, deixa sangue em volta do corpo. Espera o corpo parar de cair e poe uma poca no chao
// embaixo do peito e outra embaixo da bacia. Se depois o corpo for jogado para outro lugar, poe de novo (no maximo 3 vezes).
struct Corpo { uint64_t id; DWORD morreu, mudou; float ref[3], posta[3]; int vezes; };
std::vector<Corpo> g_corpos; std::mutex g_mc; int g_pocas = 0, g_semChao = 0;
int OssoNome(uint8_t* s, uint32_t nome) {
    const int n = Dunia::CSkeletonObject::BoneCount(s);
    for (int i = 0; i < n; i++) if (Dunia::Field<uint32_t>(Dunia::CSkeletonObject::Bone(s, i), 0) == nome) return i;
    return -1;
}
bool LugarOsso(uint8_t* e, uint8_t* s, uint32_t nome, float* p) {
    const int i = s ? OssoNome(s, nome) : -1; if (i < 0) return false;
    Ponto(reinterpret_cast<const float*>(&Dunia::CEntity::Matrix(e)), Osso(s, i) + 12, p); return true;
}
bool PorPoca(const float* p) {          // se o raio cair numa arma ou caixa pequena, tenta ao lado
    static const float lado[5][2] = {{0, 0}, {.25f, 0}, {-.25f, 0}, {0, .25f}, {0, -.25f}};
    const float d[3] = {0, 0, -1}; Ray::Hit s;
    for (const auto& l : lado) {
        const float de[3] = {p[0] + l[0], p[1] + l[1], p[2] + .35f};
        if (Ray::FirstSurface(de, d, 2.5f, s) && s.normal[2] > .45f) { Impacts::SpawnDecal(Impacts::Record(kPoca), s); g_total++; g_pocas++; return true; }
    }
    g_semChao++; return false;
}
void Pocas() {
    std::lock_guard<std::mutex> l(g_mc); const DWORD t = GetTickCount();
    static DWORD ultimo = 0; const bool parou = t - ultimo > 4000; ultimo = t;
    if (parou) g_corpos.clear();                                  // carregou outro jogo
    for (size_t i = 0; i < g_corpos.size();) {
        Corpo& c = g_corpos[i]; bool fora = t - c.morreu > 90000;
        if (!fora) {
            void* px = Dunia::CEntitySystem::ProxyOf(c.id); uint8_t* e = Dunia::CEntityProxy::EntityOf(px);
            if (!e) { if (!c.vezes) PorPoca(c.ref); fora = true; }               // sumiu antes de parar
            else {
                uint8_t* s = Esqueleto(e); float b[3], q[3];
                const bool temB = LugarOsso(e, s, FCSE::Crc32("Pelvis"), b), temP = LugarOsso(e, s, FCSE::Crc32("Spine2"), q);
                if (!temB) Game::Position(e, b);
                if (Game::Distance(b, c.ref) > .05f) { for (int k = 0; k < 3; k++) c.ref[k] = b[k]; c.mudou = t; }
                const bool parado = t - c.mudou > 450 && t - c.morreu > 700, demorou = !c.vezes && t - c.morreu > 5000;
                if ((parado || demorou) && (!c.vezes || Game::Distance(b, c.posta) > 1.2f)) {
                    PorPoca(b); if (temP) PorPoca(q);
                    for (int k = 0; k < 3; k++) c.posta[k] = b[k];
                    if (++c.vezes >= 3) fora = true;
                    FCSE::Logf("sangue: poca no corpo (%d), depois de %.1f s, pocas %d, sem chao %d", c.vezes, (t - c.morreu) / 1000.0f, g_pocas, g_semChao);
                }
            }
            Dunia::CEntityProxy::DecRef(px);
        }
        if (fora) g_corpos.erase(g_corpos.begin() + i); else i++;
    }
}
void Morreu(void* dono) {
    if (!dono || Game::IsPlayerEntity(dono)) return;
    const uint64_t id = Dunia::CEntity::Id(dono); const DWORD t = GetTickCount();
    std::lock_guard<std::mutex> l(g_mc);
    for (const auto& c : g_corpos) if (c.id == id) return;
    Corpo c{id, t, t, {}, {}, 0}; Game::Position(dono, c.ref); c.ref[2] += .2f;
    if (g_corpos.size() >= 64) g_corpos.erase(g_corpos.begin());
    g_corpos.push_back(c);
}
// >>> queimado
// Morto por granada, explosivo ou fogo: manchas de carvao na cabeca, no peito, nas costas e nas pernas, presas aos ossos como as
// feridas de bala. O lugar de cada mancha e calculado na pose da hora da morte (para cima = bacia -> cabeca, lado = ombros).
constexpr uint32_t kQG = FCSE::Crc32("Sangue.Queimado"), kQP = FCSE::Crc32("Sangue.QueimadoP"), kQChao = FCSE::Crc32("Sangue.QueimadoChao");
constexpr uint32_t kExplosao = FCSE::Crc32("explosion"), kFogo1 = FCSE::Crc32("FirePropagation"), kFogo2 = FCSE::Crc32("stickyFireBurn");
struct Carvao { int osso; float p[3], n[3], u[3]; bool pequena; };
struct Torrado { uint64_t id; DWORD quando; std::vector<Carvao> m; bool chao; float ant[3]; bool temAnt; const void* ent; };
std::vector<Torrado> g_torrados; std::mutex g_mq;
struct Chama { uint64_t id; DWORD quando; }; Chama g_chamas[16] = {}; unsigned g_chama = 0;
void Cruz(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
bool PorNome(uint8_t* s, uint32_t nome, int& i, float* p) { i = OssoNome(s, nome); if (i < 0) return false; memcpy(p, Osso(s, i) + 12, 12); return true; }
void Mancha(uint8_t* s, Torrado& t, int osso, const float* meio, const float* n, float fora, const float* lado, float dl, const float* cima, float dc, bool pequena) {
    Carvao c{osso, {}, {}, {}, pequena}; float p[3], d[3], u[3]; const float* b = Osso(s, osso);
    for (int k = 0; k < 3; k++) { d[k] = n[k] + lado[k] * dl * 2.5f; p[k] = meio[k] + n[k] * fora + lado[k] * dl + cima[k] * dc; u[k] = cima[k] + lado[k] * Acaso(1.2f) + Acaso(.1f); }
    if (!Normaliza(d)) return; const float q = Esc(u, d); for (int k = 0; k < 3; k++) u[k] -= d[k] * q; if (!Normaliza(u)) return;
    PontoInv(b, p, c.p); DirecaoInv(b, d, c.n); DirecaoInv(b, u, c.u); t.m.push_back(c);
}
bool Torrar(void* dono, Torrado& t) {
    uint8_t* s = Esqueleto(dono); if (!s) return false;
    int bacia, peito, cabeca, be, bd, pe, pd; float B[3], S[3], H[3], E[3], D[3], PE[3], PD[3];
    if (!PorNome(s, FCSE::Crc32("Pelvis"), bacia, B) || !PorNome(s, FCSE::Crc32("Spine2"), peito, S) || !PorNome(s, FCSE::Crc32("Head"), cabeca, H) ||
        !PorNome(s, FCSE::Crc32("L UpperArm"), be, E) || !PorNome(s, FCSE::Crc32("R UpperArm"), bd, D)) return false;
    float cima[3], lado[3], frente[3], tras[3];
    for (int k = 0; k < 3; k++) { cima[k] = (E[k] + D[k]) * .5f - B[k]; lado[k] = D[k] - E[k]; }
    if (!Normaliza(cima)) return false; { const float q = Esc(lado, cima); for (int k = 0; k < 3; k++) lado[k] -= cima[k] * q; } if (!Normaliza(lado)) return false;
    Cruz(cima, lado, frente); for (int k = 0; k < 3; k++) tras[k] = -frente[k];
    float T[3], V[3]; for (int k = 0; k < 3; k++) { T[k] = (E[k] + D[k]) * .5f; V[k] = (T[k] + B[k]) * .5f; }        // ombros; barriga
    for (const float* n : {frente, tras}) {
        const float f = .10f;
        // grupo de 5 marcas menores sobrepostas: os centros vermelhos se fundem numa ferida so, irregular
        Mancha(s, t, peito, V, n, f, lado, Acaso(.02f), cima, .10f + Acaso(.02f), false);
        for (const float dl : {-.05f, .05f}) for (const float dc : {.05f, .15f}) Mancha(s, t, peito, V, n, f, lado, dl + Acaso(.03f), cima, dc + Acaso(.03f), false);
    }
    // cabeca: frente, nuca e os dois lados
    float ch[3], lh[3], fh[3], th[3], mh[3]; for (int k = 0; k < 3; k++) { ch[k] = H[k] - T[k]; lh[k] = lado[k]; }
    if (Normaliza(ch)) { const float q = Esc(lh, ch); for (int k = 0; k < 3; k++) lh[k] -= ch[k] * q; } if (!Normaliza(lh)) return false;
    Cruz(ch, lh, fh); for (int k = 0; k < 3; k++) { th[k] = -fh[k]; mh[k] = -lh[k]; }
    const float z[3] = {0, 0, 0};
    (void)fh; (void)th;        // cabeca sem marca: curva demais, a marca sobrava no ar
    (void)z; (void)mh;
    // pernas: coxa e canela, frente e tras
    static const uint32_t nomes[2][3] = {{FCSE::Crc32("L Thigh"), FCSE::Crc32("L Calf"), FCSE::Crc32("L Foot")}, {FCSE::Crc32("R Thigh"), FCSE::Crc32("R Calf"), FCSE::Crc32("R Foot")}};
    for (const auto& l : nomes) for (int parte = 0; parte < 2; parte++) {
        int a, b; float A[3], Z[3]; if (!PorNome(s, l[parte], a, A) || !PorNome(s, l[parte + 1], b, Z)) continue;
        float eixo[3], meio[3], n[3], w[3]; for (int k = 0; k < 3; k++) { eixo[k] = Z[k] - A[k]; meio[k] = A[k] + eixo[k] * .5f; w[k] = lado[k]; }
        if (!Normaliza(eixo)) continue; const float q = Esc(w, eixo); for (int k = 0; k < 3; k++) w[k] -= eixo[k] * q; if (!Normaliza(w)) continue;
        Cruz(w, eixo, n); float m[3]; for (int k = 0; k < 3; k++) m[k] = -n[k];
        const float f = parte ? .035f : .05f;
        for (const float c : {-.045f, .045f}) { Mancha(s, t, a, meio, n, f, w, Acaso(.025f), eixo, c + Acaso(.03f), true); Mancha(s, t, a, meio, m, f, w, Acaso(.025f), eixo, c + Acaso(.03f), true); }
    }
    return true;
}
void Marcar(void* dono, uint64_t id, DWORD t, int tipo, uint32_t det) {
    for (const auto& x : g_torrados) if (x.id == id) return;
    Torrado x{id, t, {}, false, {}, false, dono}; const bool ok = Torrar(dono, x);
    FCSE::Logf("sangue: queimado (tipo %d, detalhe %08X): %d manchas%s", tipo, det, static_cast<int>(x.m.size()), ok ? "" : ", esqueleto sem os ossos");
    if (x.m.empty()) return; if (g_torrados.size() >= 10) g_torrados.erase(g_torrados.begin()); g_torrados.push_back(std::move(x));
}
void Queimou(void* dono, const uint8_t* stim, bool morreu) {        // chamado em todo dano que pega num soldado ou civil, com o dano ja feito
    if (!dono || Game::IsPlayerEntity(dono)) return;
    const uint32_t det = *reinterpret_cast<const uint32_t*>(stim + 0x44); const int tipo = Damage::Type(stim);
    const bool queima = tipo == 7 || det == kExplosao || det == kFogo1 || det == kFogo2;
    const uint64_t id = Game::FullId(dono); const DWORD t = GetTickCount(); std::lock_guard<std::mutex> l(g_mq); Chama* h = nullptr;
    for (auto& c : g_chamas) if (c.id == id) h = &c;
    if (queima && !morreu) { if (!h) { h = &g_chamas[g_chama++ & 15]; h->id = id; } h->quando = t; return; }
    if (!morreu) return;
    const bool antes = h && t - h->quando < 10000; if (h) h->id = 0;
    if (queima || antes) Marcar(dono, id, t, tipo, det);
}
// No fogo a vida escorre sozinha depois da ultima chama, sem golpe final: acompanha quem pegou fogo ate a vida zerar.
void Chamas() {
    static DWORD ultimo = 0; const DWORD t = GetTickCount(); if (t - ultimo < 200) return; ultimo = t;
    for (auto& c : g_chamas) {
        if (!c.id) continue; if (t - c.quando > 45000) { c.id = 0; continue; }
        void* px = Dunia::CEntitySystem::ProxyOf(c.id); uint8_t* e = Dunia::CEntityProxy::EntityOf(px);
        if (!e) c.id = 0;
        else if (const uint8_t* v = Dunia::CEntity::Component(e, FCSE::Crc32("CCountersComponent")); v && Damage::Health(v) <= 0.0f) { const uint64_t id = c.id; c.id = 0; Morreu(e); Marcar(e, id, t, 7, 0); }
        Dunia::CEntityProxy::DecRef(px);
    }
}
void Queimados() {
    std::lock_guard<std::mutex> l(g_mq); const DWORD t = GetTickCount();
    static DWORD ultimo = 0; const bool parou = t - ultimo > 4000; ultimo = t;
    if (parou) { g_torrados.clear(); for (auto& c : g_chamas) c.id = 0; return; }
    Chamas(); if (g_torrados.empty()) return;
    void* eu = Game::PlayerEntity(); if (!eu) return; float pe[3]; Game::Position(eu, pe); pe[2] += 1.6f;
    const void *grande = Impacts::Record(kQG), *pequena = Impacts::Record(kQP); if (!grande || !pequena) return;
    for (size_t i = 0; i < g_torrados.size();) {
        Torrado& x = g_torrados[i]; bool fora = t - x.quando > kDura; void* px = nullptr;
        if (!fora) {
            px = Dunia::CEntitySystem::ProxyOf(x.id); uint8_t* e = Dunia::CEntityProxy::EntityOf(px); uint8_t* s = e ? Esqueleto(e) : nullptr;
            if (!e) fora = true;
            else if (e != x.ent) fora = true;        // depois de um load o jogo recria o personagem (mesmo id, outro objeto): nao e o morto queimado
            else if (s) {
                const float* w = reinterpret_cast<const float*>(&Dunia::CEntity::Matrix(e)); float a[3], p[3], n[3], u[3], q[3], c0[3];
                Ponto(w, Osso(s, x.m[0].osso) + 12, c0); float ad[3] = {}; if (x.temAnt) for (int k = 0; k < 3; k++) ad[k] = c0[k] - x.ant[k];
                if (Esc(ad, ad) > .09f) ad[0] = ad[1] = ad[2] = 0; memcpy(x.ant, c0, sizeof c0); x.temAnt = true;
                if (!x.chao && t - x.quando > 1500) {        // marca pequena escondida debaixo do corpo: segura a textura na memoria
                    x.chao = true; const float de[3] = {c0[0], c0[1], c0[2] + .35f}, d[3] = {0, 0, -1}; Ray::Hit h;
                    if (Ray::FirstSurface(de, d, 2.5f, h) && h.normal[2] > .45f) Impacts::SpawnDecal(Impacts::Record(kQChao), h);
                }
                if (Game::Distance(c0, pe) < kLonge) for (const auto& m : x.m) {
                    if (m.osso >= Dunia::CSkeletonObject::BoneCount(s)) continue; const float* b = Osso(s, m.osso);
                    Ponto(b, m.p, a); Ponto(w, a, p); Direcao(b, m.n, a); Direcao(w, a, n); Direcao(b, m.u, a); Direcao(w, a, u);
                    for (int k = 0; k < 3; k++) q[k] = pe[k] - p[k];
                    if (!Normaliza(n) || !Normaliza(u) || (Normaliza(q) && Esc(q, n) < (m.pequena ? .36f : .28f))) continue;
                    for (int k = 0; k < 3; k++) p[k] += ad[k];
                    Impacts::SpawnOnEntity(m.pequena ? pequena : grande, x.id, 5, 1, p, n, u);        // material 1 (carpete): o Blood Diamond apaga toda marca de carne posta em pessoas
                }
            }
            Dunia::CEntityProxy::DecRef(px);
        }
        if (fora) g_torrados.erase(g_torrados.begin() + i); else i++;
    }
}
// <<< queimado
void __fastcall Bala(uint8_t* e, void*, const uint8_t* b) {
    const float* antes = t_dir; t_dir = Bullets::Direction(b);
    o_bala(e, nullptr, b);
    t_dir = antes;
}
void __fastcall Acerto(uint8_t* e, void*, void* quem, const Ray::Hit* h, char f) {
    o_acerto(e, nullptr, quem, h, f);
    if (!t_dir || !h || !Ray::OnBody(*h)) return;
    g_acertos++;
    Ferir3D(*h);
    if (ComBD()) return;
    const float d[3] = {t_dir[0], t_dir[1], t_dir[2]}, p[3] = {h->point[0], h->point[1], h->point[2]};
    if (Cabe()) Marca(kJato, p, d[0] + Acaso(.06f), d[1] + Acaso(.06f), d[2] + Acaso(.06f) - .05f, 6.0f);
    if (Cabe()) Marca(kGotas, p, d[0] * .45f + Acaso(.35f), d[1] * .45f + Acaso(.35f), -1.0f, 3.0f);
}
// Rastro: um soldado ferido a bala que segue vivo pinga sangue no chao por onde anda ou rasteja, mais quanto
// pior o ferimento, por ate 60 s. Parado, a poca debaixo dele cresce de pouco em pouco.
struct Ferido { uint64_t id; float vida; DWORD desde, ultima; float x, y, z; int gotas; };
std::vector<Ferido> g_feridos; std::mutex g_mf; int g_rastro = 0;
void Ferir(void* dono, float vida) {
    if (!dono) return;
    const uint64_t id = Dunia::CEntity::Id(dono); float p[3]; Game::Position(dono, p);
    std::lock_guard<std::mutex> l(g_mf);
    for (auto& f : g_feridos) if (f.id == id) { f.vida = vida; f.desde = GetTickCount(); return; }
    if (g_feridos.size() < 16) g_feridos.push_back({id, vida, GetTickCount(), GetTickCount(), p[0], p[1], p[2], 0});
}
void Rastro() {
    std::lock_guard<std::mutex> l(g_mf); const DWORD t = GetTickCount();
    for (size_t i = 0; i < g_feridos.size();) {
        Ferido& f = g_feridos[i]; bool fora = t - f.desde > 60000 || f.gotas >= 40;
        if (!fora) {
            void* px = Dunia::CEntitySystem::ProxyOf(f.id); uint8_t* e = Dunia::CEntityProxy::EntityOf(px);
            if (!e) fora = true;
            else {
                float p[3]; Game::Position(e, p);
                const float dx = p[0] - f.x, dy = p[1] - f.y, passo = .6f + 1.4f * f.vida;    // vida 0 a 1: quanto falta
                const bool andou = dx * dx + dy * dy > passo * passo, parado = t - f.ultima > 4000;
                if ((andou || parado) && Cabe()) {
                    const float de[3] = {p[0] + Acaso(.15f), p[1] + Acaso(.15f), p[2] + .4f};
                    Marca(andou ? kGotas : kJato, de, Acaso(.1f), Acaso(.1f), -1.0f, 1.5f);
                    f.x = p[0]; f.y = p[1]; f.ultima = t; f.gotas++; g_rastro++;
                }
            }
            Dunia::CEntityProxy::DecRef(px);
        }
        if (fora) g_feridos.erase(g_feridos.begin() + i); else i++;
    }
}
// ---- ninguem voa (24/12/2026) ----
// A bala empurra so 1 m/s; quem lancava o corpo era a fisica: um civil sentado morre com parte do corpo dentro do chao ou do
// banco e o motor o cospe a 8 m/s (3 m de altura). Por 4 s depois do ultimo tiro ou explosao o corpo nao sobe nem desliza rapido.
// CCharacterPhysComponent+0x164 = driver; driver+0x2C = CPhysRagdollEntityImpl; ragdoll+0x40 = driver, +0x48 = instancia
// (corpos em +8, quantos em +0xC); hkpRigidBody: movimento em +0xD0 (slot 0x40 poe a velocidade), velocidade em +0x1A0.
struct Solto { uint8_t *rag, *drv; const void* vt; DWORD desde; };
std::vector<Solto> g_soltos; std::mutex g_ms; int g_freados = 0;
bool Le(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m{}; const uintptr_t a = reinterpret_cast<uintptr_t>(p);
    return a >= 0x10000 && !(a & 3) && VirtualQuery(p, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
           a + n <= reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize;
}
template <class T> T Em(const void* p, size_t o) { return *reinterpret_cast<const T*>(static_cast<const uint8_t*>(p) + o); }
void Soltar(uint8_t* rag) {
    if (!Le(rag, 0x50)) return;
    uint8_t* drv = Em<uint8_t*>(rag, 0x40); if (!Le(drv, 0x30) || Em<uint8_t*>(drv, 0x2C) != rag) return;
    std::lock_guard<std::mutex> l(g_ms);
    for (auto& s : g_soltos) if (s.rag == rag && s.drv == drv) { s.desde = (std::max)(s.desde, GetTickCount() - 1200); return; }
    if (g_soltos.size() < 64) g_soltos.push_back({rag, drv, Em<void*>(rag, 0), GetTickCount()});
}
void Frear(uint8_t* rag, float idade) {
    constexpr float kSobe = .3f, kMembroSobe = 2.0f, kMembro = 6.0f;
    uint8_t* inst = Em<uint8_t*>(rag, 0x48); if (!Le(inst, 0x10)) return;
    uint8_t** corpos = Em<uint8_t**>(inst, 8); const int n = Em<int>(inst, 0xC); if (n < 1 || n > 64 || !Le(corpos, n * 4)) return;
    float m[3] = {}; for (int i = 0; i < n; i++) { if (!Le(corpos[i], 0x1B0)) return; for (int k = 0; k < 3; k++) m[k] += Em<float>(corpos[i], 0x1A0 + 4 * k) / n; }
    const float kDesliza = m[2] < -2.0f ? 1.8f : (std::max)(.4f, 1.8f - idade);      // caindo de um lugar alto nao para no ar
    float tira[3] = {0, 0, m[2] > kSobe ? m[2] - kSobe : 0}; const float h = std::hypot(m[0], m[1]);
    if (h > kDesliza) for (int k = 0; k < 2; k++) tira[k] = m[k] * (1 - kDesliza / h);
    bool freou = false;
    for (int i = 0; i < n; i++) {
        const float era[3] = {Em<float>(corpos[i], 0x1A0), Em<float>(corpos[i], 0x1A4), Em<float>(corpos[i], 0x1A8)};
        alignas(16) float v[4] = {era[0] - tira[0], era[1] - tira[1], era[2] - tira[2], 0};
        if (v[2] > kMembroSobe) v[2] = kMembroSobe;
        const float q = std::hypot(v[0], v[1]); if (q > kMembro) { v[0] *= kMembro / q; v[1] *= kMembro / q; }
        if (!std::isfinite(v[0] + v[1] + v[2]) || std::fabs(v[0] - era[0]) + std::fabs(v[1] - era[1]) + std::fabs(v[2] - era[2]) < .01f) continue;
        uint8_t* mov = corpos[i] + 0xD0; reinterpret_cast<void(__fastcall*)(void*, void*, const float*)>(Em<void**>(mov, 0)[0x40 / 4])(mov, nullptr, v); freou = true;
    }
    if (freou) g_freados++;
}
void Freios() {
    std::lock_guard<std::mutex> l(g_ms); const DWORD t = GetTickCount();
    for (size_t i = 0; i < g_soltos.size();) {
        const Solto& s = g_soltos[i];
        // o corpo pode ter sumido (save carregado): so segue se ragdoll e driver ainda apontam um para o outro
        if (t - s.desde > 4000 || !Le(s.rag, 0x50) || Em<const void*>(s.rag, 0) != s.vt || Em<uint8_t*>(s.rag, 0x40) != s.drv || !Le(s.drv, 0x30) || Em<uint8_t*>(s.drv, 0x2C) != s.rag) { g_soltos.erase(g_soltos.begin() + i); continue; }
        Frear(s.rag, (t - s.desde) / 1000.0f); i++;
    }
}
// morto cujo ragdoll comecou tarde demais para o empurrao: procurado pela entidade, por 2 s
struct Tarde { uint64_t id; DWORD desde; }; std::vector<Tarde> g_tarde;
void MortoSolto(void* dono) { if (dono && g_tarde.size() < 32) g_tarde.push_back({Dunia::CEntity::Id(dono), GetTickCount()}); }
void Atrasados() {
    for (size_t i = 0; i < g_tarde.size();) {
        bool fim = GetTickCount() - g_tarde[i].desde > 2000; void* px = Dunia::CEntitySystem::ProxyOf(g_tarde[i].id);
        if (uint8_t* e = static_cast<uint8_t*>(Dunia::CEntityProxy::EntityOf(px))) if (uint8_t* c = Dunia::CEntity::Component(e, FCSE::Crc32("CCharacterPhysComponent"))) {
            uint8_t* drv = Em<uint8_t*>(c, 0x164); uint8_t* rag = Le(drv, 0x30) ? Em<uint8_t*>(drv, 0x2C) : nullptr;
            if (Le(rag, 0x50) && Em<uint8_t*>(rag, 0x40) == drv) { Soltar(rag); fim = true; }
        }
        Dunia::CEntityProxy::DecRef(px);
        if (fim) g_tarde.erase(g_tarde.begin() + i); else i++;
    }
}
// CapLinearVelocity: o jogo a chama depois de cada empurrao de bala ou explosao num osso, em pessoas e animais.
using LimiteFn = void(__fastcall*)(void*, void*, uint8_t*); LimiteFn o_limite = nullptr;
FCSE::Relocation<LimiteFn> g_limite{FCSE::Uplay(0x004B3420)};
void __fastcall Limite(void* rag, void* u, uint8_t* corpo) { o_limite(rag, u, corpo); Soltar(static_cast<uint8_t*>(rag)); }

Dunia::CCryEngine::UpdateFn o_quadro = nullptr;
void __fastcall Quadro(void* e, void* u, uint32_t fl) {
    o_quadro(e, u, fl);
    if (!g_tarde.empty()) Atrasados();
    if (!g_soltos.empty()) Freios();
    if (!g_feridos.empty()) Rastro();
    Feridas();
    if (!ComBD()) Pocas();
    if (!ComBD()) Queimados();
}
void __fastcall Dano(void* c, void*, const uint8_t* stim) {
    const float antes = Damage::Health(c);
    const bool tiro = Damage::Type(stim) == Damage::kPierce;
    // Escopeta: o chumbo (nivel 16 a 19; so a 6P9 divide o 19) sobe 6 niveis nos soldados, 117 -> ~250 de dano no
    // centro. Com o colete do Combat Overhaul, 5 bagos no tronco matam; contra o jogador nada muda.
    uint32_t* nivel = reinterpret_cast<uint32_t*>(const_cast<uint8_t*>(stim) + 0x58);
    const uint32_t era = *nivel;
    // Balaco (escopetas com um projetil so, nivel 29 nos dados): nos soldados vale os 5 bagos de antes, que vencem o colete.
    const bool balaco = tiro && Damage::FromGun(stim) && era == 29;
    const bool chumbo = !balaco && tiro && Damage::FromGun(stim) && era >= 16 && era <= 19;
    if (chumbo) { *nivel = era + 6; g_chumbo++; }
    if (balaco) { *nivel = 25; g_chumbo++; for (int i = 0; i < 5 && (i == 0 || Damage::Health(c) > 0.0f); i++) o_dano(c, nullptr, stim); }
    else o_dano(c, nullptr, stim);
    if (chumbo || balaco) *nivel = era;
    if (!(antes > 0.0f)) return;
    void* dono = Game::EntityOf(c);
    if (Damage::Health(c) <= 0.0f) { if (!ComBD()) Morreu(dono); MortoSolto(dono); }
    if (!ComBD()) Queimou(dono, stim, Damage::Health(c) <= 0.0f);
    if (!tiro) return;
    if (Damage::Health(c) > 0.0f) {
        if (Damage::Health(c) < antes) Ferir(dono, Damage::Health(c) / 250.0f > 1.0f ? 1.0f : Damage::Health(c) / 250.0f);
        return;
    }
    g_mortos++;
    if (!dono) return;
    { std::lock_guard<std::mutex> l(g_mf); for (size_t i = 0; i < g_feridos.size(); i++) if (g_feridos[i].id == Dunia::CEntity::Id(dono)) { g_feridos.erase(g_feridos.begin() + i); break; } }
    FCSE::Logf("sangue: acertos %d, mortos %d, marcas %d, gotas de rastro %d, bagos de escopeta %d, feridas %d", g_acertos, g_mortos, g_total, g_rastro, g_chumbo, g_feridas);
}
// CPhysRagdollEntityImpl: a bala empurrava o corpo com 20 a 40% da forca. Acha os cinco numeros seguidos na memoria de
// dados do jogo (velocidade, giro, fator, massa, escala) e so escreve se houver um lugar so.
void Forca() {
    const float quero[5] = {20.0f, 10.0f, .75f, .1f, .4f}; float* achei = nullptr; int n = 0;
    uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"Dunia.dll"));
    if (base) {
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
        auto* s = IMAGE_FIRST_SECTION(nt);
        for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
            if (!(s->Characteristics & IMAGE_SCN_MEM_WRITE) || s->Misc.VirtualSize < sizeof quero) continue;
            uint8_t* a = base + s->VirtualAddress; uint8_t* z = a + s->Misc.VirtualSize - sizeof quero;
            for (; a <= z; a += 4) if (!memcmp(a, quero, sizeof quero)) { achei = reinterpret_cast<float*>(a); n++; }
        }
    }
    if (n != 1) { FCSE::Logf("sangue: forca da bala nos corpos: %d lugares; fica a do jogo", n); return; }
    const float escala = 0.4f;        // o do jogo: com 1,0 qualquer bala fazia o corpo voar (so a .50 deve empurrar forte)
    const bool ok = FCSE::ApiPointer()->Patch(&achei[4], &escala, sizeof escala);
    FCSE::Logf("sangue: forca da bala nos corpos %s", ok ? "0.4 (a do jogo)" : "recusada");
    const float veloc[2] = {4.0f, 6.0f};        // limites do motor para um osso empurrado por bala ou explosao: 20 m/s e 10 rad/s
    if (!FCSE::ApiPointer()->Patch(&achei[0], veloc, sizeof veloc)) FCSE::Logf("sangue: limite de velocidade dos corpos recusado");
}
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION || !FCSE::Bind(api)) return false;
    Forca();
    if (!Impacts::Install() || !Hook(Bullets::ApplyBullet, &Bala, &o_bala) || !Hook(Bullets::SpawnPuff, &Acerto, &o_acerto) ||
        !Hook(Damage::SoldierDamage, &Dano, &o_dano))
        FCSE::Logf("sangue: faltou algum gancho; o jogo segue com o sangue do Combat Overhaul");
    else FCSE::Logf("sangue: ligado");
    if (!Dunia::CCryEngine::Update || !Hook(Dunia::CCryEngine::Update, &Quadro, &o_quadro)) FCSE::Logf("sangue: rastro dos feridos desligado (quadro nao encontrado)");
    else FCSE::Logf("sangue: rastro dos feridos ligado");
    if (!g_limite || !Hook(g_limite, &Limite, &o_limite)) FCSE::Logf("sangue: freio dos corpos so pela morte");
    return true;
}
