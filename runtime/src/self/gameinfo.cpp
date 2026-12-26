// Works out what game this is without being told: engine, engine version,
// scripting backend, graphics API and the exe's own product details.
#include "engines/factories.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/engine.hpp"
#include "loathe/files.hpp"
#include "loathe/game.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/paths.hpp"
#include "loathe/scan.hpp"
#include "loathe/util.hpp"

#include <windows.h>
#include <atomic>

#include <format>
#include <mutex>
#include <vector>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {
std::mutex g_mutex;
std::string g_engine;       // cached detect_engine()
std::string g_api;          // graphics API
bool g_api_confirmed = false;

bool file_exists(const fs::path& p)
{
    std::error_code ec;
    return fs::exists(p, ec);
}

fs::path exe_dir() { return paths::exe_path().parent_path(); }
std::wstring exe_stem() { return paths::exe_path().stem().wstring(); }

// True when the main exe holds this ASCII text anywhere in its data.
bool exe_has_string(const std::string& s)
{
    for (auto& m : scan::modules()) {
        if (!util::iequals(m.name, paths::exe_name())) continue;
        auto img = Image::open(m);
        return img && !img->find_string(s, false).empty();
    }
    return false;
}

std::vector<scan::Range> exe_data()
{
    for (auto& m : scan::modules()) {
        if (!util::iequals(m.name, paths::exe_name())) continue;
        auto img = Image::open(m);
        return img ? img->data() : std::vector<scan::Range>{};
    }
    return {};
}

// Wide text anywhere in the data, also in the middle of a longer string.
std::vector<uintptr_t> find_wide(const std::vector<scan::Range>& data, std::wstring_view text)
{
    scan::Pattern p;
    for (wchar_t c : text) {
        p.bytes.push_back(static_cast<uint8_t>(c));
        p.bytes.push_back(static_cast<uint8_t>(c >> 8));
    }
    return scan::find(p, data, 8);
}

std::string exe_find_prefixed(const std::string& prefix, size_t max_len = 48)
{
    for (auto& m : scan::modules()) {
        if (!util::iequals(m.name, paths::exe_name())) continue;
        auto img = Image::open(m);
        if (!img) return "";
        for (uintptr_t at : img->find_string(prefix, false)) {
            std::string out;
            for (size_t i = 0; i < max_len; i++) {
                char c = *reinterpret_cast<const char*>(at + i);
                if (c < 0x20 || c > 0x7E) break;
                out += c;
            }
            return out;
        }
    }
    return "";
}
}

std::string version_string(const fs::path& file, const wchar_t* key)
{
    wchar_t sys[MAX_PATH];
    UINT sl = GetSystemDirectoryW(sys, MAX_PATH);
    HMODULE vdll = sl ? LoadLibraryW((std::wstring(sys, sl) + L"\\version.dll").c_str()) : nullptr;
    if (!vdll) return "";
    using SizeFn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    using InfoFn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    using QueryFn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    auto size = reinterpret_cast<SizeFn>(GetProcAddress(vdll, "GetFileVersionInfoSizeW"));
    auto info = reinterpret_cast<InfoFn>(GetProcAddress(vdll, "GetFileVersionInfoW"));
    auto query = reinterpret_cast<QueryFn>(GetProcAddress(vdll, "VerQueryValueW"));
    if (!size || !info || !query) return "";
    DWORD h = 0, n = size(file.c_str(), &h);
    if (!n) return "";
    std::vector<uint8_t> buf(n);
    if (!info(file.c_str(), 0, n, buf.data())) return "";
    if (!key) {
        VS_FIXEDFILEINFO* fi = nullptr;
        UINT len = 0;
        if (!query(buf.data(), L"\\", (void**)&fi, &len) || !fi) return "";
        return std::format("{}.{}.{}.{}", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS),
                           LOWORD(fi->dwFileVersionLS));
    }
    struct Lang { WORD lang, cp; }* langs = nullptr;
    UINT ln = 0;
    std::vector<std::wstring> blocks;
    if (query(buf.data(), L"\\VarFileInfo\\Translation", (void**)&langs, &ln) && langs)
        for (UINT i = 0; i < ln / sizeof(Lang); i++) blocks.push_back(std::format(L"{:04x}{:04x}", langs[i].lang, langs[i].cp));
    blocks.push_back(L"040904b0");
    blocks.push_back(L"040904e4");
    for (auto& b : blocks) {
        wchar_t* v = nullptr;
        UINT vl = 0;
        if (query(buf.data(), (L"\\StringFileInfo\\" + b + L"\\" + key).c_str(), (void**)&v, &vl) && v && vl)
            return util::trim(util::narrow(std::wstring_view(v, wcsnlen(v, vl))));
    }
    return "";
}

// Read from the loaded exe when the game ships no Build.version.
std::string unreal_release_in(const std::vector<scan::Range>& data)
{
    for (wchar_t major : { L'4', L'5' }) {
        const std::wstring prefix = std::wstring(L"++UE") + major + L"+Release-";
        for (uintptr_t at : find_wide(data, prefix)) {
            std::string text;  // "4.25", from "4.25Plus"
            for (size_t i = 0; i < 6; i++) {
                wchar_t c = 0;
                if (!mem::read(at + (prefix.size() + i) * sizeof(wchar_t), &c, sizeof c)) break;
                if (!(c >= L'0' && c <= L'9') && c != L'.') break;
                text += static_cast<char>(c);
            }
            if (text.size() > 2 && text[0] == major && text[1] == '.' && text.find('.', 2) == std::string::npos) return text;
        }
    }
    return {};
}

bool unreal3_in(const std::vector<scan::Range>& data)
{
    return !find_wide(data, L"UnrealEngine3").empty() && !find_wide(data, L"Hardcoded name '%s'").empty() &&
           find_wide(data, L"++UE4+").empty() && find_wide(data, L"++UE5+").empty();
}

namespace {
std::string version_from_file()
{
    auto file = exe_dir().parent_path().parent_path().parent_path() / L"Engine/Build/Build.version";
    std::error_code ec;
    if (fs::file_size(file, ec) > 65536 || ec) return {};
    auto text = files::read(file);
    if (!text) return {};
    auto build = files::parse_relaxed(*text);
    if (!build || !build->is_object()) return {};
    for (auto key : { "MajorVersion", "MinorVersion", "PatchVersion" }) {
        if (!build->contains(key) || !build->at(key).is_number_unsigned() ||
            build->at(key).get<unsigned long long>() > 999) return {};
    }
    auto major = build->at("MajorVersion").get<int>();
    if (major != 4 && major != 5) return {};
    return std::format("{}.{}.{}", major, build->at("MinorVersion").get<int>(), build->at("PatchVersion").get<int>());
}
}

std::string unreal_build_version()
{
    if (auto v = version_from_file(); !v.empty()) return v;
    static const std::string from_exe = unreal_release_in(exe_data());  // one scan of the exe
    return from_exe;
}

std::string detect_engine()
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_engine.empty()) return g_engine;
    }
    std::string e = "native";
    fs::path dir = exe_dir();
    fs::path data = dir / (exe_stem() + L"_Data");
    std::string exe = util::lower(paths::exe_name());
    std::string path = util::lower(util::narrow(paths::exe_path().wstring()));
    if (file_exists(dir / L"GameAssembly.dll")) e = "unity-il2cpp";
    else if (file_exists(dir / L"UnityPlayer.dll") || file_exists(data / L"Managed") || file_exists(dir / L"MonoBleedingEdge")) e = "unity-mono";
    else if (path.find("\\binaries\\win64\\") != std::string::npos || path.find("\\binaries\\win32\\") != std::string::npos ||
             exe.find("-shipping.exe") != std::string::npos || exe.find("-win64-") != std::string::npos) {
        std::string pv = version_string(paths::exe_path(), L"ProductVersion");  // "++UE5+Release-5.3-CL-..."
        auto version = unreal_build_version();
        if (!version.empty()) e = version.front() == '4' ? "ue4" : "ue5";
        else if (pv.find("UE4") != std::string::npos || pv.find("Release-4.") != std::string::npos) e = "ue4";
        else if ((path.find("\\binaries\\win64\\") != std::string::npos || path.find("\\binaries\\win32\\") != std::string::npos) && unreal3_in(exe_data())) e = "ue3";
        else if (pv.find("UE3") != std::string::npos || (path.find("\\binaries\\win32\\") != std::string::npos && (pv.empty() || file_exists(dir.parent_path().parent_path() / L"Engine/Config/Xenon")))) e = "ue3";
        else e = "ue5";
    } else if (file_exists(dir / (exe_stem() + L".pck")) || exe_has_string("Godot Engine")) {
        e = "godot";
    } else if (file_exists(dir / (exe_stem() + L".runtimeconfig.json")) || file_exists(dir / L"coreclr.dll") || file_exists(dir / L"hostfxr.dll")) {
        e = "dotnet";
    }
    std::lock_guard lock(g_mutex);
    g_engine = e;
    return e;
}

namespace {
std::atomic<bool> g_own_d3d11{ false };
}
void own_d3d11() { g_own_d3d11 = true; }

std::string graphics()
{
    std::lock_guard lock(g_mutex);
    if (g_api_confirmed) return g_api;
    // Not confirmed by the overlay yet: guess from what is loaded. Order matters,
    // since D3D12 and Vulkan games often also load d3d11 or opengl32 for other reasons.
    if (GetModuleHandleW(L"d3d12.dll")) return "dx12";
    if (GetModuleHandleW(L"vulkan-1.dll")) return "vulkan";
    if (!g_own_d3d11 && GetModuleHandleW(L"d3d11.dll")) return "dx11";
    if (GetModuleHandleW(L"d3d9.dll")) return "dx9";
    if (GetModuleHandleW(L"opengl32.dll")) return "opengl";
    return "";
}

void set_graphics(const std::string& api, bool confirmed)
{
    std::lock_guard lock(g_mutex);
    if (g_api_confirmed && !confirmed) return;
    g_api = api;
    g_api_confirmed = confirmed;
}

namespace {
// Unity writes "company\nproduct" into <exe>_Data/app.info. Reliable for Mono and IL2CPP alike.
std::pair<std::string, std::string> unity_app_info()
{
    auto text = files::read(exe_dir() / (exe_stem() + L"_Data") / L"app.info");
    if (!text) return {};
    auto lines = util::split(*text, '\n');
    auto line = [&](size_t i) { return i < lines.size() ? util::trim(lines[i]) : std::string(); };
    return { line(0), line(1) };
}

// Asked once the engine can answer, then kept: the game's version and name do not change while it runs.
json runtime_info()
{
    static std::mutex m;
    static json cached;
    std::lock_guard lock(m);
    if (!cached.is_null()) return cached;
    for (const char* id : { "unity", "dotnet", "unreal", "godot" }) {
        Engine* e = engines::get(id);
        if (!e || !e->ready()) continue;
        json r = e->info();
        if (!r.is_object()) continue;
        cached = r;
        std::string api = r.value("graphics", "");
        if (!api.empty()) set_graphics(api, true);
        break;
    }
    return cached.is_null() ? json::object() : cached;
}
}

bool engine_reported()
{
    Engine* e = engines::primary();
    return e && (e->id() == "native" || (e->ready() && !runtime_info().empty()));
}

// Anti-cheat files games ship with. Only their names are looked at; nothing is opened or changed.
std::vector<std::string> anticheat_in(const fs::path& exe_folder)
{
    static constexpr std::pair<const wchar_t*, const char*> kKnown[] = {
        { L"EasyAntiCheat", "Easy Anti-Cheat" }, { L"EasyAntiCheat_EOS_Setup.exe", "Easy Anti-Cheat" },
        { L"start_protected_game.exe", "Easy Anti-Cheat" }, { L"BattlEye", "BattlEye" }, { L"EAAntiCheat.GameServiceLauncher.exe", "EA AntiCheat" },
        { L"GameGuard", "nProtect GameGuard" }, { L"XignCode", "XIGNCODE3" }, { L"pbsvc.exe", "PunkBuster" } };
    std::vector<std::string> out;
    fs::path dir = exe_folder;
    bool from_binaries = false;
    for (int up = 0; up < 4; up++) {
        for (auto& [file, name] : kKnown)
            if (file_exists(dir / file) && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
        // Unreal and others keep the exe a few folders down: Game/Project/Binaries/Win64.
        const std::string leaf = util::lower(util::narrow(dir.filename().wstring()));
        const bool sub = leaf == "bin" || leaf == "binaries" || leaf == "win64" || leaf == "win32" || leaf == "x64" || leaf == "x86";
        if (!sub && !from_binaries) break;
        from_binaries = leaf == "binaries";
        dir = dir.parent_path();
    }
    return out;
}

// Looked up once, and said once in the log. It warns and never blocks.
const std::vector<std::string>& anticheat()
{
    static const std::vector<std::string> found = [] {
        auto names = anticheat_in(exe_dir());
        std::string list;
        for (auto& n : names) list += (list.empty() ? "" : ", ") + n;
        if (!names.empty())
            log::warn("Runtime", "{} found next to the game. Playing online with Seer can get your account banned. Using it is your choice.", list);
        return names;
    }();
    return found;
}

json game_info()
{
    auto& m = detail::mod();
    const GameInfo* g = current_game();
    std::string engine = detect_engine();
    std::string engine_version;
    fs::path dir = exe_dir();
    if (engine.rfind("unity", 0) == 0) {
        engine_version = version_string(dir / L"UnityPlayer.dll", L"ProductVersion");
        if (engine_version.empty()) engine_version = version_string(dir / L"UnityPlayer.dll", nullptr);
    } else if (engine.rfind("ue", 0) == 0) {
        std::string pv = version_string(paths::exe_path(), L"ProductVersion");
        auto r = pv.find("Release-");
        engine_version = unreal_build_version();
        if (engine_version.empty() && r != std::string::npos)
            engine_version = pv.substr(r + 8, pv.find('-', r + 8) - r - 8);
    } else if (engine == "godot") {
        engine_version = exe_find_prefixed("Godot Engine v");
        if (engine_version.rfind("Godot Engine v", 0) == 0) engine_version = engine_version.substr(14);
    }
    static const std::map<std::string, std::string> kEngineNames = {
        { "unity-mono", "Unity (Mono)" }, { "unity-il2cpp", "Unity (IL2CPP)" }, { "ue3", "Unreal Engine 3" }, { "ue4", "Unreal Engine 4" },
        { "ue5", "Unreal Engine 5" }, { "godot", "Godot" }, { "dotnet", ".NET (C#)" },
        { "native", "Custom or unknown engine" } };
    static const std::map<std::string, std::string> kApiNames = {
        { "dx11", "DirectX 11" }, { "dx12", "DirectX 12" }, { "vulkan", "Vulkan" }, { "opengl", "OpenGL" }, { "dx9", "DirectX 9" } };
    json rt = runtime_info();
    std::string product = version_string(paths::exe_path(), L"ProductName");
    std::string company = version_string(paths::exe_path(), L"CompanyName");
    std::string version = version_string(paths::exe_path(), L"ProductVersion");
    std::string version_from = version.empty() ? "" : "the exe's file details";
    if (engine.rfind("unity", 0) == 0) {
        // Unity games carry Unity's own details in the exe. They say nothing about the game.
        auto [co, pr] = unity_app_info();
        product = pr;
        company = co;
        version.clear();
        version_from.clear();
    }
    if (!rt.value("product", "").empty()) product = rt.value("product", "");
    if (!rt.value("company", "").empty()) company = rt.value("company", "");
    if (!rt.value("version", "").empty()) {
        version = rt.value("version", "");
        version_from = rt.value("versionFrom", "");
    }
    std::string api = graphics();
    bool confirmed;
    {
        std::lock_guard lock(g_mutex);
        confirmed = g_api_confirmed;
    }
    auto name_of = [](const auto& map, const std::string& k) { auto it = map.find(k); return it != map.end() ? it->second : k; };
    return {
        { "anticheat", anticheat() },
        { "display", !product.empty() && m.detected ? product : g ? g->display : paths::exe_name() },
        { "id", g ? g->id : "" },
        { "listed", !m.detected },
        { "universal", m.universal },
        { "exe", paths::exe_name() },
        { "folder", util::narrow(dir.wstring()) },
        { "product", product },
        { "company", company },
        { "version", version },
        { "versionFrom", version_from },
        { "build", detail::game_build() },
        { "engine", engine },
        { "engineName", name_of(kEngineNames, engine) },
        { "engineVersion", engine_version },
        { "scripting", engine == "unity-mono" ? "Mono (C#)" : engine == "unity-il2cpp" ? "IL2CPP (C# compiled to C++)" :
                       engine.rfind("ue", 0) == 0 ? "C++ and Blueprints" :
                       engine == "godot" ? (engines::has_dotnet() ? "C# (.NET) and GDScript" : "GDScript") :
                       engine == "dotnet" ? "C# (.NET)" : "" },
        { "graphics", api },
        { "graphicsName", api.empty() ? "Not detected yet" : name_of(kApiNames, api) },
        { "graphicsConfirmed", confirmed },
#if defined(_WIN64)
        { "arch", "x64" },
#else
        { "arch", "x86" },
#endif
    };
}

}
