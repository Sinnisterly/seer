// Compiled once per mod DLL (see loathe_add_mod). Holds DllMain, the proxy export
// table and the list of games this mod supports. Keep DllMain tiny: it only
// loads the real system DLL, checks the exe and starts the worker thread.
#include "core/internal.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <cwchar>

extern "C" {
// Filled in DllMain. The generated jump stubs read from it.
#define LOATHE_PROXY_EXPORT(i, name) +1
void* loathe_proxy_table[0
#include "proxy_table.inc"
];
#undef LOATHE_PROXY_EXPORT
}

namespace {

const char* const kExportNames[] = {
#define LOATHE_PROXY_EXPORT(i, name) name,
#include "proxy_table.inc"
#undef LOATHE_PROXY_EXPORT
};

// Anything the real DLL does not have lands here and fails politely.
extern "C" uintptr_t loathe_proxy_missing()
{
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

// The System32 DLL we stand in for. A multi-name build uses its own file name,
// so version.dll renamed to winmm.dll forwards to the real winmm.dll.
const wchar_t* real_name(HMODULE self)
{
#if LOATHE_PROXY_ANY
    static wchar_t name[64];
    static const wchar_t* const kKnown[] = { L"version.dll", L"winmm.dll", L"dinput8.dll", L"dxgi.dll", L"d3d9.dll" };
    wchar_t file[MAX_PATH];
    DWORD n = GetModuleFileNameW(self, file, MAX_PATH);
    if (n && n < MAX_PATH) {
        const wchar_t* base = wcsrchr(file, L'\\');
        base = base ? base + 1 : file;
        for (auto* k : kKnown)
            if (_wcsicmp(base, k) == 0) {
                wcscpy_s(name, k);
                return name;
            }
    }
#else
    (void)self;
#endif
    return LOATHE_PROXY_DLL;
}

void bind_real(HMODULE self)
{
    for (auto& p : loathe_proxy_table) p = reinterpret_cast<void*>(&loathe_proxy_missing);
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (n == 0 || n + 20 >= MAX_PATH) return;
    wcscat_s(path, MAX_PATH, L"\\");
    wcscat_s(path, MAX_PATH, real_name(self));
    HMODULE real = LoadLibraryW(path);
    if (!real) return;
    for (size_t i = 0; i < sizeof(kExportNames) / sizeof(kExportNames[0]); i++)
        if (FARPROC f = GetProcAddress(real, kExportNames[i])) loathe_proxy_table[i] = reinterpret_cast<void*>(f);
}

void register_games()
{
    auto& m = loathe::detail::mod();
    m.mod_name = LOATHE_MOD_NAME;
    m.dashboard = LOATHE_HAS_DASHBOARD;
    m.managed = LOATHE_HAS_MANAGED;
    m.universal = LOATHE_ANY_GAME;
#define LOATHE_GAME(idx, id, display, engine, exes) \
    m.games.push_back({ id, display, engine, loathe::util::split(exes, '|') });
#include "games_registry.inc"
#undef LOATHE_GAME
}

// Which game is this? LOATHE_FORCE_GAME=<id> overrides the exe check (for testing).
int pick_game()
{
    auto& games = loathe::detail::mod().games;
    wchar_t force[128];
    if (DWORD n = GetEnvironmentVariableW(L"LOATHE_FORCE_GAME", force, 128); n && n < 128) {
        std::string id = loathe::util::narrow(force);
        for (size_t i = 0; i < games.size(); i++)
            if (games[i].id == id) return (int)i;
    }
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return -1;
    const wchar_t* name = wcsrchr(exe, L'\\');
    std::string file = loathe::util::narrow(name ? name + 1 : exe);
    for (size_t i = 0; i < games.size(); i++)
        for (auto& e : games[i].exes)
            if (loathe::util::iequals(e, file)) return (int)i;
#if LOATHE_ANY_GAME
    if (loathe::detail::player()) return -1;
    // Universal build: any other exe gets a profile made from its name. The engine
    // is detected later on the worker thread. Helper processes only forward.
    static const char* const kSkip[] = { "unitycrashhandler", "crashreportclient", "crashpad_handler", "unrealcefsubprocess",
                                         "epicwebhelper", "steamerrorreporter", "easyanticheat", "battleye", "beservice",
                                         "launcher", "setup", "unins", "vc_redist", "dxsetup", "cefsharp" };
    std::string lower = loathe::util::lower(file);
    for (auto* s : kSkip)
        if (lower.find(s) != std::string::npos) return -1;
    std::string stem = file.size() > 4 && loathe::util::iequals(file.substr(file.size() - 4), ".exe") ? file.substr(0, file.size() - 4) : file;
    std::string id;
    for (char c : loathe::util::lower(stem)) id += isalnum((unsigned char)c) ? c : '-';
    games.push_back({ id.empty() ? "game" : id, stem, "detect", { file } });
    loathe::detail::mod().detected = true;
    return (int)games.size() - 1;
#else
    return -1;
#endif
}

}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        bind_real(module);
        register_games();
        auto& m = loathe::detail::mod();
        // An exported menu only runs in the game it was made for.
        const auto pack = loathe::detail::load_pack(module);
        // A damaged export must not turn into the full build in a player's game.
        if (pack == loathe::detail::Pack::Damaged) return TRUE;
        if (pack == loathe::detail::Pack::Loaded) {
            const auto& g = m.pack["game"];
            // value() throws on a wrong type, and nothing here can catch it.
            const auto text = [](const loathe::json& o, const char* key, const char* other) {
                return o.is_object() && o.contains(key) && o[key].is_string() ? o[key].get<std::string>() : std::string(other);
            };
            std::vector<std::string> exes;
            if (g.contains("exes") && g["exes"].is_array())
                for (auto& e : g["exes"])
                    if (e.is_string()) exes.push_back(e.get<std::string>());
            m.games = { { text(g, "id", "game"), text(g, "display", "Game"), text(g, "engine", "detect"), exes } };
            m.dashboard = false;
            m.universal = false;
            const auto& menu = m.pack.contains("menu") ? m.pack["menu"] : loathe::json();
            m.mod_name = text(menu, "title", "Mod menu");
        }
        m.game = pick_game();
        // Unknown exe (launcher, crash reporter): just forward the exports.
        if (m.game >= 0) {
            // Threads and hooks run inside this DLL, so a FreeLibrary must not unmap it.
            HMODULE pinned = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&register_games), &pinned);
            loathe::detail::attach(module);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        if (loathe::detail::mod().game >= 0) loathe::detail::detach(reserved != nullptr);
    }
    return TRUE;
}
