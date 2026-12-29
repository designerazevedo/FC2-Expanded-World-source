#include <cstring>
// Civis (0.7 j), no mesmo plugin da IA (berserker.dll), porque precisa saber onde ha soldados e tiros.
// 1) Civis das vilas: com barulho de tiro a ate 50 m (explosao 80 m, silenciador 6 m), correm para a casa mais perto ou se abaixam com medo
//    (animacoes de reacao do proprio jogo); 30 s sem tiro perto, voltam para a rotina. (19/12/2026: 80% correm para um abrigo de civis_fuga.txt e se abaixam la; 20% se abaixam na hora)
// 2) De dia, longe de soldados: um grupo de 2 a 4 civis aparece numa estrada a 250-450 m, fora da vista
//    do jogador, e anda ate outro ponto da estrada e volta. Somem quando o jogador fica a mais de 1 km,
//    e de noite quando estao fora da vista.
// Tudo por Lua no fim do quadro (o mesmo caminho que o mundo.dll usa para as rotinas das vilas).
#include "fcse_api.h"
#include "dunia/lua.h"
#include "dunia/game.h"
#include "dunia/entity.h"
#include "dunia/player.h"
#include "dunia/ai.h"
#include "engine/game.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <string>
#include <vector>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
using namespace CombatOverhaul;

namespace Civis {
namespace {
struct Vila { int w; std::string id; float x, y; int anim, sexo; std::string casa; bool medo = false; double desde = 0, abaixar = 0;
    int etapa = 0, tent = 0; double prox = 0, parado = 0; float saida[2] = {}, ult[2] = {}, alvo[2] = {}; double correr = 0; std::string marca; float lar[3] = {}; std::vector<std::array<float, 3>> abrigos;
    // quem senta (civis_bar.txt): fisica desligada na cadeira, posicao escrita uma vez so (ninguem empurra, ninguem quica)
    bool senta = false, preso = false, semCadeira = false, morto = false; std::string pose; float cad[3] = {}, assentoZ = 0, ang = 0, vida = -1; unsigned long long idCad = 0; void* ent = nullptr; double tocar = 0; bool tocando = false; int toques = 0, acorda = 0; double nasceu = 0; int correcoes = 0; bool sumido = false; int cadVolta = 0; bool empurrada = false; };
struct Rua { int w; float x, y, z; };
struct Grupo {
    std::vector<std::string> ids; std::string marca[2]; float p[2][3]; int alvo = 1; double inicio = 0, proxTroca = 0;
    std::vector<bool> andando; int tentativas = 0; bool medo = false; double calmo = 0;
};
std::vector<Vila> g_vilas;
std::vector<Rua> g_ruas;
std::vector<Grupo> g_grupos;
struct Som { float x, y; double t; float r; };   // r: ate onde os civis ouvem
Som g_sons[48]; int g_nt = 0;
struct Sold { float x, y; double t; };
std::unordered_map<uint32_t, Sold> g_sold;
int g_mundo = 0, g_dia = -1;
double g_proxVilas = 0, g_proxGrupo = 0, g_proxHora = 0, g_proxSpawn = 0;
void* g_ultimo = nullptr;
uint32_t g_rng = 12345;
float Rnd() { g_rng = g_rng * 1664525u + 1013904223u; return (g_rng >> 8) / 16777216.0f; }
double Agora() { return GetTickCount() / 1000.0; }

using GetGlobalFn = void(__cdecl*)(void* state, const char* name);
FCSE::Relocation<GetGlobalFn> g_getGlobal{FCSE::Uplay(0x002AAF90)};
std::string LerGlobal(const char* nome) {
    if (!g_getGlobal || !Dunia::lua_tostring) return "?";
    void* s = Dunia::GetScriptSystem.get()();
    if (!s) return "?";
    void* state = *static_cast<void**>(s);
    char** top = static_cast<char**>(state); char* salvo = *top;
    g_getGlobal.get()(state, nome);
    const char* v = Dunia::lua_tostring.get()(state, -1);
    std::string r = v ? v : "nil";
    *top = salvo;
    return r;
}
bool Rodar(const std::string& code) {
    if (!Dunia::GetScriptSystem || !Dunia::CScriptSystem::ExecuteBuffer) return false;
    void* s = Dunia::GetScriptSystem.get()();
    if (!s) return false;
    return Dunia::CScriptSystem::ExecuteBuffer.get()(s, nullptr, code.c_str(), code.size(), "civis");
}
const char* kLua =
    "CivCB=CivCB or {} function CivCB:Ok() end "
    "function CivAnim(id,a) local m=CDominoManager_GetInstance() local s,c=m:SendCommandEventToEntity2(id,\"PlayAnim\",CivCB,\"Ok\",a,1,1) "
    "if s~=1 and c~=nil then m:RemoveCommandEventToEntity(id,c) end return s end "
    "function CivIr(id,d,v) local m=CDominoManager_GetInstance() local s,c=m:SendCommandEventToEntity2(id,\"MoveTo\",CivCB,\"Ok\",d,v,0) "
    "if s~=1 and c~=nil then m:RemoveCommandEventToEntity(id,c) end return s end "
    // Solta o civil da animacao em laco NA HORA: tocar uma animacao que nao existe corta a atual (InterruptAnim so solta no fim do
    // ciclo, 2 a 6 s). 0,5 s depois ele aceita correr: 10 de 10 sairam em 1,6 s, sentados e fumando (19/12/2026, curta_civil_t.py)
    "function CivSolta(id) CivCurto(id,\"ew_nada\") end "
    // quem esta andando ignora outro MoveTo ate receber esta ordem de parar (5 de 5 viraram em 1,2 s)
    "function CivPara(id) CDominoManager_GetInstance():SendCommandEventToEntity(id,\"MoveToStopped\") end "
    "function CivCurto(id,a) local m=CDominoManager_GetInstance() local s,c=m:SendCommandEventToEntity2(id,\"PlayAnim\",CivCB,\"Ok\",a,0,1) if s~=1 and c~=nil then m:RemoveCommandEventToEntity(id,c) end end "
    "function CivCorre(id,d,v) CDominoManager_GetInstance():SendCommandEventToEntity(id,\"MoveTo\",d,v,0) end ";
const char* kMedo[2][2] = {{"civilians_male01_reaction", "civilians_male02_reaction"}, {"civilians_female01_reaction", "civilians_female02_reaction"}};
const char* kRotina[4] = {"Pawn_ST_Rest_SitOnGroundV1", "pawn_st_rest_smoke", "Grin_CivilianBystander_Male_Wait", "Grin_CivilianBystander_Female_Wait"};

std::string Pasta() {
    char c[MAX_PATH]; HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&Pasta, &h);
    GetModuleFileNameA(h, c, MAX_PATH);
    std::string d(c); return d.substr(0, d.find_last_of("\\/") + 1);
}
// o barulho mais recente que se ouve daqui, ou nada
const Som* Ouve(float x, float y, double janela, double agora) {
    const Som* m = nullptr;
    for (auto& i : g_sons) if (i.r > 0 && agora - i.t < janela && std::hypot(i.x - x, i.y - y) < i.r && (!m || i.t > m->t)) m = &i;
    return m;
}
bool SoldadoPerto(float x, float y, float r, double agora) {
    for (auto& [id, s] : g_sold) if (agora - s.t < 10.0 && std::hypot(s.x - x, s.y - y) < r) return true;
    return false;
}
// fora da vista: mais de 75 graus do lado para onde o jogador olha
bool ForaDaVista(const float pl[3], const float fw[3], float x, float y) {
    const float dx = x - pl[0], dy = y - pl[1], d = std::hypot(dx, dy), f = std::hypot(fw[0], fw[1]);
    if (d < 1 || f < 1e-3f) return true;
    return (dx * fw[0] + dy * fw[1]) / (d * f) < std::cos(75.0f * 3.14159265f / 180.0f);
}
void Remover(Grupo& g) {
    std::string c;
    for (auto& i : g.ids) c += "RemoveEntity(\"" + i + "\") ";
    for (auto& m : g.marca) if (!m.empty()) c += "RemoveEntity(\"" + m + "\") ";
    Rodar(c);
}
void Posicao(const Grupo& g, double agora, float out[2]) {
    const float* a = g.p[1 - g.alvo]; const float* b = g.p[g.alvo];
    const float d = std::hypot(b[0] - a[0], b[1] - a[1]);
    const float k = d > 1 ? std::fmin(1.0f, (float)((agora - g.inicio) * 1.3) / d) : 1.0f;
    out[0] = a[0] + (b[0] - a[0]) * k; out[1] = a[1] + (b[1] - a[1]) * k;
}

// marcador invisivel para onde o civil corre
std::string Marcador(const float* q) {
    char b[200]; std::snprintf(b, sizeof b, "CivMk=tostring(SpawnEntityFromArchetype(\"Domino.Buddies.SpawnPointBuddy\",%.2f,%.2f,%.2f,0,0,0))", q[0], q[1], q[2]);
    if (!Rodar(b)) return "";
    std::string r = LerGlobal("CivMk"); return (r == "nil" || r == "?" || r == "18446744073709551615" || r == "0") ? "" : r;
}
// etapas: 0 rotina, 1 soltando para correr, 2 correndo (velocidade 4 = 5 m/s), 3 abaixado, 4 soltando para voltar, 5 voltando andando, 6 soltando para se abaixar
bool Onde(const std::string& id, float out[3]) {
    void* p = Dunia::CEntitySystem::ProxyOf(std::strtoull(id.c_str(), nullptr, 10)); if (!p) return false;
    uint8_t* e = Dunia::CEntityProxy::EntityOf(p); if (e) Game::Position(e, out);
    Dunia::CEntityProxy::DecRef(p); return e != nullptr;
}
// manda andar e confere: o civil preso na animacao as vezes ignora a ordem; repete ate ele sair do lugar.
// devolve 0 a caminho, 1 chegou ou parou, 2 desistiu
int Andar(Vila& v, int vel, double agora, std::string& c) {
    float q[3]; if (!Onde(v.id, q)) return 2;
    if (std::hypot(q[0] - v.alvo[0], q[1] - v.alvo[1]) < 2.0f) return 1;
    if (std::hypot(q[0] - v.saida[0], q[1] - v.saida[1]) > 1.0f) {
        if (v.tent < 100) { FCSE::Logf("civis: %s saiu na ordem %d (velocidade %d)", v.id.c_str() + 12, v.tent, vel); v.tent += 100; v.parado = agora; }   // saiu: chegou quando fica parado 1,5 s
        if (std::hypot(q[0] - v.ult[0], q[1] - v.ult[1]) > 0.3f) { v.ult[0] = q[0]; v.ult[1] = q[1]; v.parado = agora; }
        return agora - v.parado > 1.5 ? 1 : 0;
    }
    if (agora < v.prox) return 0;
    if (v.tent >= 5) { FCSE::Logf("civis: %s nao saiu do lugar", v.id.c_str() + 12); return 2; }
    if (v.tent++ % 2) { c += "CivPara(\"" + v.id + "\") CivSolta(\"" + v.id + "\") "; v.prox = agora + 0.6; }   // nao saiu: solta de novo e repete
    else { c += "CivCorre(\"" + v.id + "\",\"" + v.marca + "\"," + std::to_string(vel) + ") "; v.prox = agora + 2.5; }
    v.parado = agora; return 0;
}
}
void Barulho(float x, float y, float raio);
namespace {
// ---- sentados do bar do Mike ----
using TagFn = void(__fastcall*)(void* unused);
using FisicaFn = void(__fastcall*)(void* fis, void* unused, int32_t liga);
FCSE::Relocation<uint8_t*> g_tagFis{FCSE::Pattern("83 3D ?? ?? ?? ?? 00 75 07 33 C9 E8 ?? ?? ?? ?? 68 ?? ?? ?? ?? 8B CE E8 ?? ?? ?? ?? 85 ED 8B F8 75 0D 85 FF 75 09")};
bool Fisica(void* e, bool liga) {   // o mesmo comando que o DevTools usa para atravessar paredes
    if (!g_tagFis || !Dunia::CEntity::GetComponent || !Dunia::CEntity::Lock) return false;
    uint8_t* s = g_tagFis.get();
    if (**reinterpret_cast<int32_t**>(s + 0x02) == 0) Dunia::CallTarget<TagFn>(s + 0x0B)(nullptr);
    Dunia::CEntity::Lock(e);
    void* f = Dunia::CEntity::GetComponent(e, nullptr, *reinterpret_cast<uint32_t**>(s + 0x11));
    if (!f) return false;
    Dunia::Slot<FisicaFn>(f, 0xB4 / sizeof(void*))(f, nullptr, liga ? 1 : 0); return true;
}
float VidaDe(void* e) {
    uint8_t* ct = Dunia::CEntity::Component(e, Dunia::CFCXCountersComponent::kClassId);
    uint8_t* vd = ct ? *reinterpret_cast<uint8_t**>(ct + Dunia::CFCXCountersComponent::kHealth) : nullptr;
    return vd ? *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue) : 1.0f;
}
// Uma bala de qualquer arma, de quem quer que seja, em qualquer parte do corpo, mata um civil (24/12/2026). Vida baixa nos dados nao serve:
// o jogo drena quem tem menos de uma barra e eles morriam sozinhos em 20 s. Civil = vida maxima 301 (so os EW_*_Civilian tem).
Dunia::CFCXCountersComponentAI::DamageHealthFn o_danoCivil = nullptr;
void __fastcall DanoCivil(void* c, void*, const uint8_t* s) {
    uint8_t* vd = c ? *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(c) + Dunia::CFCXCountersComponent::kHealth) : nullptr;
    const float mx = vd ? *reinterpret_cast<float*>(vd + Dunia::CCounter::kMaxValue) : 0.0f;
    if (s && mx > 300.5f && mx < 301.5f && (*reinterpret_cast<const uint32_t*>(s + 0x44) == 0xAB3FB98Au || *reinterpret_cast<const uint32_t*>(s + 0x48) == 3u)) {
        float* nivel = reinterpret_cast<float*>(const_cast<uint8_t*>(s) + 0x58); const uint32_t antes = *reinterpret_cast<uint32_t*>(nivel);
        const bool real = antes > 0x30000000u;   // nivel guardado como numero real ou inteiro
        if (real) *nivel = 1000.0f; else *reinterpret_cast<uint32_t*>(nivel) = 1000u;
        // o dano maximo da curva (1604) vezes o fator da perna nao chega a 301: com 1 de vida, o proprio golpe mata
        float& vida = *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue); if (vida > 1.0f) vida = 1.0f;
        o_danoCivil(c, nullptr, s); *reinterpret_cast<uint32_t*>(nivel) = antes;
        static int n = 0; if (n++ < 20) FCSE::Logf("civis: bala em civil (nivel %s %.1f), vida agora %.1f", real ? "real" : "inteiro", real ? *nivel : (float)antes, *reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue));
        return;
    }
    // Fogo, explosao, facao, batida: se o golpe tirou vida, por pouco que seja, vira golpe final (o fogo sozinho para em 51 de vida)
    const bool civil = s && mx > 300.5f && mx < 301.5f; float* vida = vd ? reinterpret_cast<float*>(vd + Dunia::CCounter::kCurrentValue) : nullptr; const float v0 = civil ? *vida : 0.0f;
    o_danoCivil(c, nullptr, s);
    if (!civil || !(*vida > 0.0f) || !(*vida < v0 - 0.5f)) return;
    uint32_t* tipo = reinterpret_cast<uint32_t*>(const_cast<uint8_t*>(s) + 0x48); uint32_t* nivel = reinterpret_cast<uint32_t*>(const_cast<uint8_t*>(s) + 0x58);
    const uint32_t t0 = *tipo, n0 = *nivel; const float v1 = *vida; const float mil = 1000.0f; *tipo = 3u;
    if (n0 > 0x30000000u) std::memcpy(nivel, &mil, 4); else *nivel = 1000u;
    *vida = 1.0f; o_danoCivil(c, nullptr, s); *tipo = t0; *nivel = n0;
    static int n = 0; if (n++ < 20) FCSE::Logf("civis: golpe tipo %u em civil, vida %.0f -> %.0f -> %.1f", t0, v0, v1, *vida);
}
void Por(void* e, const float* q, float graus) {
    Dunia::CEntity::Lock(e); Dunia::CEntity::SetPos(e, nullptr, q[0], q[1], q[2]);
    if (Dunia::CEntity::SetAngles) Dunia::CEntity::SetAngles(e, nullptr, 0.0f, 0.0f, graus * 0.01745329f);
}
// 29/12/2026 (usuario da Nexus: as cadeiras da frente do bar ja estavam fora do lugar quando ele chegou e os civis
// ficavam em pe): antes de desistir da cadeira, ela volta para o lugar dela (so a posicao), ate 3 vezes; o civil ainda
// nao sentou, entao a cadeira nao fica embaixo dele. Teste: plugins\civis_teste_cadeira.txt empurra a cadeira 1 m antes.
bool g_testeCadeira = false;
bool CadeiraDeVolta(Vila& v, const float* q) {
    if (v.preso || v.cadVolta >= 3) return false;
    void* p = Dunia::CEntitySystem::ProxyOf(v.idCad); if (!p) return false;
    bool ok = false;
    if (void* e = Dunia::CEntityProxy::EntityOf(p)) {
        Dunia::CEntity::Lock(e); Dunia::CEntity::SetPos(e, nullptr, v.cad[0], v.cad[1], v.cad[2]); ok = true;
        FCSE::Logf("civis: cadeira de %s estava %.2f m fora do lugar, devolvida (%d)", v.id.c_str() + 12, std::hypot(q[0] - v.cad[0], q[1] - v.cad[1]) + std::fabs(q[2] - v.cad[2]), v.cadVolta + 1);
    }
    Dunia::CEntityProxy::DecRef(p);
    if (ok) v.cadVolta++;
    return ok;
}
// levanta: poe ao lado da cadeira antes de religar a fisica, para a cadeira nao empurrar nem tombar
void Soltar(Vila& v) {
    if (!v.preso) return;
    v.preso = v.tocando = false;
    void* p = Dunia::CEntitySystem::ProxyOf(std::strtoull(v.id.c_str(), nullptr, 10)); if (!p) return;
    if (void* e = Dunia::CEntityProxy::EntityOf(p)) { Por(e, v.lar, v.ang); Fisica(e, true); }
    Dunia::CEntityProxy::DecRef(p);
}
// Emboscada no bar (missao A1SM03): da conversa com o Reuben ate o fim do ataque, os civis de DENTRO somem (pedido do usuario, 23/12/2026).
// O sinal e a camada A1SM03_Default, que a propria missao liga e desliga. Ninguem e apagado: ficam 300 m no alto, sem fisica, e voltam depois (embaixo da terra morrem afogados em segundos).
bool g_emboscada = false; double g_proxEmb = 0, g_carregou = 0;
void Emboscada(double agora) {
    if (agora < g_proxEmb) return;
    g_proxEmb = agora + 1.0;
    Rodar("CivE=0 CivEm=CGameMissionMgr_GetInstance():GetMission(\"Missions/StoryMissions/A1SM03/A1SM03_Default\") if CivEm~=nil then if CivEm:IsEnabled()==1 then CivE=1 end end");
    const bool e = LerGlobal("CivE") == "1";
    if (e != g_emboscada) FCSE::Logf("civis: emboscada no bar %s", e ? "comecou, os de dentro somem" : "acabou, os de dentro voltam");
    g_emboscada = e;
}
// todo quadro, so perto do bar
void Sentados(const float pl[3], const float fw[3], double agora) {
    std::string c;
    for (auto& v : g_vilas) {
        if (!v.senta || v.w != g_mundo || v.morto || std::hypot(v.x - pl[0], v.y - pl[1]) > 200.0f) continue;
        void* p = Dunia::CEntitySystem::ProxyOf(std::strtoull(v.id.c_str(), nullptr, 10));
        void* e = p ? Dunia::CEntityProxy::EntityOf(p) : nullptr;
        if (!e) { v.ent = nullptr; v.preso = v.tocando = false; v.vida = -1; if (p) Dunia::CEntityProxy::DecRef(p); continue; }
        if (e != v.ent) { v.ent = e; v.acorda = 0; v.nasceu = agora; v.preso = v.tocando = false; v.vida = -1; }
        const float vida = VidaDe(e);
        if (v.abrigos.empty() && vida > 0.0f && v.sumido != g_emboscada) {   // some ou volta sem o jogador ver (ao carregar um save, na hora)
            const float dj = std::hypot(v.x - pl[0], v.y - pl[1]);
            if (dj > 60.0f || (g_emboscada && ForaDaVista(pl, fw, v.x, v.y)) || agora < g_carregou + 12.0) {   // para voltar, so com o jogador longe do bar
                v.sumido = g_emboscada; v.etapa = 0; v.medo = v.preso = v.tocando = false; v.acorda = 0; v.nasceu = agora;
                if (!v.marca.empty()) { c += "RemoveEntity(\"" + v.marca + "\") "; v.marca.clear(); }
                if (!v.sumido) Por(e, v.lar, v.ang);
            }
        }
        if (v.sumido && vida > 0.0f) {
            const float fundo[3] = {v.x, v.y, v.assentoZ + 300.0f}; float q[3]; Game::Position(e, q);
            if (std::fabs(q[2] - fundo[2]) > 0.5f && Fisica(e, false)) Por(e, fundo, v.ang);
            v.vida = vida; Dunia::CEntityProxy::DecRef(p); continue;
        }
        if (vida <= 0.0f) { if (v.preso) Fisica(e, true); v.preso = false; v.morto = true; Dunia::CEntityProxy::DecRef(p); continue; }
        if (v.vida >= 0 && vida < v.vida - 0.5f) Barulho(v.x, v.y, 6.5f);   // ferido por arma silenciada: assusta quem esta na mesa
        v.vida = vida;
        if (v.etapa == 0) {
            // Dentro do bar, quem perde a fisica antes de o jogo acordar o personagem congela em pe e ignora toda ordem (mulher do banco, 23/12).
            // Religar por um instante acorda: feito uma vez, com o jogador ainda do lado de fora.
            const float dj = std::hypot(v.x - pl[0], v.y - pl[1]);
            if (v.acorda == 0 && v.abrigos.empty() && dj > 8.0f && dj < 45.0f && agora > v.nasceu + 2.0 && LerGlobal("VidaRecursos") == "1") {
                Soltar(v); c += "CivAnim(\"" + v.id + "\",\"" + kMedo[v.sexo][0] + "\") "; v.acorda = 1; v.tocar = agora + 1.5;
            }
            if (v.acorda == 1) { if (agora < v.tocar) { Dunia::CEntityProxy::DecRef(p); continue; } v.acorda = 2; }
            float q[3];
            if (g_testeCadeira && !v.empurrada && !v.preso && v.idCad) {   // so no teste: empurra a cadeira 1 m
                v.empurrada = true;
                if (void* pc = Dunia::CEntitySystem::ProxyOf(v.idCad)) { if (void* ec = Dunia::CEntityProxy::EntityOf(pc)) { Dunia::CEntity::Lock(ec); Dunia::CEntity::SetPos(ec, nullptr, v.cad[0] + 1.0f, v.cad[1], v.cad[2]); } Dunia::CEntityProxy::DecRef(pc); }
            }
            if (!v.semCadeira && Onde(std::to_string(v.idCad), q) && std::hypot(q[0] - v.cad[0], q[1] - v.cad[1]) + std::fabs(q[2] - v.cad[2]) > 0.35f && !CadeiraDeVolta(v, q)) {
                v.semCadeira = true; FCSE::Logf("civis: cadeira de %s saiu do lugar, fica em pe", v.id.c_str() + 12);
                if (v.preso) { c += "CivSolta(\"" + v.id + "\") "; Soltar(v); v.tocar = agora + 0.6; }
            }
            const float lugar[3] = {v.x, v.y, v.assentoZ};
            if (!v.semCadeira) {
                if (!v.preso) { if (Fisica(e, false)) { Por(e, lugar, v.ang); v.preso = true; v.toques = 0; c += "CivSolta(\"" + v.id + "\") "; v.tocar = agora + 0.6 + (v.id.back() - '0') * 0.3; } }
                else { Game::Position(e, q); if (std::hypot(q[0] - lugar[0], q[1] - lugar[1]) + std::fabs(q[2] - lugar[2]) > 0.05f) { Por(e, lugar, v.ang); if (++v.correcoes <= 5) FCSE::Logf("civis: %s saiu %.2f %.2f %.2f da cadeira, corrigido", v.id.c_str() + 12, q[0] - lugar[0], q[1] - lugar[1], q[2] - lugar[2]); } }
            }
            if (!v.tocando && agora >= v.tocar) {
                v.tocar = agora + 1.0;
                if (LerGlobal("VidaRecursos") == "1" && Rodar(std::string(kLua) + "CivS=0 CivS=CivAnim(\"" + v.id + "\",\"" + (v.semCadeira ? "pawn_st_rest_smoke" : v.pose) + "\")") && LerGlobal("CivS") == "1") { if (++v.toques >= 3) v.tocando = true; else v.tocar = agora + (v.toques == 1 ? 1.5 : 4.0); }   // o jogo as vezes aceita e nao toca: repete
            }
        } else { v.tocando = false; v.toques = 0; }
        Dunia::CEntityProxy::DecRef(p);
    }
    if (!c.empty()) Rodar(std::string(kLua) + c);
}
constexpr float kCorrem = 0.8f;   // a maioria corre; o resto se abaixa na hora
void Vilas(const float pl[3], const float fw[3], double agora) {
    std::string c, limpa;
    int correm = 0, abaixam = 0;
    for (auto& v : g_vilas) {
        const float longe = std::hypot(v.x - pl[0], v.y - pl[1]);
        if (v.w != g_mundo || longe > 220.0f) {
            if (v.etapa && (v.w != g_mundo || longe > 340.0f)) { if (!v.marca.empty()) limpa += "RemoveEntity(\"" + v.marca + "\") "; v.marca.clear(); v.etapa = 0; v.medo = false; }
            continue;
        }
        if (v.morto || v.sumido) continue;
        const Som* tiro = Ouve(v.x, v.y, 3.0, agora);
        const std::string medo = "CivAnim(\"" + v.id + "\",\"" + kMedo[v.sexo][(v.id.back() & 1)] + "\") ";
        if (tiro) v.desde = agora;
        if (tiro && (v.etapa == 0 || v.etapa == 4 || v.etapa == 5)) {
            const bool anda = v.etapa == 5;
            if (!v.marca.empty()) { limpa += "RemoveEntity(\"" + v.marca + "\") "; v.marca.clear(); }
            if (!v.abrigos.empty() && Rnd() < kCorrem) {
                // abrigo mais longe do tiro, com um pouco de acaso para nao irem todos ao mesmo lugar
                const float tx = tiro->x, ty = tiro->y;
                const std::array<float, 3>* m = nullptr; float nota = -1e9f;
                for (auto& q : v.abrigos) { const float n = std::fmin(std::hypot(q[0] - tx, q[1] - ty), std::hypot(q[0] - pl[0], q[1] - pl[1])) + Rnd() * 10.0f; if (n > nota) { nota = n; m = &q; } }
                v.marca = Marcador(m->data());
                if (!v.marca.empty()) {
                    v.etapa = 1; v.abaixar = agora + 0.5 + Rnd() * 0.4; correm++;
                    if (anda) c += "CivPara(\"" + v.id + "\") "; else c += "CivSolta(\"" + v.id + "\") ";
                    float q[3]; if (!Onde(v.id, q)) { q[0] = v.x; q[1] = v.y; }
                    v.saida[0] = v.ult[0] = q[0]; v.saida[1] = v.ult[1] = q[1]; v.alvo[0] = (*m)[0]; v.alvo[1] = (*m)[1]; v.tent = 0; v.prox = 0; v.parado = agora;
                    continue;
                }
            }
            if (anda) c += "CivPara(\"" + v.id + "\") ";
            v.etapa = 6; v.abaixar = agora + Rnd() * 0.5; abaixam++;
        } else if (v.etapa == 1 && agora >= v.abaixar) { if (v.preso) { Soltar(v); v.saida[0] = v.ult[0] = v.lar[0]; v.saida[1] = v.ult[1] = v.lar[1]; } v.etapa = 2; Andar(v, 4, agora, c); }
        else if (v.etapa == 6) { if (agora >= v.abaixar) { Soltar(v); c += medo; v.etapa = 3; } }
        else if (v.etapa == 2) { if (Andar(v, 4, agora, c)) { c += "CivPara(\"" + v.id + "\") " + medo; v.etapa = 3; } }
        else if (v.etapa == 3 && agora - v.desde > 30.0) {   // calmo: volta para o lugar dele
            if (!v.marca.empty()) { limpa += "RemoveEntity(\"" + v.marca + "\") "; v.marca = Marcador(v.lar); }
            c += "CivSolta(\"" + v.id + "\") "; v.etapa = 4; v.abaixar = agora + 0.8;
        } else if (v.etapa == 4 && agora >= v.abaixar) {
            float q[3]; if (!Onde(v.id, q)) { q[0] = v.x; q[1] = v.y; }
            v.saida[0] = v.ult[0] = q[0]; v.saida[1] = v.ult[1] = q[1]; v.alvo[0] = v.lar[0]; v.alvo[1] = v.lar[1]; v.tent = 0; v.prox = 0; v.parado = agora; v.etapa = 5;
        } else if (v.etapa == 5 && (v.marca.empty() || Andar(v, 1, agora, c))) {
            if (v.senta) {   // so volta para a cadeira se chegou nela, ou se o jogador nao esta vendo
                float q[3]; const bool ha = Onde(v.id, q);
                if (ha && std::hypot(q[0] - v.lar[0], q[1] - v.lar[1]) > 2.6f && !ForaDaVista(pl, fw, q[0], q[1])) { v.tent = 0; v.prox = agora + 4.0; v.saida[0] = q[0]; v.saida[1] = q[1]; continue; }
                c += "CivPara(\"" + v.id + "\") CivSolta(\"" + v.id + "\") "; v.preso = v.tocando = false;
            } else c += "CivAnim(\"" + v.id + "\",\"" + kRotina[v.anim & 3] + "\") "; v.etapa = 0;
            if (!v.marca.empty()) { limpa += "RemoveEntity(\"" + v.marca + "\") "; v.marca.clear(); }
        }
    }
    if (!c.empty()) Rodar(std::string(kLua) + c);
    if (!limpa.empty()) Rodar(limpa);
    if (correm + abaixam) FCSE::Logf("civis: barulho de tiro, %d correm para abrigo, %d se abaixam", correm, abaixam);
}

void NovoGrupo(const float pl[3], const float fw[3], double agora) {
    std::vector<int> cand;
    for (int i = 0; i < (int)g_ruas.size(); ++i) {
        const Rua& r = g_ruas[i];
        if (r.w != g_mundo) continue;
        const float d = std::hypot(r.x - pl[0], r.y - pl[1]);
        if (d < 250 || d > 450 || !ForaDaVista(pl, fw, r.x, r.y) || SoldadoPerto(r.x, r.y, 200, agora)) continue;
        cand.push_back(i);
    }
    if (cand.empty()) return;
    const Rua& a = g_ruas[cand[(size_t)(Rnd() * cand.size()) % cand.size()]];
    std::vector<int> fim;
    for (int i = 0; i < (int)g_ruas.size(); ++i) {
        const Rua& r = g_ruas[i];
        const float d = std::hypot(r.x - a.x, r.y - a.y);
        if (r.w == g_mundo && d > 200 && d < 450 && std::hypot(r.x - pl[0], r.y - pl[1]) > 150) fim.push_back(i);
    }
    if (fim.empty()) return;
    const Rua& b = g_ruas[fim[(size_t)(Rnd() * fim.size()) % fim.size()]];
    const int n = 2 + (int)(Rnd() * 3);
    const float yaw = std::atan2(b.y - a.y, b.x - a.x) * 180.0f / 3.14159265f - 90.0f;
    char buf[256];
    std::string c = "CivNovo=\"\" function S(n,x,y,z,r) local i=SpawnEntityFromArchetype(n,x,y,z,0,0,r) CivNovo=CivNovo..tostring(i)..\" \" end ";
    std::snprintf(buf, sizeof buf, "S(\"Domino.Buddies.SpawnPointBuddy\",%.2f,%.2f,%.2f,0) S(\"Domino.Buddies.SpawnPointBuddy\",%.2f,%.2f,%.2f,0) ", a.x, a.y, a.z, b.x, b.y, b.z);
    c += buf;
    for (int k = 0; k < n; ++k) {
        const float ox = (k % 2 ? 1.4f : -1.4f) * ((k + 1) / 2), oy = -1.2f * (k / 2);
        std::snprintf(buf, sizeof buf, "S(\"%s\",%.2f,%.2f,%.2f,%.0f) ", Rnd() < 0.5f ? "buddies.Civilians.EW_Male_Civilian" : "buddies.Civilians.EW_Female_Civilian_NoDress", a.x + ox, a.y + oy, a.z + 0.3f, yaw);
        c += buf;
    }
    if (!Rodar(c)) { FCSE::Logf("civis: o Lua recusou criar o grupo"); return; }
    std::string ids = LerGlobal("CivNovo");
    std::vector<std::string> v; size_t p = 0;
    while (p < ids.size()) { size_t q = ids.find(' ', p); if (q == std::string::npos) q = ids.size(); if (q > p) v.push_back(ids.substr(p, q - p)); p = q + 1; }
    if (v.size() < 3 || v[0] == "18446744073709551615" || v[2] == "18446744073709551615") {
        FCSE::Logf("civis: o jogo nao criou o grupo (%s)", ids.c_str());
        if (!v.empty()) { Grupo g; g.marca[0] = v[0]; if (v.size() > 1) g.marca[1] = v[1]; for (size_t i = 2; i < v.size(); ++i) g.ids.push_back(v[i]); Remover(g); }
        g_proxSpawn = agora + 120; return;
    }
    Grupo g; g.marca[0] = v[0]; g.marca[1] = v[1];
    for (size_t i = 2; i < v.size(); ++i) g.ids.push_back(v[i]);
    g.andando.assign(g.ids.size(), false);
    g.p[0][0] = a.x; g.p[0][1] = a.y; g.p[0][2] = a.z; g.p[1][0] = b.x; g.p[1][1] = b.y; g.p[1][2] = b.z;
    g.alvo = 1; g.inicio = agora;
    g.proxTroca = agora + std::hypot(b.x - a.x, b.y - a.y) / 1.1 + 25.0;
    g_grupos.push_back(g);
    FCSE::Logf("civis: grupo de %d aparece na estrada em %.0f %.0f (a %.0f m, fora da vista), vai para %.0f %.0f",
               (int)g.ids.size(), a.x, a.y, std::hypot(a.x - pl[0], a.y - pl[1]), b.x, b.y);
}

void Grupos(const float pl[3], const float fw[3], double agora) {
    std::string c;
    for (size_t gi = 0; gi < g_grupos.size();) {
        Grupo& g = g_grupos[gi];
        float pos[2]; Posicao(g, agora, pos);
        const float d = std::hypot(pos[0] - pl[0], pos[1] - pl[1]);
        const bool longe = std::hypot(g.p[0][0] - pl[0], g.p[0][1] - pl[1]) > 1000 && std::hypot(g.p[1][0] - pl[0], g.p[1][1] - pl[1]) > 1000;
        const bool noite = g_dia == 0 && d > 150 && ForaDaVista(pl, fw, pos[0], pos[1]);
        if (longe || noite) {
            Remover(g); FCSE::Logf("civis: grupo some (%s)", longe ? "jogador a mais de 1 km" : "noite, fora da vista");
            g_grupos.erase(g_grupos.begin() + gi); continue;
        }
        const Som* tiro = Ouve(pos[0], pos[1], 3.0, agora);
        if (tiro) {
            if (!g.medo) {
                const float d0 = std::hypot(g.p[0][0] - pl[0], g.p[0][1] - pl[1]), d1 = std::hypot(g.p[1][0] - pl[0], g.p[1][1] - pl[1]);
                g.alvo = d1 > d0 ? 1 : 0;
                for (size_t k = 0; k < g.ids.size(); ++k)
                    if (c += "CivPara(\"" + g.ids[k] + "\") "; k % 4 == 3) c += "CivAnim(\"" + g.ids[k] + "\",\"" + kMedo[k & 1][k / 2 & 1] + "\") ";
                    else c += "CivCorre(\"" + g.ids[k] + "\",\"" + g.marca[g.alvo] + "\",4) ";
                FCSE::Logf("civis: tiroteio, grupo da estrada corre");
            }
            g.medo = true; g.calmo = agora;
        } else if (g.medo && agora - g.calmo > 30.0) {
            g.medo = false; for (size_t k = 3; k < g.ids.size(); k += 4) c += "CivSolta(\"" + g.ids[k] + "\") "; g.andando.assign(g.ids.size(), false); g.tentativas = 0; g.inicio = agora;
        }
        if (!g.medo) {
            if (agora > g.proxTroca) {   // chegou: volta para o outro ponto
                g.alvo = 1 - g.alvo; g.inicio = agora; g.andando.assign(g.ids.size(), false); g.tentativas = 0;
                g.proxTroca = agora + std::hypot(g.p[1][0] - g.p[0][0], g.p[1][1] - g.p[0][1]) / 1.1 + 25.0;
            }
            bool falta = false;
            for (size_t k = 0; k < g.ids.size(); ++k) if (!g.andando[k]) falta = true;
            if (falta && g.tentativas < 30) {
                g.tentativas++;
                std::string q = "CivOk=\"\" ";
                for (size_t k = 0; k < g.ids.size(); ++k)
                    if (!g.andando[k]) q += "CivOk=CivOk..(CivIr(\"" + g.ids[k] + "\",\"" + g.marca[g.alvo] + "\",1)==1 and \"1\" or \"0\") ";
                    else q += "CivOk=CivOk..\"1\" ";
                Rodar(std::string(kLua) + q);
                const std::string r = LerGlobal("CivOk");
                int ok = 0;
                for (size_t k = 0; k < g.ids.size() && k < r.size(); ++k) if (r[k] == '1') { g.andando[k] = true; ok++; }
                if (ok == (int)g.ids.size()) FCSE::Logf("civis: grupo andando (%d aceitaram o MoveTo na tentativa %d)", ok, g.tentativas);
                else if (g.tentativas == 30) FCSE::Logf("civis: grupo nao anda: so %d de %d aceitaram o MoveTo (%s)", ok, (int)g.ids.size(), r.c_str());
            }
        }
        ++gi;
    }
    if (!c.empty()) Rodar(std::string(kLua) + c);
}
}

bool Noite() { return g_dia == 0; }
void Barulho(float x, float y, float raio) {
    const double t = Agora();
    for (auto& i : g_sons) if (i.r == raio && std::fabs(i.x - x) < 4 && std::fabs(i.y - y) < 4) { i.t = t; return; }   // a rajada conta como um barulho so
    g_sons[g_nt] = {x, y, t, raio}; g_nt = (g_nt + 1) % 48;
}
void Soldado(uint32_t id, float x, float y, bool vivo) {
    if (vivo) g_sold[id] = {x, y, Agora()}; else g_sold.erase(id);
}
void Carregar() {
    const std::string d = Pasta();
    if (FILE* f = fopen((d + "civis_vilas.txt").c_str(), "r")) {
        int w, a, s; char id[32], casa[32]; float x, y;
        while (fscanf(f, "%d %31s %f %f %d %d %31s", &w, id, &x, &y, &a, &s, casa) == 7) { Vila v; v.w = w; v.id = id; v.x = x; v.y = y; v.anim = a; v.sexo = s & 1; v.casa = casa; g_vilas.push_back(v); }
        fclose(f);
    }
    if (FILE* f = fopen((d + "civis_fuga.txt").c_str(), "r")) {
        char id[32]; float l[3]; int n;
        while (fscanf(f, "%31s %f %f %f %d", id, &l[0], &l[1], &l[2], &n) == 5) {
            Vila* q = nullptr; for (auto& v : g_vilas) if (v.id == id) { q = &v; break; }
            if (q) for (int i = 0; i < 3; ++i) q->lar[i] = l[i];
            for (int i = 0; i < n; ++i) { std::array<float, 3> a; if (fscanf(f, "%f %f %f", &a[0], &a[1], &a[2]) != 3) break; if (q) q->abrigos.push_back(a); }
        }
        fclose(f);
    }
    int bar = 0;
    if (FILE* t = fopen((d + "civis_teste_cadeira.txt").c_str(), "r")) { fclose(t); g_testeCadeira = true; FCSE::Logf("civis: TESTE das cadeiras ligado"); }
    if (FILE* f = fopen((d + "civis_bar.txt").c_str(), "r")) {   // w id sexo pose x y z ang idCadeira cx cy cz lx ly lz n (x y z)*n
        int w, sx, n; char id[32], pose[64]; float a[4], k[3], l[3]; unsigned long long ic;
        while (fscanf(f, "%d %31s %d %63s %f %f %f %f %llu %f %f %f %f %f %f %d", &w, id, &sx, pose, &a[0], &a[1], &a[2], &a[3], &ic, &k[0], &k[1], &k[2], &l[0], &l[1], &l[2], &n) == 16) {
            Vila v; v.w = w; v.id = id; v.sexo = sx & 1; v.anim = 1; v.casa = "0"; v.senta = true; v.pose = pose; v.x = a[0]; v.y = a[1]; v.assentoZ = a[2]; v.ang = a[3]; v.idCad = ic;
            for (int i = 0; i < 3; ++i) { v.cad[i] = k[i]; v.lar[i] = l[i]; }
            for (int i = 0; i < n; ++i) { std::array<float, 3> q; if (fscanf(f, "%f %f %f", &q[0], &q[1], &q[2]) != 3) break; v.abrigos.push_back(q); }
            g_vilas.push_back(v); ++bar;
        }
        fclose(f);
    }
    FCSE::Logf("civis: %d sentados no bar", bar);
    if (FILE* f = fopen((d + "civis_ruas.txt").c_str(), "r")) {
        Rua r; while (fscanf(f, "%d %f %f %f", &r.w, &r.x, &r.y, &r.z) == 4) g_ruas.push_back(r);
        fclose(f);
    }
    FCSE::Logf("civis: %d civis das vilas, %d pontos de estrada para grupos", (int)g_vilas.size(), (int)g_ruas.size());
}
// no fim do quadro
int Mundo() { return g_mundo; }
void Quadro() {
    void* pl = Game::PlayerEntity();
    if (!pl) { g_ultimo = nullptr; return; }
    const double agora = Agora();
    if (pl != g_ultimo) {   // jogo carregado: o mundo e os grupos sao outros
        g_ultimo = pl; g_mundo = 0; g_grupos.clear(); for (auto& v : g_vilas) { v.medo = false; v.etapa = 0; v.marca.clear(); v.preso = v.tocando = v.semCadeira = v.morto = v.sumido = false; v.cadVolta = 0; v.empurrada = false; v.ent = nullptr; v.vida = -1; v.correcoes = 0; }
        g_emboscada = false; g_proxEmb = 0; g_carregou = agora; g_proxHora = agora + 5; g_proxSpawn = agora + 40; g_sold.clear();
        return;
    }
    float p[3], fw[3]; Game::Position(pl, p); Game::Forward(pl, fw);
    if (agora >= g_proxHora) {
        g_proxHora = agora + 10;
        Rodar("CivH=CDynamicEnvironmentManager_GetInstance():GetScriptedTimeOfDay() "
              "CivM=(IsEntityLoaded(\"2099809000000000001\")==1 and 1) or (IsEntityLoaded(\"2099809000000000002\")==1 and 2) or 0");
        const int h = std::atoi(LerGlobal("CivH").c_str());
        const int m = std::atoi(LerGlobal("CivM").c_str());
        const int dia = (h >= 6 && h < 18) ? 1 : 0;
        if (m != g_mundo || dia != g_dia) FCSE::Logf("civis: mundo %d, %d horas (%s)", m, h, dia ? "dia" : "noite");
        g_mundo = m; g_dia = dia;
    }
    if (!g_mundo) return;
    if (agora >= g_proxVilas) { g_proxVilas = agora + 0.25; Vilas(p, fw, agora); }
    Emboscada(agora); Sentados(p, fw, agora);
    if (agora >= g_proxGrupo) {
        g_proxGrupo = agora + 1.0;
        Grupos(p, fw, agora);
        if (g_dia == 1 && g_grupos.size() < 2 && agora >= g_proxSpawn && !SoldadoPerto(p[0], p[1], 250, agora)) {
            g_proxSpawn = agora + 45 + Rnd() * 45;
            NovoGrupo(p, fw, agora);
        }
    }
}
bool LigarBala(const FCSE_PluginAPI* api) {
    return api->Hook((void*)Dunia::CFCXCountersComponentAI::DamageHealth.address(), (void*)&DanoCivil, (void**)&o_danoCivil);
}
}
