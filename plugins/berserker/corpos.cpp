// Corpos: o soldado em rotina que ve um morto reage. A reacao inteira e do jogo (plano SawCorpse do cerebro: saca a
// arma, vai ate o corpo, fala, procura em volta); o evento que a liga (CPawnAgent, Steam 0x1096B770) quase nunca
// chega. Aqui: posicao do corpo no fato CorpsePos, marca 36 (CorpseSeen) e estado desejado 2 (alerta), como o evento.
#include "engine/shooting.h"
#include "engine/game.h"
#include "engine/ray.h"
#include "fcse_api.h"
#include "dunia/entity.h"
#include "dunia/player.h"
#include <cmath>
#include <unordered_map>
#include <set>
using namespace CombatOverhaul;
namespace Civis { bool Noite(); }
namespace Corpos {
namespace {
using SetVec3Fn = void(__fastcall*)(void* fatos, void* u, const uint32_t* nome, const float* v);
FCSE::Relocation<SetVec3Fn> g_setVec3{FCSE::Uplay(0x00084B50)};
constexpr ptrdiff_t kFatos = 0x68, kEstado = 0x274, kEstadoDesejado = 0x278;
constexpr int kCorpoVisto = 36;
constexpr float kDia = 35.0f, kNoite = 17.0f, kCone = 0.5f;   // 60 graus para cada lado, como a visao do mod
const uint32_t kCorpsePos = FCSE::Crc32("CorpsePos");
struct Vivo { uint64_t ent; double visto; };
struct Morto { float p[3]; double desde; int reagiram = 0; };
struct Olhar { double proximo = 0; uint32_t alvo = 0; int vezes = 0; };
std::unordered_map<uint32_t, Vivo> g_vivos;
std::unordered_map<uint32_t, Morto> g_mortos;
std::unordered_map<uint32_t, Olhar> g_olhar;
std::set<std::pair<uint32_t, uint32_t>> g_ja;        // (soldado, corpo): so uma vez cada
double g_proxConta = 0; int g_total = 0;
float Vida(void* e) {
    uint8_t* ct = Dunia::CEntity::Component(e, Dunia::CFCXCountersComponent::kClassId);
    uint8_t* v = ct ? *reinterpret_cast<uint8_t**>(ct + Dunia::CFCXCountersComponent::kHealth) : nullptr;
    return v ? *reinterpret_cast<float*>(v + Dunia::CCounter::kCurrentValue) : 1.0f;
}
}
void Limpar() { g_vivos.clear(); g_mortos.clear(); g_olhar.clear(); g_ja.clear(); g_proxConta = 0; }
// uma vez por segundo: quem morreu e onde esta o corpo (ele pode cair ou ser jogado); corpo removido sai da lista
void Quadro(double agora) {
    if (agora < g_proxConta) return;
    g_proxConta = agora + 1.0;
    for (auto it = g_vivos.begin(); it != g_vivos.end();) {
        void* px = Dunia::CEntitySystem::ProxyOf(it->second.ent);
        uint8_t* e = px ? Dunia::CEntityProxy::EntityOf(px) : nullptr;
        bool sai = !e;
        if (e && Vida(e) <= 0.0f) {
            Morto& m = g_mortos[it->first]; if (m.desde == 0) m.desde = agora;
            Game::Position(e, m.p);
        }
        if (px) Dunia::CEntityProxy::DecRef(px);
        if (sai) { g_mortos.erase(it->first); it = g_vivos.erase(it); } else ++it;
    }
}
// por soldado, 4 vezes por segundo
void Soldado(void* sh, void* ag, uint32_t id, void* pe, double agora) {
    g_vivos[id] = {Game::FullId(pe), agora};
    if (g_mortos.empty() || !g_setVec3 || g_mortos.count(id)) return;
    Olhar& o = g_olhar[id]; if (agora < o.proximo) return; o.proximo = agora + 0.25;
    uint8_t* a = static_cast<uint8_t*>(ag);
    const int estado = *reinterpret_cast<int*>(a + kEstado);
    if (estado < 0 || estado > 1) return;            // ja em alerta ou lutando
    void* pw = Shooting::ShooterPawn(sh);
    if (!pw || Game::VehicleOf(pw) || Vida(pe) <= 0.0f || !Ray::Install()) return;
    float p[3], f[3]; Game::Position(pe, p); Game::Forward(pe, f);
    const float olho[3] = {p[0], p[1], p[2] + (Shooting::Stance(pw) == Shooting::kStanding ? 1.65f : 1.1f)};
    const float fl = std::hypot(f[0], f[1]), alcance = Civis::Noite() ? kNoite : kDia;
    uint32_t achou = 0; float melhor = alcance;
    for (auto& [cid, m] : g_mortos) {
        if (agora - m.desde < 1.5 || m.reagiram >= 3 || g_ja.count({id, cid})) continue;
        const float dx = m.p[0] - olho[0], dy = m.p[1] - olho[1], dz = m.p[2] + 0.35f - olho[2];
        const float h = std::hypot(dx, dy), d = std::sqrt(h * h + dz * dz);
        if (d >= melhor || d < 0.5f) continue;
        if (h > 2.0f && fl > 0.01f && (dx * f[0] + dy * f[1]) / (h * fl) < kCone) continue;
        const float dir[3] = {dx / d, dy / d, dz / d};
        if (!Ray::Clear(olho, dir, d - 0.45f)) continue;
        achou = cid; melhor = d;
    }
    if (!achou) { o.alvo = 0; o.vezes = 0; return; }
    o.vezes = achou == o.alvo ? o.vezes + 1 : 1; o.alvo = achou;
    if (o.vezes < 3) return;                          // meio segundo com o corpo a vista
    Morto& m = g_mortos[achou];
    g_ja.insert({id, achou}); ++m.reagiram; o.vezes = 0;
    void* fatos = *reinterpret_cast<void**>(a + kFatos); if (!fatos) return;
    g_setVec3.get()(fatos, nullptr, &kCorpsePos, m.p);
    Shooting::SetFlag(ag, kCorpoVisto, true);
    *reinterpret_cast<int*>(a + kEstadoDesejado) = 2;
    if (++g_total <= 40) FCSE::Logf("corpos: soldado %08X viu o corpo de %08X a %.0f m e foi investigar", id, achou, melhor);
}
}
