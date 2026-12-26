// Ways, in order, each only for what the ones before it missed:
//   export  GetProcAddress
//   player  UnityPlayer.dll looks every function up by name and keeps the address, so read it back
//   order   names renamed: the same lookups, taken by position when there are exactly as many as a known Unity has
//   layout  the few getters that only read one member, found on classes whose names are known
// Everything is read only. A guess would call the wrong function, so any doubt means "not found".
#include "engines/il2cpp_exports.hpp"

#include "core/internal.hpp"
#include "core/main_thread.hpp"
#include "engines/common.hpp"
#include "loathe/guard.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <map>

namespace loathe::engines::il2cpp {
namespace {

enum Way { Export, Player, Order, Layout, Missing };
constexpr const char* kWayName[] = { "export", "player", "order", "layout" };

#if defined(_WIN64)

// Position of each function among the lookups in UnityPlayer.dll: Unity 6, then Unity 2020.3.
constexpr int kCount6 = 234, kCount2020 = 225;
struct Position { const char* name; int unity6, unity2020; };
constexpr Position kPositions[] = {
    { "domain_get", 75, 74 }, { "thread_attach", 184, 178 }, { "thread_current", 183, 177 },
    { "thread_detach", 185, 179 }, { "domain_get_assemblies", 77, 76 }, { "assembly_get_image", 26, 24 },
    { "image_get_name", 208, 202 }, { "image_get_class_count", 211, 205 }, { "image_get_class", 212, 206 },
    { "class_get_name", 48, 45 }, { "class_get_namespace", 50, 47 }, { "class_get_parent", 51, 48 },
    { "class_get_fields", 40, 37 }, { "class_get_methods", 46, 43 }, { "class_get_properties", 43, 40 },
    { "class_from_name", 36, 33 }, { "class_get_type", 63, 60 }, { "class_from_type", 62, 59 },
    { "class_is_enum", 67, 64 }, { "class_enum_basetype", 28, 26 }, { "class_is_valuetype", 55, 52 },
    { "class_value_size", 56, 53 }, { "class_get_flags", 58, 55 }, { "class_is_interface", 60, 57 },
    { "class_has_attribute", 65, 62 }, { "class_get_declaring_type", 52, 49 }, { "class_instance_size", 53, 50 },
    { "class_get_interfaces", 42, 39 }, { "class_get_events", 39, 36 }, { "class_get_nested_types", 41, 38 },
    { "class_get_element_class", 38, 35 }, { "class_array_element_size", 61, 58 }, { "class_is_assignable_from", 32, 29 },
    { "field_get_name", 87, 85 }, { "field_get_offset", 90, 87 }, { "field_get_type", 91, 88 },
    { "field_get_flags", 85, 84 }, { "field_static_get_value", 96, 93 }, { "field_static_set_value", 97, 94 },
    { "property_get_name", 154, 148 }, { "property_get_get_method", 152, 146 }, { "property_get_set_method", 153, 147 },
    { "type_get_name", 199, 194 }, { "type_get_type", 197, 192 }, { "type_get_object", 196, 191 },
    { "type_is_byref", 200, 195 }, { "method_get_name", 138, 132 }, { "method_get_param_count", 144, 138 },
    { "method_get_param", 145, 139 }, { "method_get_param_name", 150, 144 }, { "method_get_return_type", 136, 130 },
    { "method_get_flags", 148, 142 }, { "method_is_generic", 141, 135 }, { "runtime_invoke", 169, 163 },
    { "object_get_class", 156, 150 }, { "object_unbox", 160, 154 }, { "string_new", 177, 171 },
    { "object_new", 159, 153 }, { "gchandle_new_weakref", 122, 117 }, { "gchandle_get_target", 123, 118 },
    { "gchandle_free", 124, 119 }, { "array_length", 19, 17 }, { "gc_wbarrier_set_field", 112, 109 },
    { "format_exception", 81, 80 }, { "free", 17, 15 },
};

// One "lea rdx,[name] ... call ... mov [slot],rax" in the player.
struct Lookup
{
    uintptr_t at;
    const char* name;
    uintptr_t slot;
};

std::vector<Lookup> lookups(const Image& player)
{
    std::vector<Lookup> out;
    const uintptr_t lo = player.base(), hi = lo + player.module().size;
    auto rel = [](uintptr_t end) { return end + *reinterpret_cast<const int32_t*>(end - 4); };
    for (auto& r : player.code()) {
        guarded([&] {
            for (uintptr_t a = r.begin; a + 40 < std::min(r.end, hi); a++) {
                auto b = reinterpret_cast<const uint8_t*>(a);
                if (b[0] != 0x48 || b[1] != 0x8D || b[2] != 0x15) continue;  // lea rdx,[rip+x]: the second argument
                const uintptr_t text = rel(a + 7);
                if (text <= lo || text >= hi - 128 || *reinterpret_cast<const char*>(text - 1)) continue;
                const char* s = reinterpret_cast<const char*>(text);
                size_t n = 0;
                while (n < 127 && s[n] > 32 && s[n] < 127) n++;
                if (!n || s[n]) continue;
                // The call, then at once "mov [rip+slot],rax". A few argument moves may come before the call.
                for (int i = 7; i < 31; i++) {
                    if (b[i] != 0xE8 || b[i + 5] != 0x48 || b[i + 6] != 0x89 || b[i + 7] != 0x05) continue;
                    const uintptr_t slot = rel(a + i + 12);
                    if (slot >= lo && slot + 8 <= hi) out.push_back({ a, s, slot });
                    break;
                }
            }
        });
    }
    return out;
}

// What the slots hold. With wait, gives the player time to fill them while some are still empty,
// but not for ever: an old game really lacks some functions.
std::vector<uintptr_t> read_slots(const std::vector<uintptr_t>& slots, bool wait)
{
    std::vector<uintptr_t> values(slots.size());
    const auto start = GetTickCount64();
    auto changed = start;
    size_t filled = 0;
    while (!detail::shutting_down()) {
        size_t n = 0;
        for (size_t i = 0; i < slots.size(); i++) n += (values[i] = ptr_at(slots[i])) != 0;
        const auto now = GetTickCount64();
        if (n != filled) { filled = n; changed = now; }
        if (!wait || n == slots.size() || now - start > 10000 || (n && now - changed > 2000)) break;
        Sleep(50);
    }
    return values;
}

// Runs on the game's main thread as soon as it answers.
bool on_game(const std::function<bool()>& fn)
{
    const auto deadline = GetTickCount64() + 15000;
    while (!detail::shutting_down() && GetTickCount64() < deadline) {
        bool ok = false;
        if (main_thread::run([&] { ok = guarded([&] { ok = fn(); }).ok && ok; }, 250) && ok) return true;
        Sleep(100);
    }
    return false;
}

std::string text_at(uintptr_t a)
{
    char s[64];
    for (size_t i = 0; a && i < sizeof s; i++) {
        const auto c = mem::read<char>(a + i);
        if (!c) break;
        if (!(s[i] = *c)) return s;
    }
    return {};
}

struct Calls  // the few functions the checks need
{
    void* (*domain_get)() = nullptr;
    void** (*domain_get_assemblies)(void*, size_t*) = nullptr;
    void* (*assembly_get_image)(void*) = nullptr;
};

// The images of the game, or nothing when an answer looks wrong.
std::vector<uintptr_t> images(const Calls& c)
{
    void* domain = c.domain_get();
    if (!domain || domain != c.domain_get() || !mem::read<uintptr_t>(reinterpret_cast<uintptr_t>(domain))) return {};
    size_t n = 0;
    void** list = c.domain_get_assemblies(domain, &n);
    if (!list || !n || n > 4000) return {};
    std::vector<uintptr_t> out;
    for (size_t i = 0; i < n; i++) {
        const uintptr_t assembly = ptr_at(reinterpret_cast<uintptr_t>(list + i));
        if (!assembly) return {};
        void* image = c.assembly_get_image(reinterpret_cast<void*>(assembly));
        if (!image) return {};
        out.push_back(reinterpret_cast<uintptr_t>(image));
    }
    return out;
}

// Where each small getter's member is. One engine per game, so one set of places.
size_t g_class_name, g_class_namespace, g_image_name, g_field_name, g_field_offset, g_field_type;
template <class T> T member(void* o, size_t at) { return *reinterpret_cast<T*>(static_cast<char*>(o) + at); }
const char* class_name(void* k) { return member<const char*>(k, g_class_name); }
const char* class_namespace(void* k) { return member<const char*>(k, g_class_namespace); }
const char* image_name(void* i) { return member<const char*>(i, g_image_name); }
const char* field_name(void* f) { return member<const char*>(f, g_field_name); }
size_t field_offset(void* f) { return static_cast<size_t>(member<int32_t>(f, g_field_offset)); }
void* field_type(void* f) { return member<void*>(f, g_field_type); }

// The one offset where the test holds. None, or more than one, means no.
bool only(size_t end, size_t step, size_t& out, const std::function<bool(size_t)>& test)
{
    int found = 0;
    for (size_t o = 0; o < end; o += step)
        if (test(o)) { out = o; found++; }
    return found == 1;
}

// fns maps a name to its pointer; sets the getters that are missing and can be proven.
void layout(std::map<std::string, void**>& fns, std::map<std::string, Way>& way)
{
    auto at = [&](const char* n) { return *fns[n]; };
    auto want = [&](const char* n) { return fns.count(n) && !*fns[n]; };
    if (!want("class_get_name") && !want("class_get_namespace") && !want("image_get_name") &&
        !want("field_get_name") && !want("field_get_offset") && !want("field_get_type")) return;
    Calls c;
    c.domain_get = reinterpret_cast<decltype(c.domain_get)>(at("domain_get"));
    c.domain_get_assemblies = reinterpret_cast<decltype(c.domain_get_assemblies)>(at("domain_get_assemblies"));
    c.assembly_get_image = reinterpret_cast<decltype(c.assembly_get_image)>(at("assembly_get_image"));
    auto from_name = reinterpret_cast<void* (*)(void*, const char*, const char*)>(at("class_from_name"));
    if (!c.domain_get || !c.domain_get_assemblies || !c.assembly_get_image || !from_name) return;
    auto set = [&](const char* n, void* fn) {
        if (!want(n)) return;
        *fns[n] = fn;
        way[n] = Layout;
    };

    on_game([&] {
        const auto all = images(c);
        uintptr_t core = 0, object = 0, int32 = 0, string = 0;
        for (auto image : all) {
            void* i = reinterpret_cast<void*>(image);
            object = reinterpret_cast<uintptr_t>(from_name(i, "System", "Object"));
            int32 = reinterpret_cast<uintptr_t>(from_name(i, "System", "Int32"));
            string = reinterpret_cast<uintptr_t>(from_name(i, "System", "String"));
            if (object && int32 && string) { core = image; break; }
        }
        if (!core) return false;
        size_t o = 0;
        if (only(0x100, 8, o, [&](size_t x) {
                return text_at(ptr_at(object + x)) == "Object" && text_at(ptr_at(int32 + x)) == "Int32" && text_at(ptr_at(string + x)) == "String";
            })) { g_class_name = o; set("class_get_name", (void*)&class_name); }
        if (only(0x100, 8, o, [&](size_t x) {
                return text_at(ptr_at(object + x)) == "System" && text_at(ptr_at(int32 + x)) == "System" && text_at(ptr_at(string + x)) == "System";
            })) { g_class_namespace = o; set("class_get_namespace", (void*)&class_namespace); }
        if (only(0x80, 8, o, [&](size_t x) {
                return text_at(ptr_at(core + x)) == "mscorlib.dll" &&
                       std::all_of(all.begin(), all.end(), [&](uintptr_t i) { return text_at(ptr_at(i + x)).ends_with(".dll"); });
            })) { g_image_name = o; set("image_get_name", (void*)&image_name); }

        auto fields = reinterpret_cast<void* (*)(void*, void**)>(at("class_get_fields"));
        if (!fields) return true;
        auto list = [&](uintptr_t klass) {
            std::vector<uintptr_t> out;
            void* it = nullptr;
            while (out.size() < 64)
                if (void* f = fields(reinterpret_cast<void*>(klass), &it)) out.push_back(reinterpret_cast<uintptr_t>(f));
                else break;
            return out;
        };
        const auto in_string = list(string), in_int = list(int32);
        auto named = [&](const std::vector<uintptr_t>& v, size_t x, const char* name) -> uintptr_t {
            for (auto f : v)
                if (text_at(ptr_at(f + x)) == name) return f;
            return 0;
        };
        size_t name_at = 0;
        if (!only(0x40, 8, name_at, [&](size_t x) {
                return named(in_string, x, "m_stringLength") && named(in_string, x, "m_firstChar") && named(in_int, x, "m_value");
            })) return true;
        g_field_name = name_at;
        set("field_get_name", (void*)&field_name);
        const uintptr_t length = named(in_string, name_at, "m_stringLength"), first = named(in_string, name_at, "m_firstChar"),
                        value = named(in_int, name_at, "m_value");
        // A string is its header (two pointers), the length, then the characters.
        if (only(0x40, 4, o, [&](size_t x) {
                return val_at<int32_t>(length + x) == 16 && val_at<int32_t>(first + x) == 20 && val_at<int32_t>(value + x) == 16;
            })) { g_field_offset = o; set("field_get_offset", (void*)&field_offset); }
        auto type_of = reinterpret_cast<int (*)(void*)>(at("type_get_type"));
        auto is = [&](uintptr_t field, size_t x, int element) {
            const uintptr_t type = ptr_at(field + x);
            return type && mem::read<uint64_t>(type) && type_of(reinterpret_cast<void*>(type)) == element;
        };
        if (type_of && only(0x40, 8, o, [&](size_t x) { return is(length, x, 0x08) && is(first, x, 0x03) && is(value, x, 0x08); })) {
            g_field_type = o;
            set("field_get_type", (void*)&field_type);
        }
        return true;
    });
}

// Ways 2 and 3.
void from_player(HMODULE game_assembly, const std::vector<Function>& functions, std::map<std::string, Way>& way,
                 bool skip_player, bool skip_order, std::string& player_name)
{
    auto module = scan::module("UnityPlayer.dll");
    if (!module) module = scan::module();
    const auto player = module ? Image::open(*module) : nullptr;
    const auto target = module_at(reinterpret_cast<uintptr_t>(game_assembly));
    const auto game = target ? Image::open(*target) : nullptr;
    if (!player || !game) return;
    player_name = module->name;
    const auto found = lookups(*player);
    auto missing = [&](bool required_only) {
        return std::any_of(functions.begin(), functions.end(), [&](const Function& f) { return !*f.to && (f.required || !required_only); });
    };
    auto take = [&](const Function& f, uintptr_t value, Way how) {
        *f.to = reinterpret_cast<void*>(value);
        way[f.name] = how;
    };

    if (!skip_player) {
        std::vector<const Function*> wanted;
        std::vector<uintptr_t> slots;
        for (auto& f : functions) {
            if (*f.to) continue;
            const std::string full = std::string("il2cpp_") + f.name;
            for (auto& l : found)
                if (full == l.name) { wanted.push_back(&f); slots.push_back(l.slot); break; }
        }
        const auto values = read_slots(slots, missing(true));  // only optional ones missing: the game really lacks them
        for (size_t i = 0; i < slots.size(); i++)
            if (game->in_code(values[i])) take(*wanted[i], values[i], Player);
    }
    if (skip_order || !missing(true)) return;

    // The order list: the built-in ones, or a test's own as "name,name,...".
    struct Version { size_t count; std::map<std::string, int> at; };
    std::vector<Version> versions{ { kCount6, {} }, { kCount2020, {} } };
    for (auto& p : kPositions) {
        versions[0].at[p.name] = p.unity6;
        versions[1].at[p.name] = p.unity2020;
    }
    char own[8192];
    const DWORD n = GetEnvironmentVariableA("SEER_IL2CPP_ORDER", own, sizeof own);
    if (n && n < sizeof own) {
        versions.assign(1, {});
        for (auto& name : util::split(own, ',')) versions[0].at[name] = static_cast<int>(versions[0].count++);
    }

    // Lookups that follow each other closely form a run.
    std::vector<std::pair<size_t, const Version*>> runs;
    for (size_t from = 0, i = 1; i <= found.size(); i++) {
        if (i < found.size() && found[i].at - found[i - 1].at <= 64) continue;
        for (auto& v : versions)
            if (i - from == v.count) runs.push_back({ from, &v });
        from = i;
    }
    if (runs.size() != 1) {
        log::info("Unity", "{} has {} lists of lookups as long as a known Unity version's, so none is used", player_name, runs.size());
        return;
    }
    const auto [from, version] = runs[0];
    std::vector<uintptr_t> slots;
    for (size_t i = 0; i < version->count; i++) slots.push_back(found[from + i].slot);
    const auto values = read_slots(slots, true);
    if (!std::all_of(values.begin(), values.end(), [&](uintptr_t v) { return game->in_code(v); })) {
        log::info("Unity", "Some addresses kept by {} are not GameAssembly.dll functions, so their order is not used", player_name);
        return;
    }
    auto value = [&](const char* name) -> uintptr_t {
        const auto it = version->at.find(name);
        return it != version->at.end() && it->second >= 0 ? values[it->second] : 0;
    };
    // Prove it before anything relies on it.
    Calls c;
    c.domain_get = reinterpret_cast<decltype(c.domain_get)>(value("domain_get"));
    c.domain_get_assemblies = reinterpret_cast<decltype(c.domain_get_assemblies)>(value("domain_get_assemblies"));
    c.assembly_get_image = reinterpret_cast<decltype(c.assembly_get_image)>(value("assembly_get_image"));
    auto name_of = reinterpret_cast<const char* (*)(void*)>(value("image_get_name"));
    const bool proven = c.domain_get && c.domain_get_assemblies && c.assembly_get_image && name_of && on_game([&] {
        const auto all = images(c);
        return !all.empty() && text_at(reinterpret_cast<uintptr_t>(name_of(reinterpret_cast<void*>(all[0])))).ends_with(".dll");
    });
    if (!proven) {
        log::info("Unity", "The functions taken by order did not answer as expected, so their order is not used");
        return;
    }
    for (auto& f : functions)
        if (!*f.to && value(f.name)) take(f, value(f.name), Order);
}

#endif

}

std::string find(HMODULE game_assembly, const std::vector<Function>& functions)
{
    // For checking the other ways in a game that does export everything: SEER_IL2CPP_SKIP="export,player".
    char skip_text[64]{};
    GetEnvironmentVariableA("SEER_IL2CPP_SKIP", skip_text, sizeof skip_text - 1);
    const auto skips = util::split(skip_text, ',');
    auto skip = [&](Way w) { return std::find(skips.begin(), skips.end(), kWayName[w]) != skips.end(); };
    auto exported = [&](const char* name) {
        return reinterpret_cast<void*>(GetProcAddress(game_assembly, (std::string("il2cpp_") + name).c_str()));
    };

    std::map<std::string, Way> way;
    for (auto& f : functions)
        if (!skip(Export) && (*f.to = exported(f.name))) way[f.name] = Export;
    std::string player_name;
#if defined(_WIN64)
    if (way.size() < functions.size()) {
        from_player(game_assembly, functions, way, skip(Player), skip(Order), player_name);
        std::map<std::string, void**> fns;
        for (auto& f : functions) fns[f.name] = f.to;
        if (!skip(Layout)) layout(fns, way);
    }
#endif

    std::string names[Missing], missing;
    size_t count[Missing]{}, equal = 0;
    for (auto& f : functions) {
        if (!*f.to) {
            if (f.required) missing += (missing.empty() ? "" : ", ") + std::string(f.name);
            continue;
        }
        const Way w = way[f.name];
        names[w] += (count[w]++ ? ", " : "") + std::string(f.name);
        equal += skip(Export) && *f.to == exported(f.name);
    }
    const std::string source[] = { "the export table", player_name, "their order in " + player_name, "known classes" };
    std::string line = std::format("Found {} il2cpp functions: {} from the export table",
                                   count[0] + count[1] + count[2] + count[3], count[0]);
    for (int w = Player; w < Missing; w++)
        if (count[w]) line += std::format(", {} from {}", count[w], source[w]);
    log::info("Unity", "{}", line);
    for (int w = Player; w < Missing; w++)
        if (count[w]) log::info("Unity", "From {}: {}", source[w], names[w]);
    if (skip(Export)) log::info("Unity", "{} of {} answers equal the export table's", equal, count[1] + count[2] + count[3]);
    return missing;
}

}
