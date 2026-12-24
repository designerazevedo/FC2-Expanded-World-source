// Buggy do mundo unido: tira o teto de 60 km/h so do buggy dirigido pelo jogador e troca por um
// limite que acompanha a leitura do mapa. Enderecos e campos: vehicle-physics.md e o mod
// vehicle-overhaul do farcry-sdk (dominio publico).
#define NOMINMAX
#include <windows.h>
#include "fcse_api.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace {
using Car = uint8_t*;
template <class T> T& At(const uint8_t* p, ptrdiff_t o) { return *reinterpret_cast<T*>(const_cast<uint8_t*>(p) + o); }

using SetDriverFn = void(__fastcall*)(Car, void*, int32_t);
using ActionFn = void(__fastcall*)(Car, void*, void*);
using DestroyFn = void(__fastcall*)(Car);
using ReadFileFn = BOOL(WINAPI*)(HANDLE, void*, DWORD, DWORD*, OVERLAPPED*);
FCSE::Relocation<SetDriverFn> g_setDriver{FCSE::Pattern(
    "?? ?? ?? ?? ?? ?? 57 8B F1 E8 ?? ?? ?? ?? 83 FF 02 75 1F 8B 86 84 01 00 00 8B 48 24 C6 41 3D 01")};
FCSE::Relocation<ActionFn> g_action{FCSE::Uplay(0x004AC3A0)};
FCSE::Relocation<DestroyFn> g_destroy{
    FCSE::Pattern("83 EC 14 56 8B F1 8B 86 84 01 00 00 C7 06 ?? ?? ?? ?? 8B 48 3C 8B 41 10 83 78 08 00")};
SetDriverFn o_setDriver; ActionFn o_action; DestroyFn o_destroy; ReadFileFn o_readFile;

// Buggy: unico carro com torque 87; marcha original de 34 mph.
constexpr float kBuggyPower = 87.0f, kRetailTop = 34.0f;
constexpr float kGearTop = 96.0f;   // mph a 7500 rpm: 120 km/h cai perto de 5800 rpm
constexpr float kPower = 2.2f;      // um pouco menos de arrancada que o original: patinava nas curvas
constexpr float kRetailLimit = 16.667f;

std::atomic<Car> g_player{nullptr};
std::atomic<int> g_maxKmh{LIMITE}, g_minKmh{MINIMO};
std::atomic<float> g_speed{0}, g_cap{0}, g_x{0}, g_y{0};

// Valores originais do buggy alterado. So um por vez.
struct Kept { Car car; float climb, direct, held; } g_kept{};
float g_capNow = 0;

// ---- leitura do mapa
std::atomic<uint32_t> g_calls{0}, g_bytes{0};
std::atomic<DWORD> g_lastRead{0}, g_busySince{0};
constexpr DWORD kGap = 200;  // ms sem leitura que contam como carregamento em dia

// Arquivos do mapa abertos pelo jogo, anotados na abertura. Consultar o nome a cada leitura fazia a
// memoria do jogo crescer sem parar.
std::atomic<HANDLE> g_files[16]{};
using CreateAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateAFn o_createA; CreateWFn o_createW;
std::atomic<int> g_opened{0};

bool IsMap(HANDLE f) {
    for (auto& h : g_files) if (h.load(std::memory_order_relaxed) == f) return true;
    return false;
}
template <class C> bool Ends(const C* p, const char* e) {
    size_t n = 0, m = strlen(e);
    while (p[n]) ++n;
    if (n < m) return false;
    for (size_t i = 0; i < m; ++i) if ((p[n - m + i] | 32) != (e[i] | 32)) return false;
    return true;
}
template <class C> void Opened(const C* path, HANDLE h) {
    if (h == INVALID_HANDLE_VALUE || !path) return;
    for (auto& k : g_files) { HANDLE x = h; k.compare_exchange_strong(x, nullptr); }  // numero reaproveitado
    if (!Ends(path, "patch.dat") && !Ends(path, "worlds.dat")) return;
    ++g_opened;
    for (auto& k : g_files) { HANDLE x = nullptr; if (k.compare_exchange_strong(x, h)) return; }
}
HANDLE WINAPI CreateADetour(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES q, DWORD c, DWORD f, HANDLE t) {
    HANDLE h = o_createA(p, a, s, q, c, f, t); const DWORD e = GetLastError(); Opened(p, h); SetLastError(e); return h;
}
HANDLE WINAPI CreateWDetour(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES q, DWORD c, DWORD f, HANDLE t) {
    HANDLE h = o_createW(p, a, s, q, c, f, t); const DWORD e = GetLastError(); Opened(p, h); SetLastError(e); return h;
}

BOOL WINAPI ReadFileDetour(HANDLE f, void* b, DWORD n, DWORD* got, OVERLAPPED* ov) {
    const DWORD err = GetLastError();
    if (n && IsMap(f)) {
        const DWORD now = GetTickCount();
        if (now - g_lastRead.load() > kGap) g_busySince = now;
        g_lastRead = now; ++g_calls; g_bytes += n;
    }
    SetLastError(err);
    return o_readFile(f, b, n, got, ov);
}

// Ha quantos segundos o jogo le o mapa sem pausa; 0 quando esta em dia.
float Behind() {
    const DWORD now = GetTickCount();
    return now - g_lastRead.load() > kGap ? 0.0f : (now - g_busySince.load()) / 1000.0f;
}

// Troca so a entrada de ReadFile na tabela de importacao da Dunia em memoria. Gancho dentro de
// kernelbase trava: a biblioteca de ganchos usa funcoes da mesma pagina.
bool Import(uint8_t* m, const char* name, void* mine, void** orig) {
    const auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(m + reinterpret_cast<IMAGE_DOS_HEADER*>(m)->e_lfanew);
    const DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    void* real = (void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), name);
    bool ok = false;
    if (!rva || !real) return false;
    *orig = real;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(m + rva); d->Name; ++d)
        for (void** e = reinterpret_cast<void**>(m + d->FirstThunk); *e; ++e)
            if (*e == real) {
                DWORD old;
                if (!VirtualProtect(e, 4, PAGE_READWRITE, &old)) continue;
                *e = mine; VirtualProtect(e, 4, old, &old); ok = true;
            }
    return ok;
}
bool WatchReads(uint8_t* m) {
    const bool a = Import(m, "CreateFileA", (void*)&CreateADetour, (void**)&o_createA);
    const bool w = Import(m, "CreateFileW", (void*)&CreateWDetour, (void**)&o_createW);
    return (a || w) && Import(m, "ReadFile", (void*)&ReadFileDetour, (void**)&o_readFile);
}

// ---- carro
uint8_t* Steering(Car c) { return At<uint8_t*>(At<uint8_t*>(c, 0x184), 0x24); }

void Restore() {
    if (!g_kept.car) return;
    At<float>(g_kept.car, 0x1C8) = g_kept.climb;
    At<float>(Steering(g_kept.car), 0x24) = g_kept.direct;
    At<float>(Steering(g_kept.car), 0x2C) = g_kept.held;
    g_kept = {};
}

void __fastcall SetDriverDetour(Car car, void* u, int32_t d) {
    if (g_kept.car == car && d != 1) Restore();
    o_setDriver(car, u, d);
    if (d == 1) g_player = car;
    else { Car p = car; g_player.compare_exchange_strong(p, nullptr); }
}

void __fastcall DestroyDetour(Car car) {
    Car p = car; g_player.compare_exchange_strong(p, nullptr);
    if (g_kept.car == car) g_kept = {};
    o_destroy(car);
}

void Drive(Car car, float dt) {
    uint8_t* v = At<uint8_t*>(car, 0x184);
    if (!v || std::fabs(At<float>(car, 0x1E0) - kBuggyPower) > 0.5f) return;
    uint8_t* st = Steering(car);
    if (g_kept.car != car) {
        Restore();
        g_kept = {car, At<float>(car, 0x1C8), At<float>(st, 0x24), At<float>(st, 0x2C)};
        g_capNow = g_maxKmh / 3.6f;
    }
    uint8_t* body = At<uint8_t*>(v, 0x18);
    float* vel = &At<float>(body, 0x1A0);
    const float s = std::hypot(vel[0], vel[1]);

    // Limite: cai quando a leitura do mapa nao tem pausa ha mais de 2,5 s, volta quando fica em dia.
    const float top = g_maxKmh / 3.6f, low = std::min(top, g_minKmh / 3.6f);
    const float late = Behind();
    const float want = late <= 2.5f ? top : std::max(low, top - (late - 2.5f) / 2.0f * (top - low));
    g_capNow += std::clamp(want - g_capNow, -4.0f * dt, 2.5f * dt);

    At<uint8_t>(At<uint8_t*>(v, 0x38), 0x30) = 0;
    const float pull = std::clamp((g_capNow - s) / 2.0f, 0.0f, 1.0f);
    At<float>(car, 0x1C4) = At<float>(car, 0x1E0) * kPower * pull;
    At<float>(car, 0x1C8) = g_kept.climb * kPower * pull;
    At<float>(At<uint8_t*>(v, 0x2C), 0x10) = At<float>(car, 0x1DC) * kRetailTop / kGearTop;

    // Acima de 40 km/h o volante vira menos, para a mesma forca lateral de 40 km/h.
    constexpr float kSteerFrom = 11.0f;  // 40 km/h
    const float k = s > kSteerFrom ? (kSteerFrom / s) * (kSteerFrom / s) : 1.0f;
    At<float>(st, 0x24) = g_kept.direct * k;
    At<float>(st, 0x2C) = g_kept.held * k;

    // Descida: segura com suavidade o que passar do limite.
    if (s > g_capNow && s > 1.0f) {
        const float cut = std::min((s - g_capNow) * 1.5f, 6.0f) * dt / s;
        vel[0] *= 1.0f - cut; vel[1] *= 1.0f - cut;
    }
    g_cap = g_capNow;
}

std::atomic<float> g_power{0};
void __fastcall ActionDetour(Car car, void* u, void* step) {
    if (car == g_player.load()) {
        uint8_t* v = At<uint8_t*>(car, 0x184);
        if (v) { uint8_t* b = At<uint8_t*>(v, 0x18); float* w = &At<float>(b, 0x1A0);
                 g_x = At<float>(b, 0x130); g_y = At<float>(b, 0x134); g_speed = std::hypot(w[0], w[1]); g_power = At<float>(car, 0x1E0); }
    }
    if (car == g_player.load()) Drive(car, std::clamp(At<float>(static_cast<uint8_t*>(step), 8), 0.0f, 0.1f));
    o_action(car, u, step);
}

DWORD WINAPI Record(void*) {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); *wcsrchr(p, L'\\') = 0; wcscat_s(p, L"\\buggy.csv");
    FILE* f = _wfsopen(p, L"w", _SH_DENYNO);
    if (!f) return 0;
    fputs("t_s;leituras;kB;atraso_s;dirigindo;km_h;limite_km_h;x;y;torque_do_carro\n", f);
    const DWORD t0 = GetTickCount();
    for (;;) {
        Sleep(250);
        const bool on = g_player.load() != nullptr;
        fprintf(f, "%.2f;%u;%u;%.2f;%d;%.1f;%.1f;%.0f;%.0f;%.0f\n", (GetTickCount() - t0) / 1000.0f, g_calls.exchange(0),
                g_bytes.exchange(0) / 1024, Behind(), on, on ? g_speed * 3.6f : 0.0f, g_cap * 3.6f, g_x.load(), g_y.load(), g_power.load());
        fflush(f);
    }
}

void OnMax(const FCSE_SettingValue* v, void*) { g_maxKmh = v->asSlider; }
void OnMin(const FCSE_SettingValue* v, void*) { g_minKmh = v->asSlider; }
}

extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION) return false;
    FCSE::ApiPointer() = api;
    if (!g_setDriver || !g_action || !g_destroy) { api->Log("buggy: fisica nao encontrada nesta versao do jogo"); return false; }
    static FCSE_Setting s[2]{};
    s[0].name = "Velocidade maxima (km/h)"; s[0].defaultValue.type = FCSE_SettingType_Slider; s[0].defaultValue.asNumber = LIMITE;
    s[0].onChanged = OnMax; s[0].minValue = 60; s[0].maxValue = 120; s[0].flags = FCSE_SettingFlag_Hidden;   // so no fcse.ini
    s[1] = s[0]; s[1].name = "Velocidade com o mapa atrasado (km/h)"; s[1].defaultValue.asNumber = MINIMO; s[1].onChanged = OnMin;
    api->RegisterSettings("Buggy", s, 2);
    const bool ok = api->Hook((void*)g_destroy.address(), (void*)&DestroyDetour, (void**)&o_destroy) &&
                    api->Hook((void*)g_setDriver.address(), (void*)&SetDriverDetour, (void**)&o_setDriver) &&
                    api->Hook((void*)g_action.address(), (void*)&ActionDetour, (void**)&o_action);
    if (!ok) { api->Log("buggy: falha ao ligar a fisica"); return false; }
    if (!WatchReads(static_cast<uint8_t*>(api->duniaModule))) api->Log("buggy: sem medidor de leitura, limite fixo");
    CloseHandle(CreateThread(nullptr, 0, Record, nullptr, 0, nullptr));
    api->Log("buggy: pronto");
    return true;
}
