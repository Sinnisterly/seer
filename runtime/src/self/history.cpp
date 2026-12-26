// Game records: one small JSON file per game in %AppData%\Seer\games, so Seer can
// say it has seen a game before and what changed since. Nothing leaves the PC.
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>
#include <mutex>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {
std::mutex g_mutex;  // guards the record file and g_history
json g_history;      // what this session found, once it has compared

std::string name_of(const fs::path& p) { return util::narrow(p.filename().wstring()); }

// The managed DLLs that are not the game's: the same list as NotGame in managed/LoatheBridge/Discover.cs.
bool game_dll(const std::string& name)
{
    static const char* kNotGame[] = {
        "mscorlib", "System", "Mono.", "Unity", "netstandard", "0Harmony", "LoatheBridge", "Microsoft.", "Newtonsoft",
        "DOTween", "I18N", "mcs", "Boo.", "nunit", "HarmonyX", "BepInEx", "MelonLoader", "MelonStartScreen", "Il2CppInterop", "MonoMod",
        "Mono.Cecil", "Godot", "WindowsBase", "Sentry", "FMOD", "Steamworks.NET", "Facepunch"
    };
    const std::string n = util::lower(name);
    for (auto* prefix : kNotGame)
        if (n.starts_with(util::lower(prefix))) return false;
    return n.find("steamworks") == std::string::npos;
}

std::string head(const fs::path& file, size_t max)
{
    std::ifstream in(file, std::ios::binary);
    std::string data(max, '\0');
    in.read(data.data(), (std::streamsize)max);
    data.resize((size_t)in.gcount());
    return data;
}

uint64_t number(std::string_view f, size_t at, size_t bytes)  // little-endian; 0 past the end
{
    uint64_t v = 0;
    if (at <= f.size() && bytes <= f.size() - at) std::memcpy(&v, f.data() + at, bytes);
    return v;
}

// Native files are told apart by size and build stamp, data files by size and their first 1 MB.
// "" when the file cannot be read, so it is never compared.
std::string size_and_stamp(const fs::path& file, bool data)
{
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) return {};
    const std::string start = head(file, data ? size_t(1) << 20 : size_t(4096));
    if (start.empty() && size) return {};
    if (!data) return std::format("{}-{:08x}", size, pe_stamp(file));
    uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (unsigned char c : start) hash = (hash ^ c) * 1099511628211ull;
    return std::format("{}-{:016x}", size, hash);
}

// Every game DLL in one folder, by module ID. Native DLLs have none.
void add_managed(json& out, const fs::path& dir, bool skip_native)
{
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = name_of(it->path());
        if (!util::iequals(util::narrow(it->path().extension().wstring()), ".dll") || !game_dll(name)) continue;
        auto bytes = files::read(it->path());
        std::string id = bytes ? module_id(*bytes) : "";
        if (!id.empty()) out[name] = id;
        else if (!skip_native || !bytes) out[name] = size_and_stamp(it->path(), false);
    }
}

std::string utc_now()
{
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_s(&tm, &t);
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

fs::path games_dir()
{
    // The tests point this elsewhere so they never touch a real record.
    wchar_t over[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"SEER_GAMES_DIR", over, MAX_PATH);
    if (n && n < MAX_PATH) return over;
    PWSTR appdata = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) dir = fs::path(appdata) / L"Seer" / L"games";
    CoTaskMemFree(appdata);
    return dir;
}

fs::path record_path()
{
    const fs::path dir = games_dir();
    return dir.empty() ? dir : dir / util::widen(record_name(paths::exe_path()));
}
}

fs::path install_folder(const fs::path& exe)
{
    auto is = [](const fs::path& p, const char* name) { return util::iequals(name_of(p), name); };
    for (fs::path p = exe.parent_path(); p.has_relative_path(); p = p.parent_path())
        if (is(p.parent_path(), "common") && is(p.parent_path().parent_path(), "steamapps")) return p;
    for (fs::path p = exe.parent_path(); p.has_relative_path(); p = p.parent_path())
        if (!is(p, "Binaries") && !is(p, "Win64") && !is(p, "Win32") && !is(p, "WinGDK") && !is(p, "x64")) return p;
    return exe.parent_path();
}

std::string record_name(const fs::path& exe)
{
    const std::string full = name_of(install_folder(exe)) + "_" + util::narrow(exe.stem().wstring());
    const size_t split = name_of(install_folder(exe)).size();
    std::string out;
    bool foreign = false;
    for (size_t i = 0; i < full.size(); i++) {
        const unsigned char c = (unsigned char)full[i];
        if (c >= 0x80) foreign = true;
        if ((c & 0xC0) == 0x80) continue;  // one '-' for each character, not each byte
        const char low = (char)std::tolower(c < 0x80 ? c : '-');
        out += i == split || (low >= 'a' && low <= 'z') || (low >= '0' && low <= '9') ? low : '-';
    }
    if (foreign) {
        // Non-Latin names all turn into dashes, so a hash keeps two games apart.
        uint32_t hash = 2166136261u;
        for (unsigned char c : full) hash = (hash ^ c) * 16777619u;
        out += std::format("-{:08x}", hash);
    }
    return out + ".json";
}

std::string steam_build(const fs::path& folder)
{
    const fs::path apps = folder.parent_path().parent_path();
    if (!util::iequals(name_of(folder.parent_path()), "common") || !util::iequals(name_of(apps), "steamapps")) return {};
    // The quoted value after a quoted key in Valve's text format.
    auto value = [](const std::string& text, const char* key) -> std::string {
        size_t at = text.find(std::format("\"{}\"", key));
        if (at == std::string::npos) return {};
        const size_t open = text.find('"', at + std::strlen(key) + 2);
        const size_t close = open == std::string::npos ? open : text.find('"', open + 1);
        return close == std::string::npos ? std::string() : text.substr(open + 1, close - open - 1);
    };
    std::error_code ec;
    for (fs::directory_iterator it(apps, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = util::lower(name_of(it->path()));
        if (!name.starts_with("appmanifest_") || !name.ends_with(".acf")) continue;
        auto text = files::read(it->path());
        if (text && util::iequals(value(*text, "installdir"), name_of(folder))) return value(*text, "buildid");
    }
    return {};
}

std::string module_id(std::string_view f)
{
    auto n = [&](size_t at, size_t bytes) { return number(f, at, bytes); };
    const size_t pe = n(0x3C, 4), opt = pe + 24;
    if (n(0, 2) != 0x5A4D || n(pe, 4) != 0x4550) return {};
    const auto magic = n(opt, 2);
    if (magic != 0x10B && magic != 0x20B) return {};
    const size_t sections = opt + n(pe + 20, 2), count = n(pe + 6, 2);
    auto offset = [&](size_t rva) -> size_t {
        for (size_t i = 0; i < count; i++) {
            const size_t s = sections + i * 40, va = n(s + 12, 4);
            if (rva >= va && rva - va < n(s + 16, 4)) return n(s + 20, 4) + (rva - va);
        }
        return f.size();  // past the end, so every read gives 0
    };
    const size_t cli = offset(n(opt + (magic == 0x10B ? 96 : 112) + 14 * 8, 4));
    const size_t root = offset(n(cli + 8, 4));
    if (n(root, 4) != 0x424A5342) return {};  // "BSJB"
    size_t at = root + 16 + n(root + 12, 4) + 4;
    size_t tables = 0, guids = 0, guids_size = 0;
    for (size_t i = 0, streams = n(at - 2, 2); i < streams && at + 8 < f.size(); i++) {
        const std::string_view name = f.substr(at + 8, f.substr(at + 8, 32).find('\0'));
        if (name == "#~" || name == "#-") tables = root + n(at, 4);
        if (name == "#GUID") guids = root + n(at, 4), guids_size = n(at + 4, 4);
        at += 8 + (name.size() / 4 + 1) * 4;
    }
    if (!tables || !guids) return {};
    const auto heaps = n(tables + 6, 1);
    const uint64_t valid = n(tables + 8, 8);
    if (!(valid & 1)) return {};  // no Module table
    const size_t row = tables + 24 + 4 * std::popcount(valid) + (heaps & 0x40 ? 4 : 0);
    const size_t index = n(row + 2 + (heaps & 1 ? 4 : 2), heaps & 2 ? 4 : 2);
    if (!index || index * 16ull > guids_size || guids + index * 16ull > f.size()) return {};
    return util::hex_bytes(f.data() + guids + (index - 1) * 16, 16);
}

uint32_t pe_stamp(const fs::path& file)
{
    const std::string f = head(file, 4096);
    const size_t pe = number(f, 0x3C, 4);
    return number(f, 0, 2) == 0x5A4D && number(f, pe, 4) == 0x4550 ? (uint32_t)number(f, pe + 8, 4) : 0;
}

std::string code_stamp(const fs::path& exe)
{
    const fs::path dir = exe.parent_path();
    for (const fs::path& file : { dir / L"GameAssembly.dll", dir / (exe.stem().wstring() + L"_Data") / L"Managed" / L"Assembly-CSharp.dll" })
        if (const uint32_t stamp = pe_stamp(file)) return std::format("code-{:08X}", stamp);
    return {};
}

json fingerprint(const std::string& engine, const fs::path& exe)
{
    const fs::path dir = exe.parent_path(), data = dir / (exe.stem().wstring() + L"_Data");
    std::error_code ec;
    json out = json::object();
    auto native = [&](const fs::path& file, bool content) {
        if (fs::exists(file, ec)) out[name_of(file)] = size_and_stamp(file, content);
    };
    native(exe, false);
    if (engine == "unity-mono") add_managed(out, data / L"Managed", false);
    if (engine == "unity-il2cpp") {
        native(dir / L"GameAssembly.dll", false);
        native(data / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat", true);
    }
    if (engine == "dotnet") add_managed(out, dir, true);
    if (engine == "godot") {
        native(dir / (exe.stem().wstring() + L".pck"), true);
        // C# games keep their DLLs in data_<name>_<platform>.
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code sub;
            if (!util::lower(name_of(it->path())).starts_with("data_") || !it->is_directory(sub)) continue;
            add_managed(out, it->path(), true);
            add_managed(out, it->path() / L"Assemblies", true);  // Godot 3
        }
    }
    return out;
}

json compare_game(const fs::path& record, const json& now)
{
    const std::string time = utc_now();
    json old;
    std::error_code ec;
    if (fs::exists(record, ec)) {
        auto text = files::read(record);
        auto doc = text ? files::parse_relaxed(*text) : std::nullopt;
        auto sound = [](const json& d) {
            if (!d.is_object()) return false;
            for (auto key : { "engine", "engineVersion", "version", "steamBuild", "folder", "firstSeen", "lastSeen" })
                if (d.contains(key) && !d[key].is_string()) return false;
            if (d.contains("launches") && !d["launches"].is_number_unsigned()) return false;
            if (!d.contains("files")) return d.contains("firstSeen");
            if (!d["files"].is_object()) return false;
            for (auto& [_, v] : d["files"].items())
                if (!v.is_string()) return false;
            return d.contains("firstSeen");
        };
        if (doc && sound(*doc)) old = std::move(*doc);
        else {
            fs::path aside = record;
            aside += L".bad";
            fs::rename(record, aside, ec);
            log::warn("Games", "The record of this game could not be read, so it starts again.");
        }
    }

    json changes = json::array();
    json save = now;
    int launches = 1;
    std::string first = time, last;
    if (!old.is_null()) {
        auto text = [](const json& d, const char* key) { return d.value(key, std::string()); };
        auto differ = [](const std::string& a, const std::string& b) { return !a.empty() && !b.empty() && a != b; };
        auto change = [&](const char* what, const std::string& label, const std::string& from, const std::string& to) {
            changes.push_back({ { "what", what }, { "label", label }, { "from", from }, { "to", to } });
        };
        if (differ(text(old, "version"), text(now, "version"))) change("version", "Version", text(old, "version"), text(now, "version"));
        if (differ(text(old, "steamBuild"), text(now, "steamBuild")))
            change("steamBuild", "Steam build", text(old, "steamBuild"), text(now, "steamBuild"));
        if (differ(text(old, "engine"), text(now, "engine")) || differ(text(old, "engineVersion"), text(now, "engineVersion"))) {
            auto engine = [&](const json& d) { return util::trim(text(d, "engine") + " " + text(d, "engineVersion")); };
            change("engine", "Engine", engine(old), engine(now));
        }
        if (differ(util::lower(text(old, "folder")), util::lower(text(now, "folder"))))
            change("folder", "Install folder", text(old, "folder"), text(now, "folder"));

        const json before = old.value("files", json::object()), after = now.value("files", json::object());
        if (!before.empty() && !after.empty()) {
            for (auto& [name, v] : after.items()) {
                const std::string was = before.value(name, std::string()), is = v.get<std::string>();
                if (!before.contains(name)) change("file", name, "", is);
                else if (differ(was, is)) change("file", name, was, is);
            }
            for (auto& [name, v] : before.items())
                if (!after.contains(name)) change("file", name, v.get<std::string>(), "");
        }

        // Whatever could not be read this time keeps what was known.
        for (auto key : { "engine", "engineVersion", "version", "steamBuild", "folder" })
            if (text(now, key).empty()) save[key] = text(old, key);
        if (after.empty()) save["files"] = before;
        else
            for (auto& [name, v] : save["files"].items())
                if (v == "") v = before.value(name, std::string());

        launches = old.value("launches", 0) + 1;
        first = text(old, "firstSeen");
        last = text(old, "lastSeen");
    }
    save["firstSeen"] = first;
    save["lastSeen"] = time;
    save["launches"] = launches;
    fs::create_directories(record.parent_path(), ec);
    files::write_atomic(record, save.dump(2, ' ', false, json::error_handler_t::replace));
    return { { "state", old.is_null() ? "new" : changes.empty() ? "same" : "changed" },
             { "firstSeen", first }, { "lastSeen", last }, { "launches", launches }, { "changes", changes } };
}

void history_tick()
{
    static ULONGLONG started = 0, next = 0;
    static bool done = false;
    const ULONGLONG t = GetTickCount64();
    if (done || detail::player() || t < next) return;
    next = t + 5000;  // an engine that cannot answer is asked about as often as the dashboard asks
    if (!started) started = t;
    const bool ready = engine_reported();
    if (!ready && t - started < 60000) return;
    done = true;  // once a session, even if something below throws

    const json info = game_info();
    const std::string engine = info.value("engine", "");
    const fs::path exe = paths::exe_path(), folder = install_folder(exe);
    const json now = {
        { "name", info.value("display", "") },
        { "engine", info.value("engineName", "") },
        { "engineVersion", info.value("engineVersion", "") },
        // Until Godot answers, this is the exe's version and not the game's own.
        { "version", !ready && engine == "godot" ? "" : info.value("version", "") },
        { "steamBuild", steam_build(folder) },
        { "folder", util::narrow(folder.wstring()) },
        { "files", fingerprint(engine, exe) },
    };
    std::lock_guard lock(g_mutex);
    const fs::path record = record_path();
    if (!record.empty()) g_history = compare_game(record, now);
}

json game_history()
{
    if (detail::player()) return nullptr;
    std::lock_guard lock(g_mutex);
    if (!g_history.is_null()) return g_history;
    return { { "state", "waiting" }, { "firstSeen", "" }, { "lastSeen", "" }, { "launches", 0 }, { "changes", json::array() } };
}

std::filesystem::path snapshot_base()
{
    fs::path p = record_path();
    return p.replace_extension();
}

bool forget_game()
{
    if (detail::player()) return false;
    std::lock_guard lock(g_mutex);
    const fs::path record = record_path();
    std::error_code ec;
    if (record.empty()) return false;
    // The record and the saved type lists all start with "<game>.", and record names have no other dot.
    const std::wstring prefix = record.stem().wstring() + L".";
    std::vector<fs::path> mine;
    for (fs::directory_iterator it(record.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename().wstring().starts_with(prefix)) mine.push_back(it->path());
    ec.clear();  // no folder yet means nothing to forget
    std::lock_guard lists(lists_mutex());
    for (auto& file : mine) {
        std::error_code one;
        fs::remove(file, one);
        if (one) ec = one;
    }
    if (ec) return false;
    g_history = { { "state", "new" }, { "firstSeen", utc_now() }, { "lastSeen", "" }, { "launches", 1 }, { "changes", json::array() } };
    return true;
}

}
