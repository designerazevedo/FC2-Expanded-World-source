// Berserker: alguns soldados largam a arma de fogo e partem para cima do jogador com o facao. O cerebro dos soldados
// (camada Lab/v06/berserker) manda quem tem a marca 53 sempre para o ataque de facao do proprio jogo; este plugin
// escolhe quem recebe a marca e liga o "avancar sobre o alvo" (marca 43).
#include <set>
#include <mutex>
#include <vector>
#include <fstream>
#include "engine/shooting.h"
#include "engine/game.h"
#include "engine/memory.h"
#include "engine/bullets.h"
#include "engine/ray.h"
#include "fcse_api.h"
#include "dunia/lua.h"
#include "dunia/game.h"
#include "dunia/entity.h"
#include "dunia/player.h"
#include "dunia/sound.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unordered_map>
#include <iterator>
using namespace CombatOverhaul;
namespace Civis { bool LigarBala(const FCSE_PluginAPI* api); void Barulho(float x, float y, float raio); void Soldado(uint32_t id, float x, float y, bool vivo); void Carregar(); void Quadro(); int Mundo(); }
namespace Corpos { void Soldado(void* sh, void* ag, uint32_t id, void* pe, double agora); void Quadro(double agora); void Limpar(); }
namespace {
std::unordered_map<uint32_t, double> g_ativo;      // berserkers em acao agora (id -> ultima vez visto)
constexpr int kMarca = 53, kAvancar = 43, kFerido = 50;
constexpr float kGrave = 0.35f;
std::unordered_map<uint32_t, bool> g_grave;
// o ferido grave nao puxa o gatilho
Shooting::TaskCheckFn o_pode = nullptr;
bool __fastcall Pode(void* task) {
    if (!o_pode(task)) return false;
    void* sh = Shooting::OfTask(task);
    if (sh) { auto g = g_grave.find(Shooting::ShooterId(sh)); if (g != g_grave.end() && g->second) return false; }
    if (sh && g_ativo.count(Shooting::ShooterId(sh))) return false;  // berserker: so o facao, nunca tiro (o jogo nao tem ataque de facao para soldados)
    return true;
}
Shooting::UpdateFn o_up = nullptr;
std::unordered_map<uint32_t, int> g_quem;          // id -> 1 berserker, 0 normal
std::unordered_map<uint32_t, int> g_arma;
bool g_matar = false; std::vector<uint64_t> g_mortos;  // TESTE (remover): elimina soldados a 400 m do jogador
float g_parte = 0.5f; // cada corte tira metade da vida maxima do jogador (pedido do usuario)
int g_chance = 12, g_n = 0, g_nivel = 29;  // cada golpe tira ~13% da vida do jogador no Hardcore: parado, ele morre em ~10 s
// Golpe: o jogo nao toca a animacao de corte nos soldados, entao o corte sai daqui. Colado no jogador (menos de
// 1,8 m) com o facao na mao, um golpe a cada 2 s, depois do grito, pelo mesmo comando que as missoes usam para ferir o jogador.
std::unordered_map<uint32_t, double> g_ultimoGolpe;
std::unordered_map<uint32_t, bool> g_perto;
constexpr double kIntervalo = 2.0, kAntes = 0.85;  // cerebro: perto (1,9 m) -> grito -> 0,5 s -> golpe (melee_attack_swing do facao em repouso toca a camada de tiro: slashcycle = golpe letal original) -> 1,5 s; lamina ~0,35 s depois
constexpr float kAlcance = 2.8f, kCheio = 2.1f;    // o soldado para a ~2,3 m do jogador: dano cheio ate 2,1 m, de raspao ate 2,8 m
constexpr float kCone = 0.5f, kConeCheio = 0.82f;  // cos 60 graus (alcance do arco) e cos 35 (golpe em cheio)
bool g_danoProprio = true;  // o jogo toca o golpe mas nao da dano do facao de soldado: o corte (metade da vida) sai daqui, quando a lamina passa
uint64_t g_atacante = 0; float g_fator = 1.0f; int g_errou = 0;
volatile long g_golpes = 0; int g_total = 0;
// Som do golpe: os dois "woosh" do facao do jogador, num banco proprio com posicao (camada berserker, 00fc0201.spk).
// O gancho do soldado so anota; quem toca e o fim do quadro. Um banco so toca se alguem o segura carregado.
constexpr uint32_t kWoosh = 0x00fc0201; constexpr double kWooshAntes = 0.10;
std::unordered_map<uint32_t, double> g_wooshDe; Dunia::Vec3 g_wooshPos[4]{}; int g_wooshN = 0, g_wooshTotal = 0;
void WooshQuadro() {
    static Dunia::CSoundResource::Reference banco{}; static bool pediu = false;
    if (!Dunia::GetSoundSystem || !Dunia::CSoundResource::GetFromSoundId) { g_wooshN = 0; return; }
    if (!pediu && Game::PlayerEntity()) { pediu = true; Dunia::CSoundResource::Hold(banco, kWoosh); FCSE::Logf("berserker: som do golpe %s", banco.resource ? "pedido" : "nao achado"); }
    void* sis = g_wooshN ? Dunia::GetSoundSystem.get()() : nullptr;
    for (int i = 0; sis && i < g_wooshN; ++i) {
        auto tocar = reinterpret_cast<Dunia::CSoundSystem::PlaySoundAtPositionFn>((*static_cast<void***>(sis))[Dunia::CSoundSystem::kPlaySoundAtPositionSlot]);
        const uint32_t h = tocar(sis, nullptr, kWoosh, 14, &g_wooshPos[i], nullptr, 0.0f);  // 14 = Foley_NPC
        if (++g_wooshTotal <= 5 || h == Dunia::kNoSound) FCSE::Logf("berserker: som do golpe %d %s", g_wooshTotal, h == Dunia::kNoSound ? "recusado" : "tocou");
    }
    g_wooshN = 0;
}
Dunia::CCryEngine::UpdateFn o_fim = nullptr;

// ---- TESTE (remover): inspecao de veiculo pelo arquivo veiculo_teste.txt ao lado do jogo ----
int AchaFloats(const uint8_t* base, size_t n, float alvo, int* out, int max) {
    int k = 0;
    __try { for (size_t i = 0; i + 4 <= n && k < max; i += 4) if (*reinterpret_cast<const float*>(base + i) == alvo) out[k++] = (int)i; }
    __except (1) {}
    return k;
}
bool LeF(const uint8_t* p, float& f) { __try { f = *reinterpret_cast<const float*>(p); return true; } __except (1) { return false; } }

uint32_t LeP(const uint8_t* p) { __try { return *reinterpret_cast<const uint32_t*>(p); } __except (1) { return 0; } }
// procura 1e6 um nivel abaixo: ponteiros dentro do componente
int Fundo(uint8_t* comp, const char* nome, uint8_t** alvo, int max) {
    int k = 0;
    for (int i = 0; i < 0x800 && k < max; i += 4) {
        uint32_t q = LeP(comp + i);
        if (q < 0x01000000 || q > 0x7FFF0000 || (q >= 0x10000000 && q < 0x13000000)) continue;
        int of[4]; int n = AchaFloats(reinterpret_cast<uint8_t*>(q), 0x800, 1000000.0f, of, 4);
        for (int j = 0; j < n && k < max; ++j) { alvo[k++] = reinterpret_cast<uint8_t*>(q) + of[j]; FCSE::Logf("veiculo:   1e6 em %s+0x%X -> +0x%X", nome, i, of[j]); }
    }
    return k;
}

// Carros (0.7 w): fogo nenhum incendeia nem explode carro, a pedido do usuario. Nao ha mais codigo aqui: os dados
// (Lab/carros/gerar.py, fFireDelay 1000000) ja desligam o fogo do motor; so explosao forte destroi o carro.
void __fastcall Fim(void* self, void* unused, uint32_t flags) {
    o_fim(self, unused, flags);
    Civis::Quadro();
    WooshQuadro();
    { static void* ultimo = nullptr; void* pj = Game::PlayerEntity(); if (pj != ultimo) { ultimo = pj; Corpos::Limpar(); } if (pj) Corpos::Quadro(GetTickCount() / 1000.0); }
    if (!g_mortos.empty() && Dunia::GetScriptSystem && Dunia::CScriptSystem::ExecuteBuffer) {
        void* sc0 = Dunia::GetScriptSystem.get()();
        static std::set<uint64_t> feitos;
        for (uint64_t e : g_mortos) if (sc0 && feitos.insert(e).second) {
            char c[96]; int n0 = std::snprintf(c, sizeof c, "KillPawnAgent(%llu)", (unsigned long long)e);
            bool ok0 = Dunia::CScriptSystem::ExecuteBuffer.get()(sc0, nullptr, c, n0, "teste");
            FCSE::Logf("teste: soldado %llu eliminado%s", (unsigned long long)e, ok0 ? "" : " - o Lua recusou");
        }
        g_mortos.clear();
    }
    { static float ult = -1; void* pj = Game::PlayerEntity(); uint8_t* ct = pj ? Dunia::CEntity::Component(pj, Dunia::CFCXCountersComponent::kClassId) : nullptr;
      uint8_t* vd = ct ? *reinterpret_cast<uint8_t**>(ct + Dunia::CFCXCountersComponent::kHealth) : nullptr;
      if (vd) { const float v = *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue); if (ult >= 0 && v < ult - 0.5f) FCSE::Logf("berserker: jogador perdeu %.0f de vida (%.0f -> %.0f)", ult - v, ult, v); ult = v; } }
    if (g_golpes <= 0 || !Dunia::GetScriptSystem || !Dunia::CScriptSystem::ExecuteBuffer) return;
    g_golpes = 0;
    void* sc = Dunia::GetScriptSystem.get()();
    if (!sc) return;
    // vida do jogador antes do corte
    void* pl = Game::PlayerEntity();
    uint8_t* cont = pl ? Dunia::CEntity::Component(pl, Dunia::CFCXCountersComponent::kClassId) : nullptr;
    uint8_t* vida = cont ? *reinterpret_cast<uint8_t**>(cont + Dunia::CFCXCountersComponent::kHealth) : nullptr;
    float* atual = vida ? reinterpret_cast<float*>(vida + Dunia::CCounter::kCurrentValue) : nullptr;
    const float maximo = vida ? *reinterpret_cast<float*>(vida + Dunia::CCounter::kMaxValue) : 0.0f;
    const float antes = atual ? *atual : 0.0f;
    if (atual && antes <= 0.0f) return;  // ja caido: nada (o resgate e a morte seguem do jogo)
    // um corte pelo jogo (sangue, tela vermelha, direcao)...
    // o corte vem do berserker: o jogo mostra de que lado veio (tela vermelha na direcao dele)
    char code[128]; int n = g_atacante
        ? std::snprintf(code, sizeof code, "SendPierceStimWithOrigin(GetLocalPlayerId(),%llu,%d)", (unsigned long long)g_atacante, g_nivel)
        : std::snprintf(code, sizeof code, "SendPierceStimNoOrigin(GetLocalPlayerId(),%d)", g_nivel);
    bool ok = Dunia::CScriptSystem::ExecuteBuffer.get()(sc, nullptr, code, n, "berserker");
    // ...e o resto ate metade da vida maxima. Se isso zera a vida, um corte forte do jogo mata, para a morte seguir
    // pelo caminho normal (resgate do amigo, desmaio, fim de jogo).
    if (atual && maximo > 0.0f) {
        const float alvo = antes - g_parte * g_fator * maximo;
        if (alvo <= 1.0f) {
            // com a origem (o berserker): sem ela o jogo caiu ~5 s depois da morte, lendo o atacante nulo (0.7 n)
            // o jogo amortece o fim da barra e o id do berserker nao passa inteiro pelo Lua: vida a 1 e um corte com
            // origem no proprio jogador (atacante valido, sem a queda de 0.7 n) mata pelo caminho normal
            *atual = 1.0f;
            n = std::snprintf(code, sizeof code, "SendPierceStimWithOrigin(GetLocalPlayerId(),GetLocalPlayerId(),1000)");
            for (int i = 0; i < 3; ++i) Dunia::CScriptSystem::ExecuteBuffer.get()(sc, nullptr, code, n, "berserker");
        } else if (*atual > alvo) *atual = alvo;
    }
    if (++g_total <= 5 || g_total % 20 == 0)
        FCSE::Logf("berserker: golpe de facao no jogador (%d, %.0f%% do golpe): vida %.0f -> %.0f de %.0f%s", g_total, g_fator * 100, antes, atual ? *atual : -1.0f, maximo, ok ? "" : " - o Lua recusou");
}
// toda bala que bate em algo (do jogador ou dos soldados): os civis perto se assustam
Bullets::SpawnPuffFn o_puff = nullptr;
void __fastcall Puff(uint8_t* st, void* u, void* shooter, const Ray::Hit* hit, char flag) {
    o_puff(st, u, shooter, hit, flag);
    if (hit) { Civis::Barulho(hit->point[0], hit->point[1], 12.0f); }
}
// Barulho para os civis. Todo disparo de arma de fogo, do jogador ou dos soldados, acerte ou nao: 50 m; com silenciador
// (MP5SD, Makarov 6P9, rifle de dardos: o campo da luz do cano desligado), 6 m. Medido no jogo em 19/12/2026.
Bullets::ApplyBulletFn o_bala = nullptr;
void __fastcall Bala(uint8_t* st, void* u, const uint8_t* b) {
    if (b && st) {
        const float* f = reinterpret_cast<const float*>(b + 4); const uint8_t* pr = *reinterpret_cast<uint8_t* const*>(st + 0x50);
        Civis::Barulho(f[0], f[1], pr && !pr[0x211] ? 6.0f : 50.0f);
    }
    o_bala(st, u, b);
}
// O que os soldados e o jogador ouvem: explosoes (80 m), lanca-granadas (50 m) e fogo (15 m), que nao passam por Bala.
using StimFn = void(__fastcall*)(void* p, void* u, const uint8_t* stim);
FCSE::Relocation<StimFn> g_stim{FCSE::Uplay(0x00A25EC0)};
StimFn o_stim = nullptr;
void __fastcall Stim(void* p, void* u, const uint8_t* s) {
    if (s) {
        const int tipo = *reinterpret_cast<const int*>(s + 0x48), nivel = *reinterpret_cast<const int*>(s + 0x58); const uint32_t det = *reinterpret_cast<const uint32_t*>(s + 0x44);
        const float* q = reinterpret_cast<const float*>(s + 0x30);
        if (tipo == 1 && det == 0x7197611Cu) Civis::Barulho(q[0], q[1], 80.0f);
        else if (tipo == 1 && det == 0xFFFFFFFFu && nivel >= 5) Civis::Barulho(q[0], q[1], 50.0f);
        else if (tipo == 10 && det == 0xA5DE83AFu) Civis::Barulho(q[0], q[1], 15.0f);
    }
    o_stim(p, u, s);
}
void OnChance(const FCSE_SettingValue* v, void*) { g_chance = v->asSlider; g_quem.clear(); g_ativo.clear(); FCSE::Logf("berserker: chance %d%%", g_chance); }
// mistura forte (os soldados de uma cena tem numeros seguidos: a mistura antiga sorteava quase todos)
bool Sorteia(uint32_t id) {
    uint32_t h = id ^ 0x9E3779B9u; h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return (int)(h % 100) < g_chance;
}
void OnMatar(const FCSE_SettingValue* v, void*) { g_matar = v->asCheckbox; FCSE::Logf("teste: matar soldados perto %s", g_matar ? "ligado" : "desligado"); }
constexpr int kMaxAtivos = 2; constexpr float kRaioAtivos = 150.0f;
// Labirinto de carros (plugins/labirinto.txt: mundo x y meio-lado): la dentro ate 5 atacam juntos, mas so os
// que estao a menos de 26 m do jogador; os outros esperam nos corredores.
constexpr int kMaxLab = 5; constexpr float kRaioLab = 26.0f;
struct Lab { int mundo; float x, y, r; }; std::vector<Lab> g_lab;
bool NoLab(const float* p) { for (auto& l : g_lab) if (l.mundo == Civis::Mundo() && std::fabs(p[0] - l.x) < l.r && std::fabs(p[1] - l.y) < l.r) return true; return false; }
void CarregarLab() { std::ifstream f("plugins/labirinto.txt"); Lab l; while (f >> l.mundo >> l.x >> l.y >> l.r) g_lab.push_back(l); FCSE::Logf("berserker: %d labirinto(s)", (int)g_lab.size()); }
void __fastcall Up(void* sh, void* u, float s) {
    o_up(sh, u, s);
    void* ag = Shooting::Agent(sh);
    if (!ag) return;
    const uint32_t id = Shooting::ShooterId(sh);
    {   // para os civis: onde ha soldado vivo
        void* pw = Shooting::ShooterPawn(sh); void* pe = pw ? Game::EntityOf(pw) : nullptr;
        uint8_t* ct = pe ? Dunia::CEntity::Component(pe, Dunia::CFCXCountersComponent::kClassId) : nullptr;
        uint8_t* vd = ct ? *reinterpret_cast<uint8_t**>(ct + Dunia::CFCXCountersComponent::kHealth) : nullptr;
        if (pe) { float p[3]; Game::Position(pe, p); Civis::Soldado(id, p[0], p[1], !vd || *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue) > 0.0f); }
    }
    {   // o jogador tambem passa por aqui: nunca vira berserker nem ferido
        void* pw = Shooting::ShooterPawn(sh); void* pe = pw ? Game::EntityOf(pw) : nullptr;
        if (!pe || Game::IsPlayerEntity(pe)) return;
        Corpos::Soldado(sh, ag, id, pe, GetTickCount() / 1000.0);
        if (g_matar) {
            void* pl = Game::PlayerEntity(); float p[3], q[3];
            if (pl) { Game::Position(pe, p); Game::Position(pl, q);
                if (std::hypot(p[0] - q[0], p[1] - q[1]) < 400.0f && g_mortos.size() < 64) g_mortos.push_back(*reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(pe) + Dunia::CEntity::kId)); }
            return;
        }
    }
    auto it = g_quem.find(id);
    if (it == g_quem.end()) { g_quem[id] = Sorteia(id) ? 2 : 0; it = g_quem.find(id); }  // 2 = sorteado, ainda nao em acao
    const double agoraS = GetTickCount() / 1000.0;
    if (it->second == 2 || it->second == 1) {
        // vivo e perto do jogador?
        void* pw = Shooting::ShooterPawn(sh); void* pe = pw ? Game::EntityOf(pw) : nullptr; void* pl = Game::PlayerEntity();
        uint8_t* ct = pe ? Dunia::CEntity::Component(pe, Dunia::CFCXCountersComponent::kClassId) : nullptr;
        uint8_t* vd = ct ? *reinterpret_cast<uint8_t**>(ct + Dunia::CFCXCountersComponent::kHealth) : nullptr;
        const bool vivo = !vd || *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue) > 0.0f;
        float p[3] = {}, q[3] = {}; if (pe) Game::Position(pe, p); if (pl) Game::Position(pl, q);
        const bool lab = pe && NoLab(p);
        const bool perto = pe && pl && std::hypot(p[0] - q[0], p[1] - q[1]) < (lab ? kRaioLab : kRaioAtivos);
        for (auto i = g_ativo.begin(); i != g_ativo.end();) i = agoraS - i->second > 3.0 ? g_ativo.erase(i) : std::next(i);
        if (it->second == 1 && (!vivo || !perto)) { it->second = 2; g_ativo.erase(id); }
        else if (it->second == 2 && vivo && perto && (int)g_ativo.size() < (lab ? kMaxLab : kMaxAtivos)) {
            it->second = 1; g_n++; FCSE::Logf("berserker: soldado %08X virou berserker (%d no total, %d em acao)", id, g_n, (int)g_ativo.size() + 1);
        }
        if (it->second == 1) g_ativo[id] = agoraS;
    }
    if (it->second != 1) { Shooting::SetFlag(ag, kMarca, false); Shooting::SetFlag(ag, kAvancar, false); }
    // Ferido grave (35% da vida ou menos, ainda de pe): o cerebro (marca 50) manda correr para uma cobertura
    // perto, abaixar, parar de atirar e gemer. O berserker nao: ele segue atacando.
    if (it->second != 1) {
        bool grave = false;
        void* pawn = Shooting::ShooterPawn(sh);
        void* pe = pawn ? Game::EntityOf(pawn) : nullptr;
        uint8_t* cont = pe ? Dunia::CEntity::Component(pe, Dunia::CFCXCountersComponent::kClassId) : nullptr;
        uint8_t* vida = cont ? *reinterpret_cast<uint8_t**>(cont + Dunia::CFCXCountersComponent::kHealth) : nullptr;
        if (vida) {
            const float v = *reinterpret_cast<float*>(vida + Dunia::CCounter::kCurrentValue);
            const float m = *reinterpret_cast<float*>(vida + Dunia::CCounter::kMaxValue);
            grave = m > 0.0f && v > 0.0f && v <= kGrave * m;
        }
        bool& era = g_grave[id];
        if (grave != era) { era = grave; if (grave) FCSE::Logf("ferido: soldado %08X com vida baixa, procura cobertura", id); }
        Shooting::SetFlag(ag, kFerido, grave);
        return;
    }
    Shooting::SetFlag(ag, kMarca, true);
    Shooting::SetFlag(ag, kAvancar, true);
    const int w = Shooting::WeaponClass(sh);
    auto a = g_arma.find(id);
    if (w >= 0 && std::strcmp(Shooting::WeaponClassName(w), "machete") == 0) {
        void* pawn = Shooting::ShooterPawn(sh); void* pl = Game::PlayerEntity();
        if (pawn && pl) {
            float p[3], q[3]; void* pe = Game::EntityOf(pawn); if (!pe) return; Game::Position(pe, p); Game::Position(pl, q);
            const float d = std::hypot(p[0] - q[0], p[1] - q[1]);
            const double agora = GetTickCount() / 1000.0;
            double& ult = g_ultimoGolpe[id];
            // chegou perto: o cerebro grita e o corte sai 0,5 s depois; depois, um corte a cada 2 s
            const bool perto = d < 2.2f && std::fabs(p[2] - q[2]) < 1.5f;
            bool& estava = g_perto[id];
            if (perto && !estava && agora - ult > kIntervalo) ult = agora - kIntervalo + kAntes;
            estava = perto;
            if (perto && agora - ult >= kIntervalo - kWooshAntes && g_wooshDe[id] != ult && g_wooshN < 4) {
                g_wooshDe[id] = ult; g_wooshPos[g_wooshN++] = {p[0], p[1], p[2] + 1.3f};
            }
            if (perto && agora - ult >= kIntervalo) {
                ult = agora;
                // o corte so pega se o jogador esta no arco do facao na hora: na frente dele e ao alcance do braco
                float f[3]; Game::Forward(pe, f); const float fl = std::hypot(f[0], f[1]);
                const float c = (fl > 0.0f && d > 0.01f) ? ((q[0] - p[0]) * f[0] + (q[1] - p[1]) * f[1]) / (d * fl) : 1.0f;
                float fator = 0.0f;
                if (d <= kAlcance && c >= kCone) fator = (d <= kCheio ? 1.0f : 0.5f) * (c >= kConeCheio ? 1.0f : 0.6f);
                if (fator > 0.0f && g_danoProprio) { g_fator = fator; g_atacante = *reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(pe) + Dunia::CEntity::kId); g_golpes = 1; }
                else if (++g_errou <= 10 || g_errou % 20 == 0) FCSE::Logf("berserker: golpe no ar (%.1f m, %.0f graus)", d, std::acos(std::fmax(-1.0f, std::fmin(1.0f, c))) * 57.3f);
            }
        }
    }
    if (a == g_arma.end() || a->second != w) { g_arma[id] = w; FCSE::Logf("berserker: %08X arma na mao: %s, a %.1f m", id, w < 0 ? "nenhuma" : Shooting::WeaponClassName(w), Shooting::TargetDistance(sh)); }
}
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION || !FCSE::Bind(api)) return false;
    Civis::Carregar(); CarregarLab();
    if (!Hook(Bullets::SpawnPuff, &Puff, &o_puff)) api->Log("civis: impacto de bala nao encontrado");
    if (!Hook(Bullets::ApplyBullet, &Bala, &o_bala)) api->Log("civis: disparo nao encontrado");
    if (!Civis::LigarBala(api)) api->Log("civis: dano nao encontrado, bala unica desligada");
    if (!Hook(g_stim, &Stim, &o_stim)) api->Log("civis: ouvido nao encontrado");
    if (!Hook(Shooting::CanShoot, &Pode, &o_pode)) api->Log("ferido: gatilho do soldado nao encontrado");
    if (!Hook(Shooting::Update, &Up, &o_up)) { api->Log("berserker: ponto do soldado nao encontrado, desligado"); return true; }
    if (!Dunia::CCryEngine::Update || !api->Hook((void*)Dunia::CCryEngine::Update.address(), (void*)&Fim, (void**)&o_fim))
        api->Log("berserker: fim do quadro nao encontrado, sem golpe");
    static FCSE_Setting s[2]{};
    s[0].name = "Soldados berserker (% dos soldados)";
    s[0].defaultValue = FCSE_SLIDER(12); s[0].onChanged = OnChance; s[0].minValue = 0; s[0].maxValue = 100;
    s[0].flags = FCSE_SettingFlag_Hidden;  // fica so no fcse.ini
    (void)&OnMatar;
    api->RegisterSettings("Berserker", s, 1);
    api->Log("berserker: ligado");
    return true;
}
