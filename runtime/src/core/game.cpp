#include "loathe/game.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"
#include "self/self.hpp"

#include <windows.h>

#include <format>
#include <mutex>

namespace loathe {

namespace {
struct Callback
{
    std::string game;
    GameFn ready, shutdown;
};
std::vector<Callback>& callbacks()
{
    static std::vector<Callback> v;
    return v;
}
std::mutex g_emit_mutex;
std::function<void(const std::string&, const json&)> g_emit;
}

GameCallbacks::GameCallbacks(const char* game_id, GameFn on_ready, GameFn on_shutdown)
{
    callbacks().push_back({ game_id ? game_id : "", on_ready, on_shutdown });
}

const GameInfo* current_game()
{
    auto& m = detail::mod();
    return m.game >= 0 && m.game < (int)m.games.size() ? &m.games[m.game] : nullptr;
}

std::vector<GameInfo> known_games() { return detail::mod().games; }

namespace detail {

ModConfig& mod()
{
    static ModConfig m;
    return m;
}

void run_ready(const std::string& game_id)
{
    for (auto& c : callbacks()) {
        if (!c.ready || (!c.game.empty() && c.game != game_id && c.game != "*")) continue;
        try {
            c.ready();
        } catch (const std::exception& e) {
            log::error("Game", "A ready callback for {} threw: {}", c.game, e.what());
        }
    }
}

void run_shutdown(const std::string& game_id)
{
    for (auto& c : callbacks())
        if (c.shutdown && (c.game.empty() || c.game == game_id || c.game == "*")) c.shutdown();
}

std::string game_build()
{
    static std::string cached;
    if (!cached.empty()) return cached;
    std::wstring exe = paths::exe_path().wstring();
    std::string ver;
    // Load the real version.dll by full path. This DLL may itself be named version.dll.
    wchar_t sys[MAX_PATH];
    UINT sl = GetSystemDirectoryW(sys, MAX_PATH);
    HMODULE vdll = sl ? LoadLibraryW((std::wstring(sys, sl) + L"\\version.dll").c_str()) : nullptr;
    using SizeFn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    using InfoFn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    using QueryFn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    auto GetFileVersionInfoSizeW = vdll ? reinterpret_cast<SizeFn>(GetProcAddress(vdll, "GetFileVersionInfoSizeW")) : nullptr;
    auto GetFileVersionInfoW = vdll ? reinterpret_cast<InfoFn>(GetProcAddress(vdll, "GetFileVersionInfoW")) : nullptr;
    auto VerQueryValueW = vdll ? reinterpret_cast<QueryFn>(GetProcAddress(vdll, "VerQueryValueW")) : nullptr;
    DWORD h = 0, n = (GetFileVersionInfoSizeW && GetFileVersionInfoW && VerQueryValueW) ? GetFileVersionInfoSizeW(exe.c_str(), &h) : 0;
    if (n) {
        std::vector<uint8_t> buf(n);
        VS_FIXEDFILEINFO* fi = nullptr;
        UINT len = 0;
        if (GetFileVersionInfoW(exe.c_str(), 0, n, buf.data()) && VerQueryValueW(buf.data(), L"\\", (void**)&fi, &len) && fi)
            ver = std::format("{}.{}.{}.{}", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS),
                              LOWORD(fi->dwFileVersionLS));
    }
    auto base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    cached = std::format("{}{}pe-{:08X}", ver, ver.empty() ? "" : " ", nt->FileHeader.TimeDateStamp);
    // A Unity update can leave the exe alone and change only the game's code.
    if (auto code = self::code_stamp(paths::exe_path()); !code.empty()) cached += " " + code;
    return cached;
}

std::optional<std::string> resource(const std::string& name)
{
    HMODULE self = static_cast<HMODULE>(paths::self());
    std::wstring w = util::widen(name);
    HRSRC r = FindResourceW(self, w.c_str(), MAKEINTRESOURCEW(10));  // RT_RCDATA
    if (!r) return std::nullopt;
    HGLOBAL g = LoadResource(self, r);
    DWORD size = SizeofResource(self, r);
    const void* data = g ? LockResource(g) : nullptr;
    if (!data) return std::nullopt;
    return std::string(static_cast<const char*>(data), size);
}

void emit(const std::string& event, const json& data)
{
    std::function<void(const std::string&, const json&)> fn;
    {
        std::lock_guard lock(g_emit_mutex);
        fn = g_emit;
    }
    if (fn) fn(event, data);
}

void set_emitter(std::function<void(const std::string&, const json&)> fn)
{
    std::lock_guard lock(g_emit_mutex);
    g_emit = std::move(fn);
}

}
}
