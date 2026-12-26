// Standalone menu exports. The dashboard's Export button copies this DLL and appends a
// "pack": the menu, the features and the offsets, as JSON. A DLL that finds a pack at
// its end runs in player mode: no dashboard, no files of its own besides the log, the
// settings and the player's choices, and only inside the game it was exported for.
//
// Layout at the end of the file:  <json bytes> <8-byte little-endian length> "SEERPAK1"
// Windows ignores data after the last section, so the DLL loads exactly as before.
#include "core/internal.hpp"
#include "loathe/features.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/script.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "self/code.hpp"
#include "self/look.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <set>

namespace loathe::detail {

namespace {
constexpr char kMagic[8] = { 'S', 'E', 'E', 'R', 'P', 'A', 'K', '1' };
constexpr uint64_t kMaxPack = 32ull << 20;  // pictures and fonts take the most; anything bigger is not ours
const char* kCredit = "Made with Seer";

std::wstring module_file(HMODULE m)
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(m, buf, MAX_PATH * 2);
    return n && n < MAX_PATH * 2 ? std::wstring(buf, n) : std::wstring();
}

bool read_at(HANDLE f, uint64_t at, void* out, DWORD n)
{
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)at;
    DWORD got = 0;
    return SetFilePointerEx(f, li, nullptr, FILE_BEGIN) && ReadFile(f, out, n, &got, nullptr) && got == n;
}

// Size of the file without a pack, and the pack text when there is one.
uint64_t split(const std::string& bytes, std::string* pack)
{
    if (bytes.size() < 16 || std::memcmp(bytes.data() + bytes.size() - 8, kMagic, 8) != 0) return bytes.size();
    uint64_t len = 0;
    std::memcpy(&len, bytes.data() + bytes.size() - 16, 8);
    if (len > kMaxPack || len > bytes.size() - 16) return bytes.size();
    uint64_t body = bytes.size() - 16 - len;
    if (pack) *pack = bytes.substr(body, len);
    return body;
}
}

// Called from DllMain: kernel32 file reads only, no LoadLibrary.
Pack load_pack(void* self)
{
    std::wstring path = module_file(static_cast<HMODULE>(self));
    if (path.empty()) return Pack::None;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return Pack::None;
    Pack found = Pack::None;
    LARGE_INTEGER size{};
    char tail[16];
    if (GetFileSizeEx(f, &size) && size.QuadPart >= 16 && read_at(f, size.QuadPart - 16, tail, 16) && std::memcmp(tail + 8, kMagic, 8) == 0) {
        found = Pack::Damaged;
        uint64_t len = 0;
        std::memcpy(&len, tail, 8);
        if (len > 0 && len <= kMaxPack && len <= (uint64_t)size.QuadPart - 16) {
            std::string text(len, '\0');
            if (read_at(f, size.QuadPart - 16 - len, text.data(), (DWORD)len)) {
                json p = json::parse(text, nullptr, false);
                if (p.is_object() && p.contains("format") && p["format"] == 1 && p.contains("game") && p["game"].is_object()) {
                    mod().pack = std::move(p);
                    found = Pack::Loaded;
                }
            }
        }
    }
    CloseHandle(f);
    return found;
}

bool player() { return mod().pack.is_object(); }

const json& pack_section(const char* name)
{
    static const json empty;
    const json& p = mod().pack;
    return p.is_object() && p.contains(name) ? p[name] : empty;
}

std::string credit() { return player() ? mod().pack.value("credit", std::string(kCredit)) : std::string(); }

std::string export_file_name()
{
    std::wstring p = module_file(static_cast<HMODULE>(paths::self()));
    auto slash = p.find_last_of(L"\\/");
    return util::lower(util::narrow(slash == std::wstring::npos ? p : p.substr(slash + 1)));  // proxy names are lower case
}

json portable_features(std::vector<std::string>* left_out)
{
    json out = json::array();
    const auto modules = scan::modules();
    for (auto f : features::list_json()) {
        const json t = f.value("target", json::object());
        const std::string engine = t.value("engine", "native");
        if ((engine.empty() || engine == "native") && t.value("type", "target") == "address") {
            const uintptr_t at = (uintptr_t)util::parse_hex(t.value("address", "")).value_or(0);
            auto m = std::find_if(modules.begin(), modules.end(), [&](auto& x) { return at >= x.base && at < x.base + x.size; });
            if (m == modules.end()) {
                if (left_out) left_out->push_back(f.value("name", "?"));
                continue;
            }
            f["target"].erase("address");
            f["target"]["type"] = "module";
            f["target"]["module"] = m->name;
            f["target"]["rva"] = util::hex(at - m->base);
        }
        out.push_back(f);
    }
    return out;
}

json make_pack(json layout, const json& features, const json& offsets)
{
    // A row whose feature stays behind would only say that it was deleted.
    std::set<std::string> here;
    for (auto& f : features) here.insert(f.value("id", ""));
    for (auto& tab : layout["tabs"]) {
        json items = json::array();
        for (auto& it : tab["items"])
            if ((it["type"] != "feature" || here.count(it.value("id", ""))) && (it["type"] != "grid" || here.count(it.value("feature", ""))))
                items.push_back(it);
        tab["items"] = items;
    }
    const GameInfo* g = current_game();
    return { { "format", 1 }, { "seer", LOATHE_SDK_VERSION_STR }, { "made", util::now_stamp() },
             { "game", { { "id", g->id }, { "display", g->display }, { "engine", g->engine }, { "exes", json::array({ paths::exe_name() }) }, { "build", game_build() } } },
             { "menu", layout }, { "features", features }, { "offsets", offsets } };
}

// The bytes of this DLL with the current menu, features and offsets packed on the end.
std::string build_export(std::string& why)
{
    if (player()) { why = "this is already an exported menu"; return {}; }
    const GameInfo* g = current_game();
    if (!g) { why = "no game is attached"; return {}; }

    std::wstring path = module_file(static_cast<HMODULE>(paths::self()));
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) { why = "could not read this DLL from disk"; return {}; }
    LARGE_INTEGER size{};
    std::string bytes;
    if (GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart < (256ll << 20)) {
        bytes.resize((size_t)size.QuadPart);
        if (!read_at(f, 0, bytes.data(), (DWORD)bytes.size())) bytes.clear();
    }
    CloseHandle(f);
    if (bytes.size() < 2 || bytes[0] != 'M' || bytes[1] != 'Z') { why = "could not read this DLL from disk"; return {}; }
    bytes.resize(split(bytes, nullptr));
    code::strip_helper(bytes);  // the C# reader stays in Seer and never travels with a menu

    json layout = menu::layout();
    layout["enabled"] = true;
    script::keep_on(layout);  // only scripts this player turned on go to other players
    // Features start off for the player. Their own choices are kept in seer_player.json.
    json feats = json::array();
    for (auto f2 : portable_features()) {
        f2.erase("available");
        f2.erase("reason");
        f2["enabled"] = false;
        feats.push_back(f2);
    }
    if (feats.empty()) { why = "there are no features that would work on another PC yet"; return {}; }
    std::string exe = paths::exe_name();
    json p = make_pack(layout, feats, targets::document());
    p["credit"] = kCredit;
    p["files"] = self::files_packed(layout);
    std::string text = p.dump();
    uint64_t len = text.size();
    bytes += text;
    bytes.append(reinterpret_cast<const char*>(&len), 8);
    bytes.append(kMagic, 8);
    log::info("Export", "Exported \"{}\" with {} feature{} for {} ({} KB)", layout.value("title", "Mod menu"), feats.size(), feats.size() == 1 ? "" : "s", exe, bytes.size() / 1024);
    return bytes;
}

}
