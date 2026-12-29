#define _CRT_SECURE_NO_WARNINGS
// Mundo Expandido: teleporte, civis com rotina, dano recebido e mapa todo (sem modo deus e sem mexer na malaria); antes "Testes": modo deus e teleporte pelo Mapa-FC2.html, duas opcoes no menu de mods (FCSE).
// Enderecos e padroes vindos do SDK (mods/DevTools: invincibility.cpp, game_profile.cpp,
// pawn_tick.cpp, engine/world.cpp) e de docs/engine-internals/cheat-flags-and-economy.md.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#pragma comment(lib, "user32.lib")
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "fcse_api.h"
#include "dunia/entity.h"
#include "dunia/player.h"
#include "dunia/vehicle.h"
#include "dunia/lua.h"
#include "dunia/game.h"
#include "dunia/sound.h"
#include "dunia/memory.h"
#include <cmath>
#include <string>
#include <vector>
#include <tlhelp32.h>
#include <psapi.h>

namespace {
const int kPorta = 47321;

// ---- tick do jogador (CPawnInputListener::Update; ECX = pawn) ----
// Enderecos dentro de funcoes, medidos no Dunia.dll desta copia (a biblioteca de enderecos so conhece inicios de
// funcao, e o DevTools engancha nos mesmos pontos e muda os bytes que um padrao procuraria).
uint8_t* g_inputPass = nullptr;  // RVA 0x144AA6
constexpr size_t kLivePawn = 0x16;

// ---- perfil do jogo: GodMode em +0x94 ----
uint8_t* g_profileLoad = nullptr;  // RVA 0x737C06
void** g_profile = nullptr;

// ---- vida do jogador (CFCXCountersComponentPlayerSP) ----
uint8_t* g_countersCtor = nullptr;  // RVA 0x6A5E2B
constexpr size_t kCountersCtorVTableSet = 0x15;
void* g_counters = nullptr;
void* g_countersVTable = nullptr;

// ---- veiculo do jogador ----
using GetVehiclePhysicsFn = void*(__fastcall*)(void* entity);
using VehicleHealthDamageFn = void(__fastcall*)(void* component, void* unused, float damage);
using VehicleStimPartsFn = void(__fastcall*)(void* component, void* unused, void* stim);
FCSE::Relocation<GetVehiclePhysicsFn> g_getVehiclePhysics{FCSE::Uplay(0x000649F0)};
FCSE::Relocation<VehicleHealthDamageFn> g_vehicleHealthDamage{FCSE::Uplay(0x00067170)};
FCSE::Relocation<VehicleStimPartsFn> g_vehicleStimParts{FCSE::Uplay(0x00071450)};
VehicleHealthDamageFn o_healthDamage = nullptr;
VehicleStimPartsFn o_stimParts = nullptr;
void* volatile g_vehPhys = nullptr;
void* volatile g_vehRef = nullptr;
void* volatile g_vehEnt = nullptr;
void* g_derivedFor = nullptr;

// ---- teleporte ----
using TeleportFn = void(__cdecl*)(const float* position);
FCSE::Relocation<TeleportFn> g_teleport{FCSE::Uplay(0x00136B60)};
// 26/12/2026: o mapa so conhece o chao; casas e pedras ficam por cima e o jogador aparecia dentro delas. Depois do
// teleporte, quando a fisica do lugar carrega, um raio desce do alto (camadas do chao e do que esta fixo nele, como o
// raio do Third Person, docs first-person-aiming) e o jogador vai para a primeira superficie solida.
namespace Raio {
    struct Hits { const float* data; uint32_t size; uint32_t capacity; };
    struct Filtro { void* vtable; uint32_t layers; uint32_t group; };
    using CastRayFn = void(__fastcall*)(void*, void*, const float*, const float*, Hits*, const Filtro*, void*, uint32_t);
    using FiltroFn = Filtro*(__fastcall*)(Filtro*, void*, uint32_t, uint32_t);
    using FreeFn = void(__cdecl*)(const void*);
    FCSE::Relocation<CastRayFn> g_cast{FCSE::Uplay(0x0048DD30)};
    FCSE::Relocation<FiltroFn> g_filtroNovo{FCSE::Uplay(0x0048EC40)};
    FCSE::Relocation<FreeFn> g_free{FCSE::Uplay(0x00228AD0)};
    FCSE::Relocation<void**> g_sistema{FCSE::Uplay(0x01613D60)};
    Filtro g_filtro{}; bool g_ok = false;
    void Instalar() { g_ok = g_cast && g_filtroNovo && g_free && g_sistema; if (g_ok) g_filtroNovo(&g_filtro, nullptr, 0x33, 0); }
    // altura do primeiro acerto descendo de `de` por `comp` metros; false se nada
    bool Descer(const float de[3], float comp, float* z) {
        void* sis = g_ok ? *g_sistema.get() : nullptr;
        if (!sis) return false;
        const float d[3] = {0, 0, -comp}; Hits h{};
        g_cast(sis, nullptr, de, d, &h, &g_filtro, nullptr, 1 | 4);
        bool achou = h.size > 0; if (achou) *z = h.data[2];
        if (h.data && (h.capacity & 1) == 0) g_free(h.data);
        return achou;
    }
}
DWORD g_ajusteAte = 0, g_ajusteDesde = 0, g_vigiaSupAte = 0; float g_ajuste[3]{}, g_sup = 0; int g_vigiaSupN = 0;

std::atomic<bool> g_deus{false};
// Dano recebido: CFCXCountersComponentPlayer::ApplyDamageModifierFromStim (o mesmo ponto que o Combat
// Overhaul usa; os ganchos se empilham e as multiplicacoes se somam em qualquer ordem).
using ModifierFn = void(__fastcall*)(void* counters, void* unused, const uint8_t* stim, float* damage);
FCSE::Relocation<ModifierFn> g_modifier{FCSE::Uplay(0x006A0920)};
ModifierFn o_modifier = nullptr;
std::atomic<int> g_danoPct{50};
void __fastcall ModifierDetour(void* counters, void* unused, const uint8_t* stim, float* damage) {
    o_modifier(counters, unused, stim, damage);
    if (damage) *damage *= g_danoPct.load() / 100.0f;
}

// ---- dano causado pelo jogador aos inimigos (CFCXCountersComponentAI::DamageHealth) ----
// Escala a vida antes do golpe (H/p) e de volta depois: a morte acontece dentro do jogo exatamente
// quando a vida escalada chegaria a zero, sem reviver ninguem.
using AIDanoFn = void(__fastcall*)(void* counters, void* unused, const uint8_t* stim);
FCSE::Relocation<AIDanoFn> g_aiDano{FCSE::Uplay(0x0069C9C0)};
AIDanoFn o_aiDano = nullptr;
std::atomic<int> g_causadoPct{100};
std::atomic<void*> g_entJog{nullptr};
void __fastcall AIDanoDetour(void* c, void* u, const uint8_t* stim) {
    // Fogo (estimulo 7) fica fora do ajuste: o jogo segura a vida de quem arde ate o fim da animacao, e a escala a zerava no comeco.
    if (stim && *reinterpret_cast<const int*>(stim + 0x48) == 7) { o_aiDano(c, u, stim); return; }
    const int pct = g_causadoPct.load();
    uint8_t* k = c ? *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(c) + 0x44) : nullptr;
    void* jog = g_entJog.load();
    void* inst = stim ? *reinterpret_cast<void* const*>(stim + 0x40) : nullptr;
    // tiro do jogador na cabeca mata sempre, com qualquer arma (pedido do usuario): a vida vai quase a zero antes do
    // golpe e a morte segue pelo caminho do jogo. Se o jogo recusar o golpe (personagem protegido), a vida volta.
    if (k && jog && inst && Dunia::CEntityProxy::EntityOf(inst) == jog && *reinterpret_cast<const int*>(stim + 0x48) == 3 &&
        *reinterpret_cast<const uint32_t*>(stim + 0x44) == 0xAB3FB98Au && (*reinterpret_cast<const uint32_t*>(stim + 0x5C) & 0x40)) {
        float& v = *reinterpret_cast<float*>(k + 0x10); const float v0 = v;
        if (v0 > 0.0f) {
            if (v0 > 0.01f) v = 0.01f;
            o_aiDano(c, u, stim);
            if (v > 0.0f) v = v0;
            static int nc = 0; if (nc < 20) { ++nc; FCSE::Logf("mundo: tiro na cabeca (forca %d): vida %.0f -> %.0f", *reinterpret_cast<const int*>(stim + 0x58), v0, v); }
            return;
        }
    }
    if (pct == 100 || !k || !jog || !inst || Dunia::CEntityProxy::EntityOf(inst) != jog) { o_aiDano(c, u, stim); return; }
    float& h = *reinterpret_cast<float*>(k + 0x10);
    const float antes = h, p = pct / 100.0f;
    if (antes <= 0) { o_aiDano(c, u, stim); return; }
    float& mx = *reinterpret_cast<float*>(k + 0x14);  // maximo do contador (o jogo zera vida acima dele)
    const float mx0 = mx;
    h = antes / p;
    if (h > mx) mx = h;
    o_aiDano(c, u, stim);
    mx = mx0;
    if (h > 0) h = std::fmin(mx0, antes - (antes / p - h) * p);  // so a perda escalada; morto continua morto
    static int nlog = 0;
    if (nlog < 12) { ++nlog; FCSE::Logf("mundo: dano causado %d%%: vida %.1f -> %.1f", pct, antes, h); }
}
// ---- queda na interface (Dunia+0xAD3FEB e +0xAD4095, 18/12: 12:01, 18:26 e num teste parado) ----
// Ao descarregar um pacote da interface (Magma), o jogo destroi os elementos anotados nele; as vezes um deles ja foi
// destruido e a memoria e lixo. Aqui: so segue se o elemento ainda tem uma tabela de funcoes valida; senao, pula.
using DestroiFn = void(__fastcall*)(void* self, void* u, uint32_t a, void* elemento);
FCSE::Relocation<DestroiFn> g_destroiUi{FCSE::Uplay(0x00AD3FB0)};
DestroiFn o_destroiUi = nullptr;
bool UiLegivel(const void* p, bool codigo) {
    MEMORY_BASIC_INFORMATION m{};
    if (!p || !VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const DWORD ex = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return !codigo || (m.Protect & ex) != 0;
}
bool ElementoVivo(uint8_t* e) {
    __try {
        if (!UiLegivel(e, false) || !UiLegivel(e + 0x2C, false)) return false;
        uint8_t* vt = *reinterpret_cast<uint8_t**>(e);
        MEMORY_BASIC_INFORMATION m{};
        if (!UiLegivel(vt, false) || !VirtualQuery(vt, &m, sizeof m) || m.Type != MEM_IMAGE) return false;
        return UiLegivel(*reinterpret_cast<void**>(vt + 0x0C), true) && UiLegivel(*reinterpret_cast<void**>(vt + 0x50), true);
    } __except (1) { return false; }
}
void __fastcall DestroiUi(void* self, void* u, uint32_t a, void* elemento) {
    if (elemento && !ElementoVivo(static_cast<uint8_t*>(elemento))) {
        static int n = 0; if (++n <= 20) FCSE::Logf("mundo: interface: elemento ja destruido (%p), pulado; aqui o jogo cairia", elemento);
        return;
    }
    o_destroiUi(self, u, a, elemento);
}
// ---- queda depois que o jogador morre (Dunia+0x976EC0 lendo 4, 3 vezes) ----
// O jogo chama esta funcao com o objeto vazio (ECX = 0) uns 5 s depois da morte. Aqui ela recebe um objeto zerado no
// lugar. Sem saber quantos argumentos ela tem, o desvio nao mexe na pilha nem nos outros registradores.
FCSE::Relocation<void*> g_vazio{FCSE::Uplay(0x00976EC0)};
void* o_vazio = nullptr; uint32_t g_zerado[64]{}; volatile long g_vazios = 0;
void __cdecl AvisaVazio() {
    memset(g_zerado, 0, sizeof g_zerado);
    const long n = InterlockedIncrement(&g_vazios);
    if (n <= 20) FCSE::Logf("mundo: objeto vazio depois da morte (%ld): aqui o jogo cairia", n);
}
__declspec(naked) void VazioDetour() {
    __asm {
        pushfd
        test ecx, ecx
        jnz segue
        pushad
        call AvisaVazio
        popad
        lea ecx, g_zerado
    segue:
        popfd
        jmp dword ptr [o_vazio]
    }
}
// ---- dificuldade unica: o jogo fica sempre em Hardcore (2); quem regula sao os dois sliders ----
using GetServiceFn = void*(__fastcall*)(void* manager, void* unused, const void* id, int create);
FCSE::Relocation<void**> g_gmm{FCSE::Uplay(0x01644D74)};
FCSE::Relocation<GetServiceFn> g_getService{FCSE::Uplay(0x004DBB80)};
FCSE::Relocation<const void*> g_gpmId{FCSE::Uplay(0x0164C33C)};
FCSE::Relocation<const uint32_t*> g_gpmIdBuilt{FCSE::Uplay(0x0164C328)};
void TravaDificuldade() {
    if (!g_gmm || !g_getService || !g_gpmId || !g_gpmIdBuilt) return;
    void* m = *g_gmm.get();
    if (!m || *g_gpmIdBuilt.get() == 0) return;
    uint8_t* gp = static_cast<uint8_t*>(g_getService(m, nullptr, g_gpmId, 0));
    if (gp && *reinterpret_cast<uint32_t*>(gp + 0x40) != 2) {
        FCSE::Logf("mundo: dificuldade %u -> unica (Hardcore)", *reinterpret_cast<uint32_t*>(gp + 0x40));
        *reinterpret_cast<uint32_t*>(gp + 0x40) = 2;
    }
}
std::atomic<bool> g_semMalaria{false};  // sem opcao no menu: a malaria fica como no jogo original
std::atomic<bool> g_mapaLivre{true};
DWORD g_ultimoLog = 0;
std::atomic<bool> g_tpLigado{false};
std::atomic<bool> g_temPedido{false};
float g_pedido[3]{};
std::atomic<int> g_feitos{0};
std::atomic<bool> g_temJogador{false};
volatile float g_pos[3]{};

bool VeiculoProtegido(void* c) {
    if (!g_deus || c == nullptr || c != g_vehPhys) return false;
    void* ref = *reinterpret_cast<void**>(static_cast<uint8_t*>(c) + 0x08);
    return ref != nullptr && ref == g_vehRef && Dunia::CEntityProxy::EntityOf(ref) == g_vehEnt;
}
void __fastcall HealthDamageDetour(void* c, void* u, float d) { o_healthDamage(c, u, VeiculoProtegido(c) ? 0.0f : d); }
void __fastcall StimPartsDetour(void* c, void* u, void* s) { if (!VeiculoProtegido(c)) o_stimParts(c, u, s); }

void Esquecer() { g_vehPhys = nullptr; g_vehRef = nullptr; g_vehEnt = nullptr; g_derivedFor = nullptr; }

void ProtegerVeiculo(uintptr_t pawn) {
    if (!g_deus || pawn == 0 || !g_getVehiclePhysics || !Dunia::CVehicle::GetCurrentVehicle) {
        if (g_derivedFor) Esquecer();
        return;
    }
    void* veh = Dunia::CVehicle::GetCurrentVehicle(reinterpret_cast<uint8_t*>(pawn));
    void* seat = veh ? *reinterpret_cast<void**>(static_cast<uint8_t*>(veh) + 0x08) : nullptr;
    void* ent = seat ? Dunia::CEntityProxy::EntityOf(seat) : nullptr;
    if (ent != nullptr && ent == g_derivedFor) return;
    Esquecer();
    if (!ent) return;
    if (Dunia::CEntity::Lock) Dunia::CEntity::Lock(ent);
    void* phys = g_getVehiclePhysics.get()(ent);
    if (!phys) return;
    void* ref = *reinterpret_cast<void**>(static_cast<uint8_t*>(phys) + 0x08);
    void* pe = ref ? Dunia::CEntityProxy::EntityOf(ref) : nullptr;
    if (!pe) return;
    g_vehRef = ref; g_vehEnt = pe; g_vehPhys = phys; g_derivedFor = ent;
}

void PisoDeVida(void* local) {
    if (!g_deus || !local || !g_counters || *reinterpret_cast<void**>(g_counters) != g_countersVTable) return;
    auto* c = static_cast<uint8_t*>(g_counters);
    // falha forcada, resgate por amigo, invulneravel apos reviver: o jogo cuida desses
    if (c[0x88] != 0 || *reinterpret_cast<int32_t*>(c + 0xE8) != 0 || c[0x140] != 0) return;
    auto* counter = Dunia::Field<uint8_t*>(c, Dunia::CFCXCountersComponent::kHealth);
    if (!counter) return;
    if (Dunia::Field<float>(counter, Dunia::CCounter::kCurrentValue) >= *reinterpret_cast<float*>(c + 0x6C)) return;
    auto** vt = *reinterpret_cast<void***>(counter);
    reinterpret_cast<void(__fastcall*)(void*)>(vt[0x20 / sizeof(void*)])(counter);
}

// Malaria: o relogio +0xF4 (segundos desde o ultimo ataque) sobe a cada atualizacao e o ataque vem
// quando passa do intervalo (+0x104 antes do primeiro, +0x10C depois). Zerado aqui, o ataque nunca
// chega. Nao mexe nos comprimidos (+0xF0), que vao para o save.
bool Plausivel(float v) { return v == v && v >= 0.0f && v < 1.0e6f; }
void SemMalaria(void* local) {
    if (!local || !g_counters || *reinterpret_cast<void**>(g_counters) != g_countersVTable) return;
    auto* c = static_cast<uint8_t*>(g_counters);
    float* relogio = reinterpret_cast<float*>(c + 0xF4);
    const DWORD agora = GetTickCount();
    if (agora - g_ultimoLog > 60000) {
        g_ultimoLog = agora;
        FCSE::Logf("mundo: malaria relogio %.1f intervalo %.1f/%.1f comprimidos %d", *relogio,
                   *reinterpret_cast<float*>(c + 0x104), *reinterpret_cast<float*>(c + 0x10C),
                   *reinterpret_cast<int32_t*>(c + 0xF0));
    }
    if (g_semMalaria && Plausivel(*relogio)) *relogio = 0.0f;
    // remedio: 4 = frasco cheio sem fim (o jogo nao desconta quando esta em 4)
    int32_t* pilulas = reinterpret_cast<int32_t*>(c + 0xF0);
    if (g_semMalaria && *pilulas >= 0 && *pilulas < 4) *pilulas = 4;
}

void CountersVistos(FCSE_MidHookContext* ctx) {
    g_counters = reinterpret_cast<void*>(ctx->esi);
    g_countersVTable = *reinterpret_cast<void**>(ctx->esi);
}

void VidaTick();
void PilulasTick();
// 25/12/2026, escolha do usuario: Sol, Clima e Chuva do Sky Overhaul travados em Overhaul (as opcoes estao
// escondidas na DLL dele; aqui o valor e imposto em toda sessao, mesmo que o fcse.ini diga outra coisa).
void TravarCeu() {
    static int tentativas = 0;
    if (tentativas < 0 || ++tentativas % 60 != 0) return;   // uma vez por segundo ate dar certo
    const FCSE_PluginAPI* api = FCSE::ApiPointer();
    if (!api->SetSetting) { tentativas = -1; return; }
    const bool a = api->SetSetting("SkyOverhaul", "Sun", "Overhaul");
    const bool b = api->SetSetting("SkyOverhaul", "Weather", "Overhaul");
    const bool c = api->SetSetting("SkyOverhaul", "Rain", "Overhaul");
    if ((a && b && c) || tentativas > 600) {
        FCSE::Logf("mundo: ceu travado (Sol %d, Clima %d, Chuva %d)", a, b, c);
        tentativas = -1;
    }
}

void Tick(FCSE_MidHookContext* ctx) {
    TravarCeu();
    void* local = Dunia::CTerminal::Local();
    if (g_profile && *g_profile && g_deus)
        *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(*g_profile) + 0x94) = 1;
    PisoDeVida(local);
    ProtegerVeiculo(ctx->ecx);

    void* ent = local ? Dunia::CTerminal::PlayerEntity(local) : nullptr;
    if (ent) {
        const auto& p = Dunia::CEntity::Place(ent);
        g_pos[0] = p.x; g_pos[1] = p.y; g_pos[2] = p.z;
    }
    g_temJogador = ent != nullptr;
    g_entJog = ent;
    TravaDificuldade();

}

// Fim do quadro (CCryEngine::Update, como o GameThread do DevTools): o teleporte do jogo tem de ser
// chamado aqui, nao no meio da atualizacao do jogador. Os comandos Lua dos civis tambem.
Dunia::CCryEngine::UpdateFn o_update = nullptr;
bool g_noFimDoQuadro = false;
bool g_vigiaLigada = false; DWORD g_vigiaDesde = 0;
// ---- vigia de escrita (registradores de depuracao): quem escreve nos campos do contador ----
struct Escrita { uint32_t eip; uint32_t pilha[6]; int vezes; int alvo; };
Escrita g_esc[24]; volatile LONG g_nEsc = 0; uintptr_t g_duniaIni = 0, g_duniaFim = 0;
uintptr_t g_vigiaEnd[3]{};
LONG CALLBACK Vigia(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = e->ContextRecord; DWORD d6 = c->Dr6;
    if (!(d6 & 7)) return EXCEPTION_CONTINUE_SEARCH;
    int alvo = (d6 & 1) ? 0 : (d6 & 2) ? 1 : 2;
    uint32_t eip = c->Eip;
    LONG n = g_nEsc; int i = 0;
    for (; i < n; i++) if (g_esc[i].eip == eip && g_esc[i].alvo == alvo) { g_esc[i].vezes++; break; }
    if (i == n && n < 24) {
        Escrita& w = g_esc[n]; w.eip = eip; w.vezes = 1; w.alvo = alvo; int k = 0;
        const uint32_t* sp = reinterpret_cast<const uint32_t*>(c->Esp);
        for (int j = 0; j < 256 && k < 6; j++) { uint32_t v = sp[j]; if (v >= g_duniaIni && v < g_duniaFim) w.pilha[k++] = v; }
        for (; k < 6; k++) w.pilha[k] = 0;
        InterlockedIncrement(&g_nEsc);
    }
    c->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}
struct ArmarArgs { DWORD dono; bool ligar; };
DWORD WINAPI ArmarThreads(LPVOID p) {
    ArmarArgs a = *static_cast<ArmarArgs*>(p);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 te{sizeof te};
    const DWORD pid = GetCurrentProcessId(), eu = GetCurrentThreadId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == eu) continue;
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!t) continue;
        if (SuspendThread(t) != (DWORD)-1) {
            CONTEXT c{}; c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(t, &c)) {
                if (a.ligar) {
                    c.Dr0 = g_vigiaEnd[0]; c.Dr1 = g_vigiaEnd[1]; c.Dr2 = g_vigiaEnd[2];
                    // L0,L1,L2 ligados; escrita (01); 4 bytes (11)
                    c.Dr7 = 0x1 | 0x4 | 0x10 | (0xD << 16) | (0xD << 20) | (0xD << 24);
                } else { c.Dr0 = c.Dr1 = c.Dr2 = 0; c.Dr7 = 0; }
                c.Dr6 = 0; SetThreadContext(t, &c);
            }
            ResumeThread(t);
        }
        CloseHandle(t);
    }
    CloseHandle(snap);
    return 0;
}
void ArmarVigia(bool ligar) {
    ArmarArgs a{GetCurrentThreadId(), ligar};
    HANDLE h = CreateThread(nullptr, 0, ArmarThreads, &a, 0, nullptr);
    if (h) { WaitForSingleObject(h, 3000); CloseHandle(h); }
}
void RelatarVigia() {
    static const char* nomes[] = {"+B0", "+A4", "+C8"};
    for (LONG i = 0; i < g_nEsc; i++) {
        Escrita& w = g_esc[i];
        char lin[300]; int n = snprintf(lin, sizeof lin, "vigia %s: escrito por Dunia+%X (%d vezes); pilha:", nomes[w.alvo],
            (w.eip >= g_duniaIni && w.eip < g_duniaFim) ? (unsigned)(w.eip - g_duniaIni) : (unsigned)w.eip, w.vezes);
        for (int k = 0; k < 6 && w.pilha[k]; k++) n += snprintf(lin + n, sizeof lin - n, " +%X", (unsigned)(w.pilha[k] - g_duniaIni));
        FCSE::Logf("%s", lin);
    }
}
bool Legivel(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mi;
    if (!p || !VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT) return false;
    if (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    if (!(mi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))) return false;
    return (const uint8_t*)p + n <= (const uint8_t*)mi.BaseAddress + mi.RegionSize;
}
struct Regiao { const uint8_t* base; size_t n; char nome[24]; };
std::vector<Regiao> g_reg; std::vector<std::vector<float>> g_base;
float g_antes[3]{};
void MontarRegioes(void* local, void* ent) {
    g_reg.clear();
    auto add = [](const void* p, size_t n, const char* nome) {
        for (auto& r : g_reg) if (r.base == p) return;
        if (Legivel(p, n)) { Regiao r{(const uint8_t*)p, n, {}}; strncpy(r.nome, nome, 23); g_reg.push_back(r); }
    };
    add(ent, 0x2000, "ent"); add(local, 0x2000, "term"); add(g_counters, 0x400, "cont");
    const size_t raiz = g_reg.size();
    for (size_t i = 0; i < raiz; i++) {
        Regiao r = g_reg[i];
        for (size_t o = 0; o + 4 <= (r.n < 0x800 ? r.n : 0x800); o += 4) {
            void* q; memcpy(&q, r.base + o, 4);
            if ((uintptr_t)q < 0x10000 || ((uintptr_t)q & 3)) continue;
            char nm[24]; snprintf(nm, sizeof nm, "%s+%zX", r.nome, o);
            add(q, 0x600, nm);
            if (g_reg.size() > 400) return;
        }
    }
}
void BuscarPosicaoAntiga(const char* quando) {
    int achou = 0;
    for (auto& r : g_reg) {
        if (!Legivel(r.base, r.n)) continue;
        for (size_t o = 0; o + 12 <= r.n; o += 4) {
            float v[3]; memcpy(v, r.base + o, 12);
            if (fabsf(v[0] - g_antes[0]) < 0.6f && fabsf(v[1] - g_antes[1]) < 0.6f) {
                FCSE::Logf("busca %s: posicao antiga em %s+%zX = %.1f %.1f %.1f", quando, r.nome, o, v[0], v[1], v[2]);
                if (++achou > 30) return;
            }
        }
    }
    if (!achou) FCSE::Logf("busca %s: posicao antiga nao achada em %zu regioes", quando, g_reg.size());
}
void GuardarBase() {
    g_base.clear();
    for (auto& r : g_reg) { std::vector<float> b(r.n / 4, NAN); if (Legivel(r.base, r.n)) memcpy(b.data(), r.base, (r.n / 4) * 4); g_base.push_back(b); }
}
std::vector<std::vector<std::vector<float>>> g_amostras; std::vector<float> g_tempos;
void Amostrar(float t) {
    std::vector<std::vector<float>> a;
    for (auto& r : g_reg) { std::vector<float> b(r.n / 4, NAN); if (Legivel(r.base, r.n)) memcpy(b.data(), r.base, (r.n / 4) * 4); a.push_back(b); }
    g_amostras.push_back(a); g_tempos.push_back(t);
}
void Analisar() {
    int achou = 0; const size_t m = g_tempos.size();
    for (size_t i = 0; i < g_reg.size(); i++) for (size_t k = 0; k < g_reg[i].n / 4; k++) {
        float sl = 0; bool ok = true;
        for (size_t j = 1; j + 1 < m && ok; j++) {  // ate a penultima (antes do desmaio)
            float d = g_amostras[j][i][k] - g_amostras[j - 1][i][k], dt = g_tempos[j] - g_tempos[j - 1];
            if (!(d == d)) { ok = false; break; }
            float r = d / dt;
            if (j == 1) sl = r;
            if (fabsf(fabsf(r) - 1.0f) > 0.2f || r * sl < 0) ok = false;
        }
        if (!ok) continue;
        char lin[300]; int n = snprintf(lin, sizeof lin, "candidato %s+%zX [%p]:", g_reg[i].nome, k * 4, (void*)(g_reg[i].base + k * 4));
        for (size_t j = 0; j < m; j++) n += snprintf(lin + n, sizeof lin - n, " %.2f", g_amostras[j][i][k]);
        FCSE::Logf("%s", lin);
        if (++achou > 60) return;
    }
    FCSE::Logf("analise: %d candidatos em %zu regioes", achou, g_reg.size());
}
void BuscarCarimbo(float rel1, float rel2) {
    // campos com o valor de um dos relogios no momento da saida (carimbo de tempo), constantes depois
    int achou = 0; const size_t m = g_tempos.size(); if (m < 4) return;
    for (size_t i = 0; i < g_reg.size(); i++) for (size_t k = 0; k < g_reg[i].n / 4; k++) {
        float a = g_amostras[1][i][k], b = g_amostras[m - 2][i][k];
        if (!(a == a) || a != b) continue;
        if (fabsf(a - rel1) < 4.0f || fabsf(a - rel2) < 4.0f) {
            FCSE::Logf("carimbo %s+%zX = %.2f (relogios %.2f / %.2f), antes %.2f", g_reg[i].nome, k * 4, a, rel1, rel2, g_amostras[0][i][k]);
            if (++achou > 40) return;
        }
    }
    FCSE::Logf("carimbos: %d", achou);
}
void BuscarCronometro(float passou) {
    int achou = 0;
    for (size_t i = 0; i < g_reg.size() && i < g_base.size(); i++) {
        auto& r = g_reg[i];
        if (!Legivel(r.base, r.n)) continue;
        for (size_t k = 0; k < r.n / 4; k++) {
            float v; memcpy(&v, r.base + k * 4, 4); float b = g_base[i][k];
            if (!(b == b) || !(v == v)) continue;
            float d = v - b;
            if ((fabsf(d - passou) < 0.6f || fabsf(d + passou) < 0.6f) && fabsf(b) < 40.0f) {
                FCSE::Logf("busca cronometro t=%.1f: %s+%zX %.2f -> %.2f", passou, r.nome, k * 4, b, v);
                if (++achou > 40) return;
            }
        }
    }
}
int g_feitosVistos = 0;
bool Rodar(const std::string& code);
// Bolha de malaria (inicio da historia, A1SM01): fora da regiao por 10 s o jogador desmaia e volta.
// Com "Sem ataques de malaria" ligada, desliga a bolha apos cada carregamento e cada teleporte.
// ---- estacoes de onibus novas (estacoes.txt: n, id de um banco da estacao, placa x y z, saida x y z) ----
// 29/12/2026 (relato da Nexus: "it automatically teleports me"): como nas estacoes originais, a placa mostra a mao
// (gatilho usavel da camada Lab/v06/onibus_uso) e o jogador so viaja quando USA a placa, a menos de 3 m dela.
// O id do banco (ou da placa) diz se a estacao existe no mundo carregado.
struct Estacao { int n; std::string ref; float px, py, pz, sx, sy, sz; };
std::vector<Estacao> g_est;
int g_estAqui = -1; DWORD g_estDesde = 0; bool g_estBloq = false;
std::string LerGlobal(const char* nome);
// A acao "use" do jogador (a tecla que ele escolheu): o terminal de entrada entrega cada acao ao seu destino, cujo
// primeiro metodo virtual a recebe (o mesmo caminho que o DevTools grava). So Steam/Ubisoft, como o teleporte.
struct AcaoJogo { uint32_t sinal; float valores[3]; uint32_t n; };
using PassoEntradaFn = void(__fastcall*)(void*, void*, void*, void*);
using ExecAcaoFn = void(__fastcall*)(void*, void*, const AcaoJogo*, bool);
FCSE::Relocation<PassoEntradaFn> g_passoEntrada{FCSE::Uplay(0x004F1440)};
PassoEntradaFn o_passoEntrada = nullptr; ExecAcaoFn o_execAcao = nullptr; bool g_execTentado = false;
std::atomic<DWORD> g_usoEm{0};
constexpr uint32_t kSinalUsar = FCSE::Crc32("use");
void __fastcall ExecAcaoDetour(void* destino, void* x, const AcaoJogo* a, bool mesmoModo) {
    if (a && a->sinal == kSinalUsar) g_usoEm = GetTickCount();
    o_execAcao(destino, x, a, mesmoModo);
}
void __fastcall PassoEntradaDetour(void* terminal, void* x, void* contexto, void* entradas) {
    o_passoEntrada(terminal, x, contexto, entradas);
    if (g_execTentado) return;
    g_execTentado = true;
    void* destino = Dunia::Field<void*>(terminal, 0x0C);
    if (!destino || !FCSE::ApiPointer()->Hook(Dunia::Slot<void*>(destino, 0), (void*)&ExecAcaoDetour, (void**)&o_execAcao))
        FCSE::Logf("mundo: acao de usar nao encontrada, placas de onibus sem uso");
    else FCSE::Logf("mundo: acao de usar ligada (placas de onibus)");
}
void OnibusTick(void* ent, DWORD agora) {
    if (g_est.empty() || !ent || !g_teleport) return;
    int perto = -1;
    for (size_t i = 0; i < g_est.size(); ++i)
        if (std::hypot(g_est[i].px - g_pos[0], g_est[i].py - g_pos[1]) < 3.0f && std::fabs(g_est[i].pz - g_pos[2]) < 4.0f) perto = (int)i;
    if (perto < 0) { g_estAqui = -1; g_estBloq = false; return; }
    if (g_estBloq) return;
    if (perto != g_estAqui) {
        g_estAqui = perto; g_estDesde = agora;
        Rodar("EW8Bus=IsEntityLoaded(\"" + g_est[perto].ref + "\")");
        FCSE::Logf("mundo: perto da estacao %d (z jogador %.1f, placa %.1f)", g_est[perto].n, g_pos[2], g_est[perto].pz);
        return;
    }
    // so com a placa usada depois de chegar perto (e o IsEntityLoaded ja respondido: 300 ms)
    const DWORD uso = g_usoEm;
    if (agora - g_estDesde < 300 || !uso || (int)(uso - g_estDesde) < 0 || agora - uso > 1500) return;
    g_estBloq = true;
    if (LerGlobal("EW8Bus") != "1") { FCSE::Logf("mundo: estacao %d sem banco carregado (%s)", g_est[perto].n, LerGlobal("EW8Bus").c_str()); return; }
    // cada mapa tem o seu circuito (n / 100: 0 Leboa-Sako, 1 Bowa-Seko); saidas sem placa (z -9999) sao as estacoes
    // originais do jogo, so destino. Cada uso leva a proxima do circuito, em rodizio.
    static int rodizio[4]{};
    const int grupo = g_est[perto].n / 100;
    std::vector<int> cand;
    for (size_t i = 0; i < g_est.size(); ++i) if ((int)i != perto && g_est[i].n / 100 == grupo) cand.push_back((int)i);
    if (cand.empty()) return;
    int k = 0;
    for (size_t i = 0; i < cand.size(); ++i) if (cand[i] > perto) { k = (int)i; break; }
    if (grupo == 1) k = rodizio[1]++ % (int)cand.size();
    const Estacao& d = g_est[cand[k]];
    float alvo[3] = {d.sx, d.sy, d.sz};
    g_teleport.get()(alvo);
    FCSE::Logf("mundo: onibus da estacao %d para a %d", g_est[perto].n, d.n);
}
bool LerEstacoes() {
    char caminho[MAX_PATH]; HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LerEstacoes, &h);
    GetModuleFileNameA(h, caminho, MAX_PATH);
    std::string d(caminho); d = d.substr(0, d.find_last_of("\\/") + 1) + "estacoes.txt";
    FILE* f = fopen(d.c_str(), "r");
    if (!f) return false;
    Estacao e; char id[32];
    while (fscanf(f, "%d %31s %f %f %f %f %f %f", &e.n, id, &e.px, &e.py, &e.pz, &e.sx, &e.sy, &e.sz) == 8) { e.ref = id; g_est.push_back(e); }
    fclose(f);
    return !g_est.empty();
}

// ---- aviao do taxi: o C-130 do jogo original passa por cima do taxi na fala "the last one out"
// (evento 20 do openingsequence.taxiride, 15,5 s depois do inicio; o jogo so tinha a fala) ----
bool Rodar(const std::string& code);
std::string LerGlobal(const char* nome);
constexpr uint64_t kTaxi = 2057069263597884700ULL;
int g_av = 0;  // 0 esperando o taxi andar, 1 contando, 2 voando, 3 feito
DWORD g_avT0 = 0, g_avVoo = 0;
float g_tx0[3]{}, g_dir[2]{0, 1}, g_avP0[3]{};
bool g_tx0ok = false;
uint64_t g_avId = 0, g_avPre = 0;  // g_avPre: copia enterrada sob o taxi so para o modelo ja estar carregado
DWORD g_avSemTaxi = 0;
void RemoverEntidade(uint64_t& id) {
    if (!id) return;
    if (void* sys = Dunia::CEntitySystem::Instance()) Dunia::CEntitySystem::RemoveGenericEntity(sys, nullptr, (uint32_t)id, (uint32_t)(id >> 32));
    id = 0;
}
constexpr float kAvVel = 50.0f, kAvSobe = 3.0f;  // m/s
bool PosEntidade(uint64_t id, float* o) {
    void* pr = Dunia::CEntitySystem::ProxyOf(id);
    if (!pr) return false;
    uint8_t* e = Dunia::CEntityProxy::EntityOf(pr);
    if (e) { const auto& p = Dunia::CEntity::Place(e); o[0] = p.x; o[1] = p.y; o[2] = p.z; }
    Dunia::CEntityProxy::DecRef(pr);
    return e != nullptr;
}
// Som do aviao: os dois sons do voo do C-130 (reforcados, aprovados pelo usuario em 18/12), sem posicao (tipo 12),
// como ele ouviu. Um banco so toca se alguem o segura carregado (PlaySound nao carrega e falha calado): Hold quando o
// taxi anda, play 12 s depois. Mesma receita do trovao do Sky Overhaul.
constexpr uint32_t kAvSons[2] = {0x004e1e73, 0x004e1e72};
Dunia::CSoundResource::Reference g_avBanco[2]{};
int g_avSom = 0;  // 0 nada, 1 tocar, 2 feito
DWORD g_avSomT = 0;
bool g_avTocou[2]{};
void SegurarSomAviao() {
    if (!Dunia::CSoundResource::GetFromSoundId || !Dunia::GetSoundSystem) { FCSE::Logf("mundo: sem sistema de som"); return; }
    for (int i = 0; i < 2; ++i) if (!g_avBanco[i].resource) {
        Dunia::CSoundResource::Hold(g_avBanco[i], kAvSons[i]);
        FCSE::Logf("mundo: aviao banco %08x %s", kAvSons[i], g_avBanco[i].resource ? "pedido" : "nao achado");
    }
}
void SomAviaoTick(DWORD agora) {
    if (g_avSom != 1) return;
    void* sis = Dunia::GetSoundSystem ? Dunia::GetSoundSystem.get()() : nullptr;
    if (!sis) { g_avSom = 2; return; }
    auto tocar = reinterpret_cast<Dunia::CSoundSystem::PlaySoundFn>((*static_cast<void***>(sis))[Dunia::CSoundSystem::kPlaySoundSlot]);
    for (int i = 0; i < 2; ++i) if (!g_avTocou[i] && g_avBanco[i].resource) {
        const uint32_t h = tocar(sis, nullptr, kAvSons[i], 12, nullptr, 0.0f);
        if (h != Dunia::kNoSound) { g_avTocou[i] = true; FCSE::Logf("mundo: aviao som %08x tocando, %08x", kAvSons[i], h); }
    }
    if (g_avTocou[0] && g_avTocou[1]) g_avSom = 2;
    else if (agora - g_avSomT > 4000) { g_avSom = 2; FCSE::Logf("mundo: aviao som recusado %d %d", g_avTocou[0], g_avTocou[1]); }
}
void AviaoTick() {
    const DWORD agora = GetTickCount();
    SomAviaoTick(agora);
    if (g_av == 3) {
        // jogo novo na mesma sessao: o taxi some depois da corrida; voltando, a cena pode tocar de novo
        float q[3];
        if (PosEntidade(kTaxi, q)) { g_avSemTaxi = 0; return; }
        if (!g_avSemTaxi) g_avSemTaxi = agora;
        else if (agora - g_avSemTaxi > 10000) {
            g_av = 0; g_tx0ok = false; g_avSom = 0; g_avTocou[0] = g_avTocou[1] = false; g_avSemTaxi = 0;
            g_dir[0] = 0; g_dir[1] = 1; FCSE::Logf("mundo: aviao pronto para outro jogo novo");
        }
        return;
    }
    if (g_av < 2) {
        float t[3];
        static const bool teste = GetFileAttributesA("aviao_teste.txt") != INVALID_FILE_ATTRIBUTES;  // teste: o jogador faz o papel do taxi
        if (teste) { if (!g_temJogador) return; t[0] = g_pos[0]; t[1] = g_pos[1]; t[2] = g_pos[2]; }
        else if (!PosEntidade(kTaxi, t)) return;
        if (!g_tx0ok) { std::memcpy(g_tx0, t, sizeof t); g_tx0ok = true; return; }
        const float dx = t[0] - g_tx0[0], dy = t[1] - g_tx0[1], d = std::sqrt(dx * dx + dy * dy);
        if (g_av == 0) { if (d > 3.0f) { g_av = 1; g_avT0 = agora; SegurarSomAviao(); FCSE::Logf("mundo: taxi andando, aviao em 12 s");
                char pre[512];   // o modelo do C-130 comeca a carregar ja, 40 m debaixo do chao
                std::snprintf(pre, sizeof pre, "AviaoPre=tostring(SpawnEntityFromArchetype(\"gadgets.ExpandedWorld.C130\", %.2f, %.2f, %.2f, 0, 0, 0)) ", t[0], t[1], t[2] - 40.0f);
                const bool ok = Rodar(pre);
                g_avPre = std::strtoull(LerGlobal("AviaoPre").c_str(), nullptr, 10);
                FCSE::Logf("mundo: aviao carregando %d %llu", ok, (unsigned long long)g_avPre); } return; }
        if (d > 20.0f) { g_dir[0] = dx / d; g_dir[1] = dy / d; std::memcpy(g_tx0, t, sizeof t); }
        if (agora - g_avT0 < 12000) return;
        // nasce 160 m atras do taxi, 25 m de lado, 50 m acima; passa por cima em ~2 s e sobe indo embora
        g_avP0[0] = t[0] - g_dir[0] * 160.0f + g_dir[1] * 25.0f;
        g_avP0[1] = t[1] - g_dir[1] * 160.0f - g_dir[0] * 25.0f;
        g_avP0[2] = t[2] + 38.0f;
        const float yaw = std::atan2(-g_dir[0], g_dir[1]) * 57.29578f + 180.0f;  // o nariz do modelo aponta para -Y
        char code[1024];
        std::snprintf(code, sizeof code,
            "AvCB=AvCB or {} function AvCB:S(r) end "
            "AviaoTaxi=tostring(SpawnEntityFromArchetype(\"gadgets.ExpandedWorld.C130\", %.2f, %.2f, %.2f, 0, 0, %.1f)) ",
            g_avP0[0], g_avP0[1], g_avP0[2], yaw);
        const bool okSpawn = Rodar(code);
        g_avSom = 1; g_avSomT = agora;
        FCSE::Logf("mundo: aviao lua %d", okSpawn);
        const std::string id = LerGlobal("AviaoTaxi");
        g_avId = std::strtoull(id.c_str(), nullptr, 10);
        FCSE::Logf("mundo: aviao do taxi %s em %.0f %.0f %.0f", id.c_str(), g_avP0[0], g_avP0[1], g_avP0[2]);
        RemoverEntidade(g_avPre);   // o de verdade ja nasceu com o modelo carregado
        if (!g_avId) { g_av = 3; return; }
        g_av = 2; g_avVoo = agora;
        return;
    }
    const float s = (agora - g_avVoo) / 1000.0f;
    void* pr = Dunia::CEntitySystem::ProxyOf(g_avId);
    uint8_t* e = pr ? Dunia::CEntityProxy::EntityOf(pr) : nullptr;
    if (e && Dunia::CEntity::SetPos) {
        const float ax = g_avP0[0] + g_dir[0] * kAvVel * s - g_pos[0], ay = g_avP0[1] + g_dir[1] * kAvVel * s - g_pos[1];
        if (s > 75.0f || (s > 20.0f && ax * ax + ay * ay > 3200.0f * 3200.0f)) {  // so some longe, quase no horizonte
            Dunia::CEntityProxy::DecRef(pr);
            if (void* sys = Dunia::CEntitySystem::Instance()) Dunia::CEntitySystem::RemoveGenericEntity(sys, nullptr, (uint32_t)g_avId, (uint32_t)(g_avId >> 32));
            g_av = 3; FCSE::Logf("mundo: aviao do taxi foi embora"); return;
        }
        Dunia::CEntity::SetPos(e, nullptr, g_avP0[0] + g_dir[0] * kAvVel * s, g_avP0[1] + g_dir[1] * kAvVel * s, g_avP0[2] + kAvSobe * s);
    } else if (s > 2.0f) g_av = 3;
    if (pr) Dunia::CEntityProxy::DecRef(pr);
}
// Canais de animacao: CAnimationComponent::SetEnum (o mesmo endereco do Map Overhaul do SDK). O canal 46 e a
// zona de regras de combate (ROEZone): em Discretionary (1), a de Pala e Mosate, os bracos levam a arma baixa
// (wsafeidle/wsafewalk) ate o jogador mirar ou atirar (canal 82, WeaponReadyMode). Com o K ligado, o canal chega
// como Discretionary so para a animacao do jogador; a IA nao le esse canal, entao os inimigos nao mudam.
using SetEnumFn = void(__fastcall*)(uint8_t* anim, void* u, uint32_t index, int32_t value);
using GetComponentFn = uint8_t*(__fastcall*)(uint8_t* entity, void* u, const uint32_t* classId);
using LockEntFn = void(__fastcall*)(uint8_t* entity, void* u);
FCSE::Relocation<SetEnumFn> g_setEnum{FCSE::Uplay(0x0051F4A0)};
FCSE::Relocation<GetComponentFn> g_getComponent{FCSE::Uplay(0x004E2CC0)};
FCSE::Relocation<LockEntFn> g_lockEnt{FCSE::Uplay(0x004DD4F0)};
SetEnumFn o_setEnum = nullptr;
uint8_t* g_animJog = nullptr;
constexpr uint32_t kROEZone = 46; constexpr int32_t kDiscretionary = 7, kFreeFire = 0;  // 7: valor proprio (Lab/v06/armabaixa.py)
bool g_baixa = false;
void __fastcall SetEnumDetour(uint8_t* anim, void* u, uint32_t index, int32_t value) {
    if (g_baixa && index == kROEZone && anim && anim == g_animJog) value = kDiscretionary;
    o_setEnum(anim, u, index, value);
}
// ---- tecla K: arma abaixada (o modo seguro do jogo, o mesmo do tutorial: arma baixa, nao atira) ----
// K liga e desliga; apertar para atirar (botao esquerdo) tira a arma desse estado.
bool g_kAntes = false, g_tiroAntes = false; void* g_baixaEnt = nullptr;
bool JanelaDoJogo() {
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}
void ArmaBaixa(bool ligar) {
    g_baixa = ligar;
    if (g_animJog && o_setEnum) o_setEnum(g_animJog, nullptr, kROEZone, ligar ? kDiscretionary : kFreeFire);
    FCSE::Logf("mundo: arma %s", ligar ? "abaixada (K)" : "levantada");
}
void ArmaBaixaTick() {
    void* local = Dunia::CTerminal::Local();
    void* ent = local ? Dunia::CTerminal::PlayerEntity(local) : nullptr;
    if (ent != g_baixaEnt) {  // jogo carregado: o estado volta ao normal
        g_baixaEnt = ent; g_baixa = false; g_animJog = nullptr;
        if (ent && g_getComponent && g_lockEnt) {
            const uint32_t id = FCSE::Crc32("CAnimationComponent");
            g_lockEnt((uint8_t*)ent, nullptr); g_animJog = g_getComponent((uint8_t*)ent, nullptr, &id);
        }
    }
    if (!ent) return;
    const bool foco = JanelaDoJogo();
    const bool k = foco && (GetAsyncKeyState('K') & 0x8000), tiro = foco && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    if (k && !g_kAntes) { FCSE::Logf("mundo: tecla K"); ArmaBaixa(!g_baixa); }
    else if (g_baixa && tiro && !g_tiroAntes) { FCSE::Logf("mundo: botao de tiro"); ArmaBaixa(false); }
    g_kAntes = k; g_tiroAntes = tiro;
}
void FimDoQuadro() {
    ArmaBaixaTick();
    AviaoTick();
    void* local = Dunia::CTerminal::Local();
    void* ent = local ? Dunia::CTerminal::PlayerEntity(local) : nullptr;
    const DWORD agora = GetTickCount();
    if (g_temPedido.exchange(false) && ent && g_teleport) {
        float alvo[3] = {g_pedido[0], g_pedido[1], g_pedido[2]};
        g_antes[0] = g_pos[0]; g_antes[1] = g_pos[1]; g_antes[2] = g_pos[2];
        static bool vigiaPronta = false;
        if (!vigiaPronta) {
            HMODULE dm = GetModuleHandleA("Dunia.dll"); MODULEINFO mi{};
            if (dm && GetModuleInformation(GetCurrentProcess(), dm, &mi, sizeof mi)) { g_duniaIni = (uintptr_t)dm; g_duniaFim = g_duniaIni + mi.SizeOfImage; }
            AddVectoredExceptionHandler(1, Vigia); vigiaPronta = true;
        }
        if (false && g_counters && !g_vigiaLigada) {
            uint8_t* cc = static_cast<uint8_t*>(g_counters);
            g_vigiaEnd[0] = (uintptr_t)(cc + 0xB0); g_vigiaEnd[1] = (uintptr_t)(cc + 0xA4); g_vigiaEnd[2] = (uintptr_t)(cc + 0xC8);
            g_nEsc = 0; ArmarVigia(true); g_vigiaLigada = true; g_vigiaDesde = GetTickCount();
            FCSE::Logf("vigia ligada");
        }
        g_teleport.get()(alvo);
        g_feitos++;
        FCSE::Logf("mundo: teleporte para %.0f %.0f %.0f", alvo[0], alvo[1], alvo[2]);
        g_ajuste[0] = alvo[0]; g_ajuste[1] = alvo[1]; g_ajuste[2] = alvo[2]; g_ajusteDesde = agora; g_ajusteAte = agora + 8000;
    } else if (g_ajusteAte && ent && g_teleport) {
        // a fisica do lugar novo leva alguns quadros para carregar: tenta de 0,4 s a 8 s depois do teleporte
        float z = 0; const float de[3] = {g_ajuste[0], g_ajuste[1], 600.0f};   // do alto: a aba do mapa pode ser do outro distrito
        if (agora - g_ajusteDesde > 400 && Raio::Descer(de, 700.0f, &z)) {
            g_ajusteAte = 0;
            float alvo[3] = {g_ajuste[0], g_ajuste[1], z + 0.3f};
            if (std::fabs(alvo[2] - g_pos[2]) > 0.4f) { g_teleport.get()(alvo); FCSE::Logf("mundo: teleporte ajustado para a superficie em z %.1f (mapa %.1f)", alvo[2], g_ajuste[2]); }
            else FCSE::Logf("mundo: teleporte ja na superficie (z %.1f)", z);
            g_sup = alvo[2]; g_vigiaSupAte = agora + 8000; g_vigiaSupN = 0;   // longe, o chao pode terminar de carregar depois: vigia a queda
        } else if ((long)(agora - g_ajusteAte) > 0) { g_ajusteAte = 0; FCSE::Logf("mundo: teleporte sem superficie achada pelo raio"); }
    } else if (g_vigiaSupAte && ent && g_teleport) {
        if ((long)(agora - g_vigiaSupAte) > 0) g_vigiaSupAte = 0;
        else if (g_vigiaSupN < 30) {
            // atravessou o chao (que terminou de carregar depois) = ha superficie solida ACIMA dele, no lugar onde esta;
            // escorregar de uma pedra nao conta (o raio acha o chao embaixo dele)
            static DWORD ult = 0; float z = 0; const float de[3] = {g_pos[0], g_pos[1], 600.0f};
            if (agora - ult > 1000) {
                ult = agora;
                if (Raio::Descer(de, 700.0f, &z) && z > g_pos[2] + 2.0f) {
                    float alvo[3] = {g_pos[0], g_pos[1], z + 0.3f}; g_teleport.get()(alvo); g_vigiaSupN++; g_vigiaSupAte = agora + 4000;
                    FCSE::Logf("mundo: jogador atravessou o chao (z %.1f), de volta a superficie z %.1f", g_pos[2], alvo[2]);
                }
            }
        }
    }
    OnibusTick(ent, agora);
    // A bolha de malaria e os desmaios forcados pelo roteiro ficam com o jogo: a fuga de Pala (A1SM01) so
    // termina com o desmaio de quem sai da bolha. "Sem ataques de malaria" cuida so dos ataques comuns.
    // Fora da area jogavel (quadrado de 1024 a 4096 m) o jogo marca o contador (+0xD4 = 1, +0xA4 = -4) e,
    // ~19 s depois, desmaia o jogador e o devolve. Com "Explorar o mapa todo" a marca e apagada, menos a
    // 60 m da borda do distrito (5120 m), onde o jogo continua devolvendo.
    if (ent && g_mapaLivre && g_counters && *reinterpret_cast<void**>(g_counters) == g_countersVTable) {
        uint8_t* c = static_cast<uint8_t*>(g_counters);
        const bool beira = g_pos[0] < 60 || g_pos[1] < 60 || g_pos[0] > 5060 || g_pos[1] > 5060;
        // +0xC8 = ultima posicao valida (para onde o jogo devolve); +0xB2 = contando fora da area
        // (10 s); +0xB0/+0xB1 = desmaio em andamento.
        const bool foraDoQuadro0 = g_pos[0] < 1024 || g_pos[1] < 1024 || g_pos[0] > 4096 || g_pos[1] > 4096;
        // limite do mapa = "desgaste no deserto": esvazia o folego (contador em +0x64: atual +0x10, maximo +0x14)
        // ate o colapso. Fora do quadrado, longe da beira, o folego nao cai abaixo de 35%.
        if (foraDoQuadro0 && !beira) {
            uint8_t* fol = nullptr; memcpy(&fol, c + 0x64, 4);
            if (Legivel(fol + 0x10, 8)) {
                float* atual = reinterpret_cast<float*>(fol + 0x10); const float maximo = *reinterpret_cast<float*>(fol + 0x14);
                if (maximo > 0 && maximo < 10000) *atual = maximo;
            }
            static DWORD ultFx = 0;
            const char* fxNome[] = {"desert_light", "desert_medium", "desert_heavy", "desert_collapse", "staminadrainfx"};
            static int fxVez = 0;
            if (agora - ultFx > 2000) {
                ultFx = agora;
                static bool avisou = false;
                // um efeito por vez, com intervalo, para nao atropelar o jogo (desligar todos a cada 0,5 s derrubou o jogo)
                // revezamento dos 5 efeitos, um a cada 4 s (assim a visao limpou e o jogo nao caiu; so o
                // desert_light nao bastou)
                char cmd[96]; snprintf(cmd, sizeof cmd, "DisablePostFx(\"%s\")", fxNome[fxVez % 5]); fxVez++;
                bool ok = Rodar(cmd);
                (void)ok;
                if (!avisou) { avisou = true; FCSE::Logf("mundo: efeitos de deserto desligados (%s)", ok ? "ok" : "o Lua recusou"); }
            }
        }
        if (foraDoQuadro0 && !beira && c[0xB0] == 0 && c[0xB1] == 0) {
            float* seguro = reinterpret_cast<float*>(c + 0xC8);
            seguro[0] = g_pos[0]; seguro[1] = g_pos[1]; seguro[2] = g_pos[2];
            // 19/12: aqui se zerava um suposto cronometro em *(ent+0x9C)+0x420. Nao era cronometro: era memoria de outros
            // objetos, e zerar ali derrubava o jogo (Dunia+0x5EFC44) fora da area jogavel. Apagar +0xB2/+0xD4 basta.
            if (c[0xB2] == 1 || c[0xD4] == 1) {
                c[0xB2] = 0; c[0xD4] = 0;
                static DWORD ultLivre = 0;
                if (agora - ultLivre > 30000) { ultLivre = agora; FCSE::Logf("mundo: fora da area jogavel em %.0f %.0f, contagem apagada", g_pos[0], g_pos[1]); }
            }
        }
    }
    constexpr bool kDiagnostico = false;
    // diagnostico: 25 s apos cada teleporte, posicao a cada 250 ms e campos do contador que mudaram
    static DWORD rastroAte = 0, rastroUlt = 0; static uint8_t antes[0x200];
    // desligado: as varreduras de memoria do diagnostico do limite do mapa ja cumpriram seu papel
    if (kDiagnostico && g_feitos != g_feitosVistos) { g_feitosVistos = g_feitos; rastroAte = agora + 25000; rastroUlt = 0;
        if (g_counters) memcpy(antes, g_counters, sizeof antes); }
    static int etapa = 0; static DWORD tpEm = 0;
    if (rastroAte && rastroUlt == 0) { etapa = 0; tpEm = agora; }
    if (rastroAte && ent) {
        const DWORD t = agora - tpEm;
        static const DWORD marcos[] = {500, 2500, 4500, 6500, 8500, 10500, 11500, 14000};
        if (etapa == 0 && t >= 400) { MontarRegioes(local, ent); g_amostras.clear(); g_tempos.clear(); etapa = 1; }
        if (etapa >= 1 && etapa <= 8 && t >= marcos[etapa - 1]) {
            Amostrar(t / 1000.0f); etapa++;
            if (etapa == 9) {
                Analisar();
                float r1 = 0, r2 = 0; uint8_t* cc = static_cast<uint8_t*>(g_counters); uint8_t* q = nullptr;
                if (cc) { memcpy(&r1, cc + 0x70, 4); memcpy(&q, cc + 0x5C, 4); if (Legivel(q + 0x170, 4)) memcpy(&r2, q + 0x170, 4); }
                const float dt = g_tempos.back() - g_tempos[0];
                BuscarCarimbo(r1 - dt, r2 - dt);
                etapa = 10;
            }
        }
    }
    if (rastroAte && (int)(agora - rastroAte) < 0 && agora - rastroUlt >= 1000) {
        rastroUlt = agora;
        float cron = -1; uint8_t* comp = nullptr; if (ent) memcpy(&comp, static_cast<uint8_t*>(ent) + 0x9C, 4);
        if (Legivel(comp + 0x420, 4)) memcpy(&cron, comp + 0x420, 4);
        float fa = -1, fm = -1; uint8_t* fol = nullptr;
        if (g_counters) memcpy(&fol, static_cast<uint8_t*>(g_counters) + 0x64, 4);
        if (Legivel(fol + 0x10, 8)) { memcpy(&fa, fol + 0x10, 4); memcpy(&fm, fol + 0x14, 4); }
        char lin[900]; int n = snprintf(lin, sizeof lin, "rastro: %.1f %.1f %.1f folego %.1f/%.1f |", g_pos[0], g_pos[1], g_pos[2], fa, fm);
        if (g_counters && *reinterpret_cast<void**>(g_counters) == g_countersVTable) {
            const uint8_t* c = static_cast<const uint8_t*>(g_counters);
            for (int o = 0x10; o < 0x200 && n < 860; o += 4) {
                if (memcmp(c + o, antes + o, 4) == 0 || o == 0xF4) continue;
                uint32_t v; memcpy(&v, c + o, 4); float f; memcpy(&f, c + o, 4);
                n += snprintf(lin + n, sizeof lin - n, " %X=%08X(%.3g)", o, v, f);
                memcpy(antes + o, c + o, 4);
            }
        }
        FCSE::Logf("%s", lin);
    } else if (rastroAte && (int)(agora - rastroAte) >= 0) rastroAte = 0;
    if (g_vigiaLigada && (int)(GetTickCount() - g_vigiaDesde) > 25000) { ArmarVigia(false); g_vigiaLigada = false; RelatarVigia(); FCSE::Logf("vigia desligada"); }
    VidaTick();
    PilulasTick();
}
void AplicaFps();
void __fastcall UpdateDetour(void* self, void* unused, uint32_t flags) {
    o_update(self, unused, flags);
    AplicaFps();
    if (g_noFimDoQuadro) return;  // o teleporte roda um quadro dentro dele
    g_noFimDoQuadro = true;
    FimDoQuadro();
    g_noFimDoQuadro = false;
}

// ---- vida: civis das vilas em rotina (ver Lab/vida/vida.cpp) ----
struct Civil { std::string id; float x, y; int anim; bool perto; };
std::vector<Civil> g_civis;
bool g_vidaLigado = true;
void* g_ultimaEntidade = nullptr;
DWORD g_ultimo = 0;
int g_envios = 0;

const char* kPrefixo =
    "VidaCB=VidaCB or {} function VidaCB:Ok() end VidaFeito=VidaFeito or {} VidaN=VidaN or 0 "
    "VidaA=VidaA or {0,0,0,0} "
    "function VidaCB:I1() VidaA[1]=VidaA[1]+1 end function VidaCB:I2() VidaA[2]=VidaA[2]+1 end "
    "function VidaCB:I3() VidaA[3]=VidaA[3]+1 end function VidaCB:I4() VidaA[4]=VidaA[4]+1 end "
    "VidaAnim={\"Pawn_ST_Rest_SitOnGroundV1\",\"pawn_st_rest_smoke\",\"Grin_CivilianBystander_Male_Wait\",\"Grin_CivilianBystander_Female_Wait\"} "
    "function VidaU(id,k) if VidaFeito[id] then return end "
    "local m=CDominoManager_GetInstance() local cb=CScriptCallbackSystem_GetInstance() "
    "local r=nil "
    "local s,c=m:SendCommandEventToEntity2(id,\"PlayAnim\",VidaCB,\"Ok\",VidaAnim[k+1],1,1) "
    "if s==1 then VidaFeito[id]=1 VidaN=VidaN+1 else "
    "if c~=nil then m:RemoveCommandEventToEntity(id,c) end if r~=nil then cb:RemoveCallback(id,r) end end end "
    "function VidaL(id) VidaFeito[id]=nil end ";

using GetGlobalFn = void(__cdecl*)(void* state, const char* name);
FCSE::Relocation<GetGlobalFn> g_getGlobal{FCSE::Uplay(0x002AAF90)};
// le uma global do Lua (como o DevTools faz): o topo da pilha e o primeiro membro do estado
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
    return Dunia::CScriptSystem::ExecuteBuffer.get()(s, nullptr, code.c_str(), code.size(), "vida");
}

// Trapaca: frasco de pilulas de malaria sempre cheio. SetMalariaPillCount limita ao tamanho do frasco
// (pedir 99 enche o que couber). A cada 2 s, so enquanto a opcao estiver ligada; desligada, o jogo segue normal.
std::atomic<bool> g_pilulas{false};
void PilulasTick() {
    static DWORD ultimo = 0;
    if (!g_pilulas) return;
    const DWORD agora = GetTickCount();
    if (agora - ultimo < 2000) return;
    ultimo = agora;
    Rodar("if GetMalariaPillCount and SetMalariaPillCount and GetMalariaPillCount() < 99 then SetMalariaPillCount(99) end");
}
void OnPilulas(const FCSE_SettingValue* v, void*) {
    g_pilulas = v->asCheckbox;
    FCSE::ApiPointer()->Log(v->asCheckbox ? "mundo: trapaca - pilulas de malaria sempre cheias" : "mundo: trapaca das pilulas desligada");
}

void VidaTick() {
    if (!g_vidaLigado || g_civis.empty()) return;
    void* local = Dunia::CTerminal::Local();
    void* ent = local ? Dunia::CTerminal::PlayerEntity(local) : nullptr;
    if (!ent) { g_ultimaEntidade = nullptr; return; }
    const DWORD agora = GetTickCount();
    std::string code;
    if (ent != g_ultimaEntidade) {
        // jogo carregado de novo: os civis nasceram de novo, sem rotina
        g_ultimaEntidade = ent;
        for (auto& c : g_civis) c.perto = false;
        code += "VidaFeito={} ";
        g_ultimo = 0;
    }
    if (agora - g_ultimo < 2000 && code.empty()) return;
    g_ultimo = agora;
    // as animacoes so podem ser pedidas depois que o script MundoExpandido.Vida as carregou
    if (LerGlobal("VidaRecursos") != "1") {
        if (++g_envios % 15 == 1) FCSE::Logf("vida: esperando o script das animacoes (grafo %s)", LerGlobal("VidaGrafo").c_str());
        if (!code.empty()) Rodar(code);
        return;
    }
    const auto& p = Dunia::CEntity::Place(ent);
    std::string chamadas;
    for (auto& c : g_civis) {
        const float d = std::hypot(c.x - p.x, c.y - p.y);
        if (d < 180.0f) { chamadas += "VidaU(\"" + c.id + "\"," + std::to_string(c.anim) + ") "; c.perto = true; }
        else if (d > 350.0f && c.perto) { chamadas += "VidaL(\"" + c.id + "\") "; c.perto = false; }
    }
    if (chamadas.empty() && code.empty()) return;
    if (!Rodar(code + kPrefixo + chamadas)) { FCSE::ApiPointer()->Log("vida: o Lua recusou o comando"); return; }
    if (++g_envios % 15 == 1) {
        Rodar("VidaT=0 for k,v in VidaFeito do VidaT=VidaT+1 end VidaTxt=VidaN..\" aceitos, \"..VidaT..\" ativos; animacoes iniciadas: sentar \"..VidaA[1]..\" fumar \"..VidaA[2]..\" espera-H \"..VidaA[3]..\" espera-M \"..VidaA[4]");
        FCSE::Logf("vida: perto de %.0f %.0f, civis: %s", p.x, p.y, LerGlobal("VidaTxt").c_str());
    }
}

bool LerLista() {
    char caminho[MAX_PATH]; HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LerLista, &h);
    GetModuleFileNameA(h, caminho, MAX_PATH);
    std::string d(caminho); d = d.substr(0, d.find_last_of("\\/") + 1) + "vida_civis.txt";
    FILE* f = fopen(d.c_str(), "r");
    if (!f) return false;
    int w, anim; char id[32]; float x, y;
    while (fscanf(f, "%d %31s %f %f %d", &w, id, &x, &y, &anim) == 5) g_civis.push_back({id, x, y, anim, false});
    fclose(f);
    return true;
}

// ---- servidor local: GET /tp?x=..&y=..&z=..  e  GET /pos ----
double Param(const char* req, const char* nome, bool* ok) {
    char chave[8]; snprintf(chave, sizeof chave, "%s=", nome);
    const char* p = strstr(req, chave);
    if (!p) { *ok = false; return 0; }
    return atof(p + strlen(chave));
}

void Responder(SOCKET s, const char* corpo) {
    char buf[512];
    int n = snprintf(buf, sizeof buf,
        "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nAccess-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Private-Network: true\r\nAccess-Control-Allow-Methods: GET\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\nContent-Length: %d\r\n\r\n%s",
        (int)strlen(corpo), corpo);
    send(s, buf, n, 0);
}

DWORD WINAPI Servidor(void*) {
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w) != 0) return 0;
    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(kPorta); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (sockaddr*)&a, sizeof a) != 0 || listen(srv, 4) != 0) {
        FCSE::Logf("mundo: porta %d ocupada, teleporte pelo mapa desligado", kPorta);
        return 0;
    }
    FCSE::Logf("mundo: aguardando o mapa em 127.0.0.1:%d", kPorta);
    for (;;) {
        SOCKET c = accept(srv, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        char req[1024]{}; int n = recv(c, req, sizeof req - 1, 0);
        if (n > 0) {
            char resp[160];
            if (!strncmp(req, "OPTIONS", 7)) Responder(c, "");
            else if (!g_tpLigado) Responder(c, "desligado");
            else if (!strncmp(req, "GET /pos", 8))
                snprintf(resp, sizeof resp, g_temJogador ? "%.1f %.1f %.1f" : "sem jogador", g_pos[0], g_pos[1], g_pos[2]), Responder(c, resp);
            else if (!strncmp(req, "GET /tp", 7)) {
                bool ok = true;
                double x = Param(req, "x", &ok), y = Param(req, "y", &ok), z = Param(req, "z", &ok);
                if (!ok || x < 0 || y < 0 || x > 5120 || y > 5120 || z < -50 || z > 600) Responder(c, "pedido invalido");
                else if (!g_temJogador) Responder(c, "sem jogador");
                else {
                    g_pedido[0] = (float)x; g_pedido[1] = (float)y; g_pedido[2] = (float)z;
                    g_temPedido = true;
                    Responder(c, "ok");
                }
            } else Responder(c, "?");
        }
        closesocket(c);
    }
}

void OnDeus(const FCSE_SettingValue* v, void*) {
    bool on = v->asCheckbox;
    g_deus = on;
    if (!on && g_profile && *g_profile) *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(*g_profile) + 0x94) = 0;
    FCSE::ApiPointer()->Log(on ? "mundo: modo deus ligado" : "mundo: modo deus desligado");
}
void OnMalaria(const FCSE_SettingValue* v, void*) {
    g_semMalaria = v->asCheckbox;
    FCSE::ApiPointer()->Log(v->asCheckbox ? "mundo: sem ataques de malaria" : "mundo: malaria normal");
}
void OnVida(const FCSE_SettingValue* v, void*) { g_vidaLigado = v->asCheckbox; }
void OnLivre(const FCSE_SettingValue* v, void*) { g_mapaLivre = v->asCheckbox; }
// contador de FPS do proprio jogo (variavel showFps). Escrito a cada quadro: vale mesmo com o DevTools instalado
FCSE::Relocation<uint8_t*> g_showFpsTest{FCSE::Pattern("D9 5C 24 0C 83 3D ?? ?? ?? ?? 00 74 ?? 83 3D ?? ?? ?? ?? 00 8B 35 ?? ?? ?? ?? 75 07 33 C9")};
bool g_fps = false;
void AplicaFps() {
    static int32_t* const alvo = g_showFpsTest ? *reinterpret_cast<int32_t**>(g_showFpsTest.get() + 6) : nullptr;
    if (alvo) *alvo = g_fps ? 1 : 0;
}
void OnFps(const FCSE_SettingValue* v, void*) { g_fps = v->asCheckbox; FCSE::ApiPointer()->Log(g_fps ? "mundo: contador de FPS ligado" : "mundo: contador de FPS desligado"); }
void OnCausado(const FCSE_SettingValue* v, void*) { g_causadoPct = v->asSlider; }
void OnDano(const FCSE_SettingValue* v, void*) { g_danoPct = v->asSlider; FCSE::Logf("mundo: dano recebido %d%%", v->asSlider); }
void OnTp(const FCSE_SettingValue* v, void*) {
    g_tpLigado = v->asCheckbox;
    FCSE::ApiPointer()->Log(v->asCheckbox ? "mundo: teleporte pelo mapa ligado" : "mundo: teleporte pelo mapa desligado");
}
}

extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION) return false;
    FCSE::ApiPointer() = api;
    // Pontos no meio de funcoes: a biblioteca de enderecos do FCSE so conhece inicios, entao vao os numeros das duas versoes
    // do jogo (conferidos em Lab/gog/achar.py). Em qualquer outra o plugin se desliga em vez de escrever em codigo errado.
    {
        const bool steam = api->gameBuild == FCSE_GAME_BUILD_103_UPLAY, gog = api->gameBuild == FCSE_GAME_BUILD_103_RETAIL;
        uint8_t* dunia = reinterpret_cast<uint8_t*>(GetModuleHandleA("Dunia.dll"));
        if (!dunia || (!steam && !gog)) { api->Log("mundo: versao do jogo desconhecida, plugin desligado"); return false; }
        g_inputPass = dunia + (steam ? 0x144AA6 : 0x144006);
        g_profileLoad = dunia + (steam ? 0x737C06 : 0x72A646);
        g_countersCtor = dunia + (steam ? 0x6A5E2B : 0x69851B);
        FCSE::Logf("mundo: jogo %s", steam ? "Steam/Ubisoft" : "GOG/retail");
    }
    if (g_profileLoad) g_profile = *reinterpret_cast<void***>(g_profileLoad + 1);
    else api->Log("mundo: perfil nao encontrado, modo deus so pela vida");
    if (g_countersCtor) api->MidHook(g_countersCtor + kCountersCtorVTableSet, &CountersVistos);
    else api->Log("mundo: vida do jogador nao encontrada");
    if (g_vehicleHealthDamage && g_vehicleStimParts) {
        api->Hook((void*)g_vehicleHealthDamage.address(), (void*)&HealthDamageDetour, (void**)&o_healthDamage);
        api->Hook((void*)g_vehicleStimParts.address(), (void*)&StimPartsDetour, (void**)&o_stimParts);
    }
    if (!g_teleport) api->Log("mundo: teleporte nao encontrado nesta versao");
    Raio::Instalar(); if (!Raio::g_ok) api->Log("mundo: raio da fisica nao encontrado, teleporte sem ajuste a superficie");
    if (!g_setEnum || !api->Hook((void*)g_setEnum.address(), (void*)&SetEnumDetour, (void**)&o_setEnum))
        api->Log("mundo: canais de animacao nao encontrados, tecla K desligada");
    api->MidHook(g_inputPass + kLivePawn, &Tick);
    if (!g_passoEntrada || !api->Hook((void*)g_passoEntrada.address(), (void*)&PassoEntradaDetour, (void**)&o_passoEntrada))
        api->Log("mundo: terminal de entrada nao encontrado, placas de onibus sem uso");
    if (!Dunia::CCryEngine::Update || !api->Hook((void*)Dunia::CCryEngine::Update.address(), (void*)&UpdateDetour, (void**)&o_update))
        api->Log("mundo: fim do quadro nao encontrado, teleporte e civis desligados");

    // sem modo deus e sem opcao de malaria: o roteiro da historia depende do desmaio de malaria (fuga de Pala)
    // so dois sliders visiveis (pagina "Dificuldade"); o resto fica no fcse.ini, escondido
    // 25/12/2026, escolha do usuario: teleporte, civis com rotina e mapa livre ficam TRAVADOS (sem opcao,
    // nem no fcse.ini): teleporte desligado, civis e mapa livre ligados.
    { const FCSE_SettingValue nao = FCSE_CHECKBOX(false), sim = FCSE_CHECKBOX(true);
      OnTp(&nao, nullptr); OnVida(&sim, nullptr);
      // 26/12/2026: so na maquina do autor, para passear pelo Mapa-FC2.html: [FC2 Expanded World] DevTeleport = 1
      // no fcse.ini (o fcse.ini do pacote nao tem essa linha, e ela nao aparece no menu).
      char ini[MAX_PATH]{}; GetModuleFileNameA(nullptr, ini, MAX_PATH);
      if (char* b = strrchr(ini, '\\')) strcpy_s(b + 1, ini + MAX_PATH - (b + 1), "fcse.ini");
      if (GetPrivateProfileIntA("FC2 Expanded World", "DevTeleport", 0, ini) == 1) OnTp(&sim, nullptr); }
    if (!LerLista()) api->Log("mundo: vida_civis.txt nao encontrado, civis sem rotina");
    else FCSE::Logf("mundo: %zu civis com rotina", g_civis.size());
    if (LerEstacoes()) FCSE::Logf("mundo: %d estacoes de onibus", (int)g_est.size()); else api->Log("mundo: estacoes.txt nao encontrado");
    if (!g_modifier || !api->Hook((void*)g_modifier.address(), (void*)&ModifierDetour, (void**)&o_modifier))
        api->Log("mundo: ponto do dano recebido nao encontrado, slider sem efeito");
    if (!g_destroiUi || !api->Hook((void*)g_destroiUi.address(), (void*)&DestroiUi, (void**)&o_destroiUi))
        api->Log("mundo: protecao da interface nao instalada");
    if (!g_vazio || !api->Hook((void*)g_vazio.address(), (void*)&VazioDetour, (void**)&o_vazio))
        api->Log("mundo: protecao da queda apos a morte nao instalada");
    else api->Log("mundo: protecao da queda apos a morte ligada");
    if (!g_aiDano || !api->Hook((void*)g_aiDano.address(), (void*)&AIDanoDetour, (void**)&o_aiDano))
        api->Log("mundo: ponto do dano causado nao encontrado, slider sem efeito");
    { const FCSE_SettingValue sim = FCSE_CHECKBOX(true); OnLivre(&sim, nullptr); }
    // Idioma das opcoes visiveis (o FCSE oficial nao traduz): [FC2 Expanded World] Language = auto | pt | en no fcse.ini;
    // auto = portugues se o Windows estiver em portugues.
    const bool en = [] {
        char ini[MAX_PATH]{}; GetModuleFileNameA(nullptr, ini, MAX_PATH);
        if (char* b = strrchr(ini, '\\')) strcpy_s(b + 1, ini + MAX_PATH - (b + 1), "fcse.ini");
        char v[16]{}; GetPrivateProfileStringA("FC2 Expanded World", "Language", "auto", v, sizeof v, ini);
        if (_strnicmp(v, "en", 2) == 0) return true;
        if (_strnicmp(v, "pt", 2) == 0 || _strnicmp(v, "po", 2) == 0) return false;
        return PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_PORTUGUESE && PRIMARYLANGID(GetUserDefaultLangID()) != LANG_PORTUGUESE;
    }();
    static FCSE_Setting d[2]{};
    d[0].name = en ? "Damage taken (%)" : "Dano recebido (%)";
    d[0].defaultValue = FCSE_SLIDER(30); d[0].onChanged = OnDano; d[0].minValue = 5; d[0].maxValue = 200;
    d[1].name = en ? "Damage dealt (%)" : "Dano causado (%)";
    d[1].defaultValue = FCSE_SLIDER(100); d[1].onChanged = OnCausado; d[1].minValue = 25; d[1].maxValue = 300;
    api->RegisterSettings(en ? "Difficulty" : "Dificuldade", d, 2);
    static FCSE_Setting f[1]{};
    f[0].name = en ? "Show FPS counter" : "Mostrar contador de FPS";
    f[0].defaultValue = FCSE_CHECKBOX(false); f[0].onChanged = OnFps;
    api->RegisterSettings(en ? "Screen" : "Tela", f, 1);
    static FCSE_Setting t[1]{};
    t[0].name = en ? "Malaria pill bottle always full" : "Frasco de pilulas de malaria sempre cheio";
    t[0].defaultValue = FCSE_CHECKBOX(false); t[0].onChanged = OnPilulas;
    api->RegisterSettings(en ? "Cheats" : "Trapacas", t, 1);
    if (!g_showFpsTest) api->Log("mundo: contador de FPS nao encontrado nesta versao");
    CloseHandle(CreateThread(nullptr, 0, Servidor, nullptr, 0, nullptr));
    api->Log("mundo: pronto");
    return true;
}
