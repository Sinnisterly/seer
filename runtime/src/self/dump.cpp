// The dumper. Writes what the game exposes into a dump folder next to the DLL:
//   dump/game.json        what Seer detected about the game
//   dump/native/...       modules, exports, RTTI classes with vtables, strings and an
//                         offsets scaffold built from string references (any engine)
//   dump/mono/...         Unity Mono types (from the bridge)
//   dump/il2cpp/...       IL2CPP dump.cs, methods.csv and global-metadata.dat
//   dump/unreal/...       Unreal objects and SDK headers
//   dump/classes.txt      generic class list for engines without a dumper (Godot)
// Every file says how it was made. Nothing here changes the game.
#include "self/paks.hpp"
#include "self/self.hpp"
#include "self/metadata_layout.hpp"
#include "self/writers.hpp"
#include <fstream>
#include "core/internal.hpp"
#include "loathe/files.hpp"
#include "loathe/guard.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/paths.hpp"
#include "loathe/scan.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {
std::mutex g_mutex;
std::atomic<bool> g_busy{ false };
json g_last = json::object();   // result of the last run
std::string g_step;

void step(const std::string& s)
{
    {
        std::lock_guard lock(g_mutex);
        g_step = s;
    }
    detail::emit("dump", json{ { "busy", true }, { "step", s } });
}

bool system_module(const scan::Module& m)
{
    std::string p = util::lower(util::narrow(m.path));
    return p.find("\\windows\\") != std::string::npos || p.find("\\system32\\") != std::string::npos;
}

std::string safe_file(std::string s)
{
    for (char& c : s)
        if (!isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') c = '_';
    return s;
}

// ---- native ----------------------------------------------------------------

std::string exports_of(const scan::Module& m)
{
    std::string out;
    // A packed or protected module can erase or garble its headers: every read is checked.
    auto at = [&](uint64_t rva, auto& v) { return rva + sizeof v <= m.size && mem::read(m.base + static_cast<uintptr_t>(rva), &v, sizeof v); };
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS nt;
    if (!at(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || !at(static_cast<DWORD>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE) return out;
    const auto dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    IMAGE_EXPORT_DIRECTORY ex;
    if (!dir.VirtualAddress || !dir.Size || !at(dir.VirtualAddress, ex)) return out;
    for (DWORD i = 0; i < ex.NumberOfNames && i < 200000; i++) {
        DWORD name = 0, rva = 0;
        WORD ord = 0;
        if (!at(ex.AddressOfNames + 4ull * i, name) || !at(ex.AddressOfNameOrdinals + 2ull * i, ord)) break;
        if (ord >= ex.NumberOfFunctions || !at(ex.AddressOfFunctions + 4ull * ord, rva) || name >= m.size) continue;
        bool fwd = rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size;
        out += std::format("0x{:08X} {}{}\n", rva, mem::read_cstr(m.base + name, 1024), fwd ? " (forwarded)" : "");
    }
    return out;
}

// ".?AVPlayer@game@@" -> "game::Player"
std::string undecorate(const char* raw)
{
    std::string s(raw);
    if (s.rfind(".?AV", 0) != 0 && s.rfind(".?AU", 0) != 0) return s;
    s = s.substr(4);
    if (auto e = s.find("@@"); e != std::string::npos) s = s.substr(0, e);
    std::vector<std::string> parts = util::split(s, '@');
    std::string out;
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (it->empty()) continue;
        if (!out.empty()) out += "::";
        out += *it;
    }
    return out;
}

struct RttiClass
{
    std::string name;
    uint32_t vtable_rva;
    int funcs;
    bool is_struct;
};

// MSVC RTTI: find each Complete Object Locator, then the vtable that points at it.
std::vector<RttiClass> rtti_classes(const Image& img)
{
    std::vector<RttiClass> out;
    std::map<uintptr_t, std::pair<std::string, bool>> cols;  // COL address -> class name, is a struct
    for (auto& r : img.data()) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        for (uintptr_t a = r.begin; a + 24 <= r.end; a += 4) {
            auto* p = reinterpret_cast<const uint32_t*>(a);
#if defined(_WIN64)
            if (p[0] != 1 || p[5] != img.rva(a)) continue;  // signature 1 and pSelf points back
            uintptr_t td = img.at(p[3]);
#else
            if (p[0] != 0) continue;
            uintptr_t td = p[3];
#endif
            if (!img.contains(td) || !mem::readable(td, 2 * sizeof(void*) + 8)) continue;
            const char* name = reinterpret_cast<const char*>(td + 2 * sizeof(void*));
            if (!img.contains((uintptr_t)name + 8) || strncmp(name, ".?A", 3) != 0) continue;
            cols[a] = { undecorate(name), name[3] == 'U' };
        }
    }
    if (cols.empty()) return out;
    for (auto& r : img.data()) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        for (uintptr_t a = r.begin; a + 2 * sizeof(void*) <= r.end; a += sizeof(void*)) {
            uintptr_t v = *reinterpret_cast<const uintptr_t*>(a);
            auto it = cols.find(v);
            if (it == cols.end()) continue;
            uintptr_t vt = a + sizeof(void*);
            int n = 0;
            while (n < 1000 && vt + (n + 1) * sizeof(void*) <= r.end && img.in_code(reinterpret_cast<const uintptr_t*>(vt)[n])) n++;
            if (n > 0) out.push_back({ it->second.first, img.rva(vt), n, it->second.second });
        }
    }
    std::sort(out.begin(), out.end(), [](auto& x, auto& y) { return x.name < y.name; });
    return out;
}

// In Unity games the exe is a tiny launcher. The game's native code lives in
// GameAssembly.dll (IL2CPP) or the engine in UnityPlayer.dll (Mono), so scan that.
const scan::Module* code_module(const std::vector<scan::Module>& mods)
{
    for (const std::string& pick : { std::string("GameAssembly.dll"), std::string("UnityPlayer.dll"), paths::exe_name() })
        for (auto& m : mods)
            if (util::iequals(m.name, pick)) return &m;
    return nullptr;
}

void native_dump(const fs::path& dir, json& files, json& notes)
{
    fs::path nd = dir / L"native";
    std::error_code ec;
    fs::create_directories(nd / L"exports", ec);
    auto mods = scan::modules();
    std::string list = "# base | size | name | path\n";
    for (auto& m : mods) list += std::format("{} | 0x{:X} | {} | {}\n", util::hex(m.base), m.size, m.name, util::narrow(m.path));
    if (files::write_atomic(nd / L"modules.txt", list)) files.push_back("native/modules.txt");

    std::string exe = paths::exe_name();
    // Skip this DLL: its exports are the proxy forwarders, not the game's.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&dump_start), &self);
    for (auto& m : mods) {
        if (system_module(m) || m.base == reinterpret_cast<uintptr_t>(self)) continue;
        std::string ex = exports_of(m);
        if (ex.empty()) continue;
        std::string f = "native/exports/" + safe_file(m.name) + ".txt";
        if (files::write_atomic(dir / util::widen(f), "# rva name, for " + m.name + "\n" + ex)) files.push_back(f);
    }

    std::string target = exe;
    const scan::Module* main = code_module(mods);
    if (main && !util::iequals(main->name, exe)) {
        target = main->name;
        notes.push_back(std::format("Scanned {} instead of {}: the exe is only a launcher in Unity games", target, exe));
    }
    if (!main) return;
    auto img = Image::open(*main);
    if (!img) return;

    step("Finding C++ classes (RTTI)");
    auto classes = rtti_classes(*img);
    std::string rt = "# class | vtable rva | virtual functions\n";
    std::string hdr = "// C++ classes found through RTTI in " + target + ". Virtual function RVAs, nothing else is known.\n#pragma once\n\n";
    std::set<std::string> done;
    for (auto& c : classes) {
        rt += std::format("{} | 0x{:X} | {}\n", c.name, c.vtable_rva, c.funcs);
        if (!done.insert(c.name).second) continue;  // a class with several bases has several vtables
        hdr += std::format("// vtable at {}+0x{:X}\nstruct {} {{\n", target, c.vtable_rva, c.name.find("::") == std::string::npos ? c.name : c.name.substr(c.name.rfind("::") + 2));
        const uintptr_t* vt = reinterpret_cast<const uintptr_t*>(img->at(c.vtable_rva));
        for (int i = 0; i < c.funcs && i < 200; i++) hdr += std::format("    virtual void vf{}(); // {}+0x{:X}\n", i, target, img->rva(vt[i]));
        hdr += "};\n\n";
    }
    if (files::write_atomic(nd / L"rtti_classes.txt", rt)) files.push_back("native/rtti_classes.txt");
    if (!classes.empty() && files::write_atomic(nd / L"classes.hpp", hdr)) files.push_back("native/classes.hpp");
    notes.push_back(classes.empty() ? std::string("No MSVC RTTI found in " + target + " (it may be stripped or built with another compiler)")
                                    : std::format("{} C++ classes with vtables", done.size()));

    step("Collecting strings");
    std::string strs = "# rva | text (ASCII, 6 or more characters)\n";
    size_t n_str = 0;
    std::vector<std::pair<uintptr_t, std::string>> keyword_hits;
    static const char* kKeys[] = { "health", "player", "ammo", "damage", "stamina", "money", "inventory", "weapon", "speed", "god" };
    for (auto& r : img->data()) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        std::string cur;
        uintptr_t start = 0;
        for (uintptr_t a = r.begin; a < r.end && n_str < 200000; a++) {
            char c = *reinterpret_cast<const char*>(a);
            if (c >= 0x20 && c < 0x7F) {
                if (cur.empty()) start = a;
                if (cur.size() < 300) cur += c;
                continue;
            }
            if (c == 0 && cur.size() >= 6) {
                strs += std::format("0x{:X} | {}\n", img->rva(start), cur);
                n_str++;
                std::string l = util::lower(cur);
                if (keyword_hits.size() < 400 && cur.size() < 80)
                    for (auto* k : kKeys)
                        if (l.find(k) != std::string::npos) { keyword_hits.push_back({ start, cur }); break; }
            }
            cur.clear();
        }
    }
    if (files::write_atomic(nd / L"strings.txt", strs)) files.push_back("native/strings.txt");
    notes.push_back(std::format("{} strings", n_str));

    // A starting point for mod_offsets.json: functions that use interesting strings.
    step("Building an offsets scaffold");
    json targets = json::array();
    std::set<uintptr_t> funcs;
    std::vector<uintptr_t> wanted;
    for (auto& hit : keyword_hits) wanted.push_back(hit.first);
    auto refs = img->code_refs(wanted, 4);
    for (auto& [addr, text] : keyword_hits) {
        if (targets.size() >= 60) break;
        for (uintptr_t ref : refs[addr]) {
            auto f = img->func_of(ref);
            if (!f || !funcs.insert(*f).second) continue;
            std::string name = "Uses." + text.substr(0, 40);
            for (char& c : name)
                if (!isalnum((unsigned char)c) && c != '.') c = '_';
            targets.push_back({ { "name", name }, { "module", target },
                                { "anchors", json::array({ { { "kind", "string_xref" }, { "string", text } } }) },
                                { "seen", { { "build", detail::game_build() }, { "func", util::hex(img->rva(*f)) } } },
                                { "note", "Function that uses the string \"" + text + "\". Rename it once you know what it does." } });
            break;
        }
    }
    json scaffold = { { "version", 2 }, { "game", paths::exe_name() }, { "game_build", detail::game_build() }, { "targets", targets } };
    if (files::write_atomic(nd / L"offsets_scaffold.json", scaffold.dump(2))) files.push_back("native/offsets_scaffold.json");
    notes.push_back(std::format("{} functions in the offsets scaffold. Copy the ones you want into mod_offsets.json.", targets.size()));
}

void generic_dump(Engine& e, const fs::path& dir, json& files, json& notes)
{
    json cls;
    try {
        cls = e.classes({ { "filter", "" } });
    } catch (...) {
        return;
    }
    if (!cls.is_object() || !cls.contains("classes")) return;
    std::string out = "# " + e.label() + " classes the explorer can see\n";
    int n = 0;
    for (auto& c : cls["classes"]) {
        out += c.value("ns", "") + (c.value("ns", "").empty() ? "" : ".") + c.value("name", "") + "\n";
        try {
            json info = e.class_info({ { "id", c.value("id", "") } });
            for (auto& f : info.value("fields", json::array())) out += "    " + f.value("type", "") + " " + f.value("name", "") + " " + f.value("offset", "") + "\n";
            for (auto& m : info.value("methods", json::array())) out += "    " + m.value("name", "") + "()\n";
        } catch (...) {
        }
        n++;
    }
    if (files::write_atomic(dir / L"classes.txt", out)) files.push_back("classes.txt");
    notes.push_back(std::format("{} {} classes (the explorer's list, capped at 500)", n, e.label()));
}

// formats: the engines' dump formats (writers.hpp), plus "metadata" and "native".
void run(Formats formats)
{
    // Never at the same time as the search list, which reads the same types and writes the same files.
    std::unique_lock types(type_mutex(), std::try_to_lock);
    if (!types) {
        step("Waiting for the list of types");
        types.lock();
    }
    fs::path dir = dump_dir();
    std::error_code ec;
    fs::create_directories(dir, ec);
    json files = json::array(), notes = json::array(), errors = json::array(), changes = json::array();
    auto attempt = [&](const char* what, auto&& fn) {
        try {
            step(what);
            fn();
        } catch (const std::exception& e) {
            log::warn("Dump", "{} failed. {}", what, e.what());
            errors.push_back(std::format("{}: {}", what, e.what()));
        } catch (...) {
            errors.push_back(std::format("{}: failed", what));
        }
    };
    attempt("Game info", [&] {
        if (files::write_atomic(dir / L"game.json", game_info().dump(2))) files.push_back("game.json");
    });
    // One engine's type list through the writers. False when it has none.
    auto type_list = [&](Engine& e) {
        Written written;
        const bool typed = write_types(e, dir, formats, written);
        for (auto& f : written.files) files.push_back(f);
        // A format that failed is an error, not a note.
        for (auto& n : written.notes) {
            const std::string text = n.get<std::string>();
            if (text.starts_with("Problem: ")) errors.push_back(text.substr(9));
            else notes.push_back(n);
        }
        for (auto& c : written.changes) changes.push_back(c);
        return typed;
    };
    // Every engine: a Godot C# game has both its C# code and Godot's classes.
    const bool code = std::any_of(formats.begin(), formats.end(), [](auto& f) { return f != "metadata" && f != "native"; });
    if (code) for (Engine* e : engines::all()) {
        if (e && e->id() != "native") {
            attempt(("Dumping " + e->label()).c_str(), [&] {
                const bool typed = type_list(*e);
                json r = e->dump(dir);
                if (r.is_null() && typed) return;
                if (r.is_null()) generic_dump(*e, dir, files, notes);
                else {
                    for (auto& f : r.value("files", json::array())) files.push_back(f);
                    for (auto& n : r.value("notes", json::array())) notes.push_back(n);
                }
            });
        }
    }
    if (code && detect_engine().starts_with("ue")) attempt("Pak files", [&] {
        // The exe sits in <project>/Binaries/<platform>.
        const fs::path paks = paths::exe_path().parent_path().parent_path().parent_path() / L"Content/Paks";
        const std::string text = paks_text(paks);
        if (!text.empty() && files::write_atomic(dir / L"paks.txt", text)) files.push_back("paks.txt");
    });
    if (formats.contains("metadata") && detect_engine() == "unity-il2cpp") {
        attempt("IL2CPP metadata", [&] {
            json r = dump_il2cpp_metadata();
            for (auto& f : r.value("files", json::array())) files.push_back(f);
            for (auto& n : r.value("notes", json::array())) notes.push_back(n);
        });
    }
    if (formats.contains("native")) {
        attempt("Native dump", [&] { native_dump(dir, files, notes); });
        for (Engine* e : engines::all())
            if (e && e->id() == "native") attempt("C++ classes", [&] { type_list(*e); });
    }

    std::string readme = std::format("Seer dump of {} ({}), made {}.\r\nEngine: {}\r\n\r\n", paths::exe_name(), detail::game_build(),
                                     util::now_iso(), detect_engine());
    for (auto& n : notes) readme += "- " + n.get<std::string>() + "\r\n";
    for (auto& e : errors) readme += "- Problem: " + e.get<std::string>() + "\r\n";
    readme += "\r\nOffsets and addresses are for this game build only. Dump again after the game updates.\r\n";
    if (files::write_atomic(dir / L"README.txt", readme)) files.push_back("README.txt");

    json result = { { "busy", false }, { "folder", util::narrow(dir.wstring()) }, { "files", files }, { "notes", notes },
                    { "errors", errors }, { "changes", changes }, { "when", util::now_iso() } };
    {
        std::lock_guard lock(g_mutex);
        g_last = result;
        g_step.clear();
    }
    log::info("Dump", "Dump finished: {} files in {}", files.size(), util::narrow(dir.wstring()));
    g_busy = false;
    detail::emit("dump", result);
}
}

bool rtti_types(const types::Sink& sink)
{
    const auto mods = scan::modules();
    const scan::Module* m = code_module(mods);
    if (!m) return false;
    auto img = Image::open(*m);
    if (!img) return false;
    // One type per class. A class with several bases has several vtables: the rest are listed beside the first.
    types::Type t;
    auto classes = rtti_classes(*img);
    for (size_t i = 0; i < classes.size(); i++) {
        const auto& c = classes[i];
        if (i > 0 && classes[i - 1].name == c.name) {
            t.extra["other_vtables"].push_back(c.vtable_rva);
        } else {
            t = {};
            t.kind = c.is_struct ? "struct" : "class";
            t.module = t.native = m->name;
            t.name = c.name;
            t.extra = { { "vtable", c.vtable_rva } };
            const uintptr_t* vt = reinterpret_cast<const uintptr_t*>(img->at(c.vtable_rva));
            for (int k = 0; k < c.funcs && k < 200; k++) {
                types::Method method{ .ret = "void", .name = std::format("vf{}", k) };
                method.rva = img->rva(vt[k]);
                method.is_virtual = true;
                t.methods.push_back(std::move(method));
            }
        }
        if (i + 1 == classes.size() || classes[i + 1].name != c.name) sink(t);
    }
    return !classes.empty();
}

fs::path dump_dir() { return paths::data_dir() / L"dump"; }

bool dump_write(const std::string& rel, const std::string& text)
{
    std::error_code ec;
    fs::path p = dump_dir() / util::widen(rel);
    fs::create_directories(p.parent_path(), ec);
    return files::write_atomic(p, text);
}

json dump_start(const json& a)
{
    Formats formats;
    auto names = [&](const char* key) {
        std::vector<std::string> out;
        if (a.contains(key) && a[key].is_array())
            for (auto& v : a[key])
                if (v.is_string()) out.push_back(v.get<std::string>());
        return out;
    };
    for (auto& f : names("formats")) formats.insert(f);
    // The older request: whole parts, "engine" meaning every format an engine has.
    if (formats.empty()) {
        std::vector<std::string> parts = names("parts");
        if (parts.empty()) parts = { "engine", "metadata", "native" };
        for (auto& p : parts)
            if (p == "engine") formats.insert({ "code", "ida", "sdk", "offsets", "usmap" });
            else formats.insert(p);
    }
    if (g_busy.exchange(true)) throw std::runtime_error("a dump is already running");
    log::info("Dump", "Dumping to {}", util::narrow(dump_dir().wstring()));
    std::thread([formats] {
        try {
            run(formats);
        } catch (...) {
            g_busy = false;
        }
    }).detach();
    return dump_status();
}

json dump_status()
{
    std::lock_guard lock(g_mutex);
    json s = g_last;
    s["busy"] = g_busy.load();
    s["step"] = g_step;
    s["folder"] = util::narrow(dump_dir().wstring());
    return s;
}

// ---- IL2CPP global-metadata.dat ---------------------------------------------
// Only fixes that can be checked: the header must make sense (version 16 to 40 and
// every section inside the file) after the fix, or the fix is not used.

namespace {
constexpr uint32_t kMagic = 0xFAB11BAF;

bool header_ok(const uint8_t* d, size_t len, std::string* why = nullptr)
{
    if (len < 0x100) return false;
    uint32_t magic, first;
    int32_t version;
    memcpy(&magic, d, 4);
    memcpy(&version, d + 4, 4);
    memcpy(&first, d + 8, 4);
    if (magic != kMagic) return false;
    if (version < 16 || version > 40) { if (why) *why = std::format("version {} is not one IL2CPP uses", version); return false; }
    if (first < 0x40 || first > 0x400 || first % 4) { if (why) *why = "the header size is wrong"; return false; }
    size_t pairs = (first - 8) / 8;
    for (size_t i = 0; i < pairs; i++) {
        uint32_t off, size;
        memcpy(&off, d + 8 + i * 8, 4);
        memcpy(&size, d + 12 + i * 8, 4);
        if (size == 0) continue;
        if (off < first || (uint64_t)off + size > len) { if (why) *why = std::format("section {} points outside the file", i); return false; }
    }
    return true;
}

size_t total_size(const uint8_t* d)
{
    uint32_t first;
    memcpy(&first, d + 8, 4);
    size_t end = first;
    for (size_t i = 0; i < (first - 8) / 8; i++) {
        uint32_t off, size;
        memcpy(&off, d + 8 + i * 8, 4);
        memcpy(&size, d + 12 + i * 8, 4);
        if (size) end = std::max<size_t>(end, (size_t)off + size);
    }
    return end;
}
}

json dump_il2cpp_metadata()
{
    json files = json::array(), notes = json::array();
    fs::path src = paths::exe_path().parent_path() / (paths::exe_path().stem().wstring() + L"_Data") / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat";
    std::string data;
    // Use binary I/O. The settings reader strips a BOM and limits files to 64 MiB.
    std::error_code ec;
    auto length = fs::file_size(src, ec);
    if (ec) throw std::runtime_error(std::format("Cannot read {}. {}", util::narrow(src.wstring()), ec.message()));
    if (length < 12) throw std::runtime_error(std::format("Truncated metadata file ({} bytes).", length));
    if (length > 512ull * 1024 * 1024) throw std::runtime_error("Metadata exceeds the 512 MiB safety limit.");
    std::ifstream input(src, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open global-metadata.dat. Check read permissions.");
    data.resize(static_cast<size_t>(length));
    if (!input.read(data.data(), static_cast<std::streamsize>(length)))
        throw std::runtime_error("Short read from global-metadata.dat. Check whether the file changed during the dump.");
    std::string how;
    std::string out = metadata::restore(std::move(data), how);
    if (out.empty()) notes.push_back("Unrecognized on-disk metadata signature. The file format could not be confirmed.");
    // 3. The game has to decrypt it to run, so a clean copy is often in memory.
    if (out.empty()) {
      // A page can be freed while we read it, so the search runs guarded.
      auto g = guarded([&] {
        MEMORY_BASIC_INFORMATION mbi;
        uintptr_t a = 0x10000;
        while (out.empty() && VirtualQuery((void*)a, &mbi, sizeof mbi)) {
            uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && mbi.Protect != 0;
            if (readable && mbi.RegionSize >= 0x1000) {
                auto* p = reinterpret_cast<const uint8_t*>(mbi.BaseAddress);
                for (size_t off = 0; off + 0x100 <= mbi.RegionSize; off += 0x1000) {  // the file starts on a page
                    uint32_t mg;
                    memcpy(&mg, p + off, 4);
                    if (mg != kMagic) continue;
                    size_t room = mbi.RegionSize - off;
                    if (!header_ok(p + off, room)) continue;
                    size_t sz = total_size(p + off);
                    out.assign(reinterpret_cast<const char*>(p + off), sz);
                    how = std::format("Copied from game memory at {} ({} bytes). The header checks out.", util::hex((uintptr_t)(p + off)), sz);
                    break;
                }
            }
            if (next <= a) break;
            a = next;
        }
      });
      if (!g.ok) out.clear();
    }
    if (out.empty()) throw std::runtime_error("No validated metadata file was exported. The signature or format is unsupported. Check the separate engine export.");
    if (!dump_write("il2cpp/global-metadata.dat", out))
        throw std::runtime_error("Could not save global-metadata.dat. Check free space and write permissions.");
    files.push_back("il2cpp/global-metadata.dat");
    if (dump_write("il2cpp/metadata.txt", how + "\r\n")) files.push_back("il2cpp/metadata.txt");
    else notes.push_back("Metadata was saved, but writing metadata.txt failed.");
    notes.push_back(how);
    return { { "files", files }, { "notes", notes } };
}

}
