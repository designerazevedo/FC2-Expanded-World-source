// Imagem: anota no fcse.log o tamanho real da imagem do jogo e quais shaders ele usa.
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "fcse_api.h"
namespace {
// CRenderDevice::EndScene; mesmo padrao do Sky Overhaul (os 7 primeiros bytes podem ja ser de outro gancho)
using EndSceneFn = HRESULT(__fastcall*)(void*);
FCSE::Relocation<EndSceneFn> g_fim{FCSE::Pattern("?? ?? ?? ?? ?? ?? ?? 8B 41 38 8B 08 8B 91 A8 00 00 00 50 FF D2 C3")};
EndSceneFn o_fim = nullptr;
struct Alvo { UINT w, h, f, ms; };
Alvo g_vistos[40]; int g_n = 0;
UINT g_bw = 0, g_bh = 0; LONG g_cw = 0, g_ch = 0;
DWORD g_proxima = 0;

// ---- quais shaders o jogo criou: os novos ou os originais que deviam ter sido trocados (imagem_crc.bin, do gerar.py)
struct Par { uint32_t crc, tipo; };
std::vector<Par> g_lista;
const char* const kTipos[] = {"pele", "roupa", "cabelo", "objetos", "chao", "estrada", "veiculos", "armas", "marcas", "troncos", "folhas", "halo"};
std::atomic<int> g_novos[12], g_velhos{0}; int g_dito = -1; DWORD g_dizer = 0;
using CriarFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
CriarFn o_criar = nullptr;
size_t Tamanho(const DWORD* t) {                // em DWORDs, ate o fim do shader
    size_t i = 1;
    while (t[i] != 0x0000FFFF && i < 65536) i += 1 + ((t[i] & 0xFFFF) == 0xFFFE ? (t[i] >> 16) & 0x7FFF : (t[i] >> 24) & 0x0F);
    return i + 1;
}
HRESULT STDMETHODCALLTYPE Criar(IDirect3DDevice9* d, const DWORD* t, IDirect3DPixelShader9** s) {
    if (t) {
        const uint32_t c = FCSE::Crc32(t, Tamanho(t) * 4);
        auto q = std::lower_bound(g_lista.begin(), g_lista.end(), c, [](const Par& a, uint32_t b) { return a.crc < b; });
        if (q != g_lista.end() && q->crc == c) { if (q->tipo < 12) g_novos[q->tipo]++; else g_velhos++; }
    }
    return o_criar(d, t, s);
}
void Vigiar(IDirect3DDevice9* d) {
    if (g_lista.empty() || o_criar) return;
    void** v = *reinterpret_cast<void***>(d) + 106; DWORD p;   // IDirect3DDevice9::CreatePixelShader
    if (!VirtualProtect(v, 4, PAGE_EXECUTE_READWRITE, &p)) { g_lista.clear(); return; }
    o_criar = reinterpret_cast<CriarFn>(*v);
    InterlockedExchangePointer(v, (void*)&Criar);
    VirtualProtect(v, 4, p, &p);
}
void Dizer() {
    DWORD t = GetTickCount(); if (!o_criar || (LONG)(t - g_dizer) < 0) return; g_dizer = t + 15000;
    int n = g_velhos; std::string s; char b[48];
    for (int i = 0; i < 12; i++) { n += g_novos[i]; snprintf(b, sizeof b, " %s %d", kTipos[i], (int)g_novos[i]); s += b; }
    if (n == g_dito) return; g_dito = n;
    FCSE::Logf("imagem: shaders novos criados:%s; originais que deviam ter sido trocados: %d", s.c_str(), (int)g_velhos);
}
void Alvos(IDirect3DDevice9* d) {
    if (g_n >= 40) return;
    IDirect3DSurface9* s = nullptr;
    if (FAILED(d->GetRenderTarget(0, &s)) || !s) return;
    D3DSURFACE_DESC x{}; s->GetDesc(&x); s->Release();
    for (int i = 0; i < g_n; i++) if (g_vistos[i].w == x.Width && g_vistos[i].h == x.Height && g_vistos[i].f == (UINT)x.Format && g_vistos[i].ms == (UINT)x.MultiSampleType) return;
    g_vistos[g_n++] = {x.Width, x.Height, (UINT)x.Format, (UINT)x.MultiSampleType};
    FCSE::Logf("imagem: alvo %ux%u formato %u suavizacao %u", x.Width, x.Height, (unsigned)x.Format, (unsigned)x.MultiSampleType);
}
void Conferir(IDirect3DDevice9* d) {
    IDirect3DSwapChain9* c = nullptr;
    if (FAILED(d->GetSwapChain(0, &c)) || !c) return;
    D3DPRESENT_PARAMETERS p{}; HRESULT r = c->GetPresentParameters(&p); c->Release();
    if (FAILED(r)) return;
    HWND h = p.hDeviceWindow;
    RECT q{};
    if (!h || !GetClientRect(h, &q)) return;
    if (p.BackBufferWidth != g_bw || p.BackBufferHeight != g_bh || q.right != g_cw || q.bottom != g_ch) {
        g_bw = p.BackBufferWidth; g_bh = p.BackBufferHeight; g_cw = q.right; g_ch = q.bottom;
        FCSE::Logf("imagem: jogo desenha %ux%u, janela %ldx%ld, %s", g_bw, g_bh, g_cw, g_ch, p.Windowed ? "em janela" : "tela cheia");
    }
}
HRESULT __fastcall Fim(void* self) {
    IDirect3DDevice9* d = *reinterpret_cast<IDirect3DDevice9**>(static_cast<uint8_t*>(self) + 0x38);
    if (d && d->TestCooperativeLevel() == D3D_OK) {
        Vigiar(d); Alvos(d); Dizer();
        DWORD t = GetTickCount();
        if ((LONG)(t - g_proxima) >= 0) { g_proxima = t + 1000; Conferir(d); }
    }
    return o_fim(self);
}
}
// ---- instalador dos shaders novos (pacote de JackAll/Vortex, que nao instalam shaders): o jogo so le shader do
// shadersobj.dat. Se existir plugins\imagem_shaders.bin, poe os shaders no fim do .dat e aponta o .fat para eles,
// guardando o .fat original em shadersobj.fat.vanilla (o mesmo que o montador do mod usa). Sem o .bin, nada.
namespace {
uint32_t Crc32(const uint8_t* p, size_t n, uint32_t c = 0) {
    c = ~c;
    for (size_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}
bool Ler(const std::wstring& f, std::vector<uint8_t>& v) {
    FILE* a = _wfopen(f.c_str(), L"rb"); if (!a) return false;
    fseek(a, 0, SEEK_END); long n = ftell(a); fseek(a, 0, SEEK_SET); v.resize(n > 0 ? n : 0);
    bool ok = n <= 0 || fread(v.data(), 1, v.size(), a) == v.size(); fclose(a); return ok;
}
bool Gravar(const std::wstring& f, const void* p, size_t n) {
    FILE* a = _wfopen(f.c_str(), L"wb"); if (!a) return false;
    bool ok = fwrite(p, 1, n, a) == n; fclose(a); return ok;
}
struct Marca { uint64_t vanilla; uint32_t pacote, fat; };
void InstalarShaders(const std::wstring& plugins) {
    std::vector<uint8_t> pk;
    if (!Ler(plugins + L"imagem_shaders.bin", pk)) return;
    if (pk.size() < 8 || memcmp(pk.data(), "EWSH", 4) != 0) { FCSE::Logf("imagem: imagem_shaders.bin invalido"); return; }
    std::wstring raiz = plugins.substr(0, plugins.size() - 1); raiz.resize(raiz.find_last_of(L'\\'));   // ...\bin
    raiz.resize(raiz.find_last_of(L'\\') + 1); const std::wstring D = raiz + L"Data_Win32\\";
    const std::wstring dat = D + L"shadersobj.dat", fat = D + L"shadersobj.fat", van = D + L"shadersobj.fat.vanilla", mk = D + L"shadersobj.ew";
    const uint32_t cpk = Crc32(pk.data(), pk.size());
    std::vector<uint8_t> atual; if (!Ler(fat, atual)) { FCSE::Logf("imagem: shadersobj.fat nao encontrado"); return; }
    Marca m{}; std::vector<uint8_t> mv;
    if (Ler(mk, mv) && mv.size() == sizeof m) memcpy(&m, mv.data(), sizeof m);
    if (m.vanilla && m.pacote == cpk && m.fat == Crc32(atual.data(), atual.size())) { FCSE::Logf("imagem: shaders novos ja instalados"); return; }
    WIN32_FILE_ATTRIBUTE_DATA at{}; if (!GetFileAttributesExW(dat.c_str(), GetFileExInfoStandard, &at)) return;
    const uint64_t tam = (uint64_t(at.nFileSizeHigh) << 32) | at.nFileSizeLow;
    std::vector<uint8_t> b;
    if (!Ler(van, b)) {                          // primeira vez: o que esta ai e o original
        if (!Gravar(van, atual.data(), atual.size())) { FCSE::Logf("imagem: sem permissao para gravar em Data_Win32"); return; }
        b = atual; m.vanilla = tam;
    }
    if (!m.vanilla) m.vanilla = 261706488;       // copia feita pelo montador do mod (Steam 1.03)
    if (tam < m.vanilla || b.size() < 16) { FCSE::Logf("imagem: shadersobj.dat diferente do esperado, shaders nao instalados"); return; }
    const uint32_t n = *reinterpret_cast<uint32_t*>(&b[12]);
    if (b.size() < 16 + 16ull * n) return;
    std::vector<std::pair<uint32_t, uint32_t>> onde(n);
    for (uint32_t i = 0; i < n; i++) onde[i] = {*reinterpret_cast<uint32_t*>(&b[16 + 16 * i]), 16 + 16 * i};
    std::sort(onde.begin(), onde.end());
    HANDLE h = CreateFileW(dat.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { FCSE::Logf("imagem: nao abriu o shadersobj.dat para gravar"); return; }
    LARGE_INTEGER z; z.QuadPart = (LONGLONG)m.vanilla; SetFilePointerEx(h, z, nullptr, FILE_BEGIN); SetEndOfFile(h);
    uint64_t pos = m.vanilla; size_t k = 8; uint32_t q = 0, faltou = 0; bool ok = true;
    const uint32_t total = *reinterpret_cast<uint32_t*>(&pk[4]);
    for (uint32_t r = 0; r < total && ok; r++) {
        if (k + 8 > pk.size()) { ok = false; break; }
        const uint32_t crc = *reinterpret_cast<uint32_t*>(&pk[k]), len = *reinterpret_cast<uint32_t*>(&pk[k + 4]); k += 8;
        if (k + len > pk.size()) { ok = false; break; }
        auto it = std::lower_bound(onde.begin(), onde.end(), std::make_pair(crc, 0u));
        if (it == onde.end() || it->first != crc || *reinterpret_cast<uint32_t*>(&b[it->second + 4]) != 0) { faltou++; k += len; continue; }
        DWORD w = 0; ok = WriteFile(h, &pk[k], len, &w, nullptr) && w == len; k += len;
        *reinterpret_cast<uint32_t*>(&b[it->second + 8]) = len | uint32_t(pos & 3) << 30;
        *reinterpret_cast<uint32_t*>(&b[it->second + 12]) = uint32_t(pos >> 2);
        pos += len; q++;
    }
    CloseHandle(h);
    if (!ok) { Gravar(fat, atual.data(), atual.size()); FCSE::Logf("imagem: falha ao gravar os shaders; nada mudou no .fat"); return; }
    if (!Gravar(fat, b.data(), b.size())) { FCSE::Logf("imagem: nao gravou o shadersobj.fat"); return; }
    m.pacote = cpk; m.fat = Crc32(b.data(), b.size()); Gravar(mk, &m, sizeof m);
    FCSE::Logf("imagem: %u shaders novos instalados no shadersobj (%u sem lugar)", q, faltou);
}
}
extern "C" __declspec(dllexport) bool FCSE_Load(const FCSE_PluginAPI* api) {
    if (api->apiVersion != FCSE_API_VERSION) return false;
    FCSE::ApiPointer() = api;
    wchar_t arq[MAX_PATH]{}; HMODULE eu = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&Fim, &eu);
    GetModuleFileNameW(eu, arq, MAX_PATH);
    std::wstring pasta(arq); pasta.resize(pasta.find_last_of(L'\\') + 1);
    InstalarShaders(pasta);
    {   // sky-overhaul.ini do mod (Night noise = 0) quando o jogador ainda nao tem um: o pacote de JackAll so instala em plugins
        std::wstring bin = pasta.substr(0, pasta.size() - 1); bin.resize(bin.find_last_of(L'\\') + 1);
        if (GetFileAttributesW((bin + L"sky-overhaul.ini").c_str()) == INVALID_FILE_ATTRIBUTES &&
            CopyFileW((pasta + L"sky-overhaul.ini").c_str(), (bin + L"sky-overhaul.ini").c_str(), TRUE))
            FCSE::Logf("imagem: sky-overhaul.ini do mod copiado para bin");
    }
    pasta += L"imagem_crc.bin";
    if (FILE* f = _wfopen(pasta.c_str(), L"rb")) { Par p; while (fread(&p, 8, 1, f) == 1) g_lista.push_back(p); fclose(f); }
    FCSE::Logf("imagem: %zu shaders na lista", g_lista.size());
    if (!g_fim) { api->Log("imagem: fim da cena nao encontrado"); return false; }
    return api->Hook((void*)g_fim.address(), (void*)&Fim, (void**)&o_fim);
}
