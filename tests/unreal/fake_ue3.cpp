// A program whose memory looks like a 32-bit or 64-bit UE3 game, to test calls, on/off values, Discover
// and the dump without one. It links the runtime and drives the engine directly. The offsets of
// the on/off mask and the parameter flags are this file's own: Seer has to measure them.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/internal.hpp"
#include "core/types.hpp"
#include "engines/factories.hpp"
#include "engines/unreal_anchors.hpp"
#include "loathe/engine.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "self/self.hpp"

using loathe::json;
using U = uintptr_t;
namespace reason = loathe::self::reason;

static int g_failed;
#define CHECK(x) \
    do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); g_failed++; } } while (0)

template <class T> T& at(U a, int off) { return *reinterpret_cast<T*>(a + off); }
static U alloc(size_t n) { return (U)calloc(1, n); }

constexpr bool x64 = sizeof(void*) == 8;
constexpr int Ptr = sizeof(void*);
// UObject. The 64-bit one is packed to 4 bytes, with the index where A Hat in Time has it.
#ifdef SEER_SHIFTED_UE3  // 32-bit, with the object's own fields where Dishonored has them
constexpr int Shift = 4;
#else
constexpr int Shift = 0;
#endif
constexpr bool measured = x64 || Shift;  // not the layout Seer knows
constexpr int Index = x64 ? 0x38 : 0x04, Outer = x64 ? 0x44 : 0x28 - Shift, Name = x64 ? 0x4C : 0x2C - Shift, Class = x64 ? 0x54 : 0x34 - Shift,
              Next = x64 ? 0x6C : 0x3C;
// UStruct
constexpr int Super = x64 ? 0x74 : 0x44, Children = x64 ? 0x84 : 0x48, Size = x64 ? 0x8C : 0x4C;
// UProperty, then what each kind keeps after it
constexpr int Dim = x64 ? 0x78 : 0x40, ElemSize = Dim + 4, Flags = Dim + 8, Offset = x64 ? 0x94 : 0x60,
              Payload = x64 ? 0xAC : 0x78, BoolMask = x64 ? 0xC0 : 0x8C;
constexpr uint32_t Parm = 0x80, Return = 0x580;
// FNameEntry, packed one after another in 64-bit, so they are not aligned.
constexpr int EntryText = x64 ? 0x14 : 0x10;

struct Array { U data; int num, max; };
static Array g_objects, g_names, g_decoy;  // in the exe's data, where Seer scans for them
static U g_object_slots[1024], g_name_slots[2048], g_decoy_slots[2048];
static uint8_t g_name_bytes[1 << 16];
static size_t g_name_used = 1;  // an odd start
static std::map<std::string, int> g_ids;
static std::map<std::string, U> C;  // classes by name
static U g_vtable[8];

static int name_id(const std::string& s)
{
    if (auto it = g_ids.find(s); it != g_ids.end()) return it->second;
    const int id = g_names.num++;
    g_names.max = g_names.num;
    U e = x64 ? (U)g_name_bytes + g_name_used : alloc(EntryText + s.size() + 2);
    g_name_used += EntryText + s.size() + 1;
    memcpy((void*)(e + EntryText), s.data(), s.size());
    g_name_slots[id] = e;
    return g_ids[s] = id;
}

static void add(U o, U cls, const std::string& name, U outer)
{
    at<U>(o, 0) = (U)g_vtable;
    at<int>(o, Index) = g_objects.num;
    at<U>(o, Class) = cls;
    at<int>(o, Name) = name_id(name);
    at<U>(o, Outer) = outer;
    g_object_slots[g_objects.num++] = o;
    g_objects.max = g_objects.num;
}

static U object(const std::string& cls, const std::string& name, U outer)
{
    U o = alloc(0x200);
    add(o, C.at(cls), name, outer);
    return o;
}

static U make_class(const std::string& name, const char* super, U package, const char* meta = "Class")
{
    U c = object(meta, name, package);
    if (super) at<U>(c, Super) = C.at(super);
    at<int>(c, Size) = 0x200;
    return C[name] = c;
}

static void link(U owner, U child)
{
    U* slot = &at<U>(owner, Children);
    while (*slot) slot = &at<U>(*slot, Next);
    *slot = child;
}

static U new_property(const char* kind, const std::string& name, U outer, int offset, int size, uint32_t flags = 0)
{
    U p = object(kind, name, outer);
    at<int>(p, Dim) = 1;
    at<int>(p, ElemSize) = size;
    at<uint64_t>(p, Flags) = flags | 0x200000000ull;
    at<int>(p, Offset) = offset;
    return p;
}

static U prop(U owner, const char* kind, const std::string& name, int offset, int size, uint32_t flags = 0)
{
    U p = new_property(kind, name, owner, offset, size, flags);
    link(owner, p);
    return p;
}

static U boolean(U owner, const std::string& name, int offset, uint32_t mask, uint32_t flags = 0)
{
    U p = prop(owner, "BoolProperty", name, offset, 4, flags);
    at<uint32_t>(p, BoolMask) = mask;
    return p;
}

static U function(U cls, const std::string& name, int size)
{
    U f = object("Function", name, cls);
    at<int>(f, Size) = size;
    link(cls, f);
    return f;
}

// ---- the game ----------------------------------------------------------------

static U g_pawn, g_npc, g_god_mode, g_return_value;
static int g_calls, g_bad_result;

// Discover only lists functions named like cheats, hence the names.
// UObject::ProcessEvent: thiscall, with a third Result pointer in UE3.
struct FakeObject
{
    void ProcessEvent(U function, void* params, void* result)
    {
        g_calls++;
        g_bad_result += result != nullptr;
        const U self = (U)this, p = (U)params;
        const std::string name = (const char*)(g_name_slots[at<int>(function, Name)] + EntryText);
        if (name == "GodHealth") {
            at<float>(p, 8) = at<float>(self, 0x80);
            if (at<uint32_t>(p, 4)) at<float>(self, 0x80) = at<float>(p, 0);
        } else if (name == "SetGodMode") {
            at<uint32_t>(self, 0x84) = (at<uint32_t>(self, 0x84) & ~1u) | (at<uint32_t>(p, 0) ? 1 : 0);
        } else if (name == "GodGold") {
            at<int>(self, 0x104) += at<int>(p, 0);
        }
    }
};

static U package(const char* name) { return object("Package", name, 0); }

static void world()
{
    // Class is its own class, so it comes before every other class.
    U meta = alloc(0x200);
    add(meta, meta, "Class", 0);
    C["Class"] = meta;
    for (auto* n : { "Object", "Package", "Function", "Enum", "ScriptStruct", "IntProperty", "FloatProperty", "BoolProperty",
                     "ByteProperty", "StrProperty", "NameProperty", "ObjectProperty", "ArrayProperty", "StructProperty" })
        make_class(n, nullptr, 0);
    U core = package("Core"), engine = package("Engine"), game = package("Game");
    at<U>(meta, Outer) = core;
    for (int i = 0; i < 100; i++) make_class("Filler" + std::to_string(i), "Object", engine);

    U canvas = make_class("Canvas", "Object", engine);
    const char* fields[] = { "OrgX", "OrgY", "ClipX", "ClipY" };
    for (int i = 0; i < 4; i++) prop(canvas, "FloatProperty", fields[i], 0x40 + i * 4, 4);

    if (measured) {
        // UE3's classes are states. Guid and Color are what the layout is measured with.
        make_class("Field", "Object", core);
        make_class("Struct", "Field", core);
        make_class("State", "Struct", core);
        at<U>(C["Class"], Super) = C["State"];
        const auto record = [&](const char* name, int size, const char* kind, const char* members, int each) {
            U r = object("ScriptStruct", name, core);
            at<int>(r, Size) = size;
            for (int i = 0; members[i]; i++) prop(r, kind, std::string(1, members[i]), i * each, each);
            return r;
        };
        U guid = record("Guid", 16, "IntProperty", "ABCD", 4);
        record("Color", 4, "ByteProperty", "BGRA", 1);
        U holder = make_class("Holder", "Object", engine);
        at<U>(prop(holder, "StructProperty", "Id", 0x60, 16), Payload) = guid;
    }

    U actor = make_class("Actor", "Object", engine);
    U pawn = make_class("Pawn", "Actor", engine);
    prop(pawn, "FloatProperty", "Health", 0x80, 4);
    g_god_mode = boolean(pawn, "bGodMode", 0x84, 0x1);
    boolean(pawn, "bHidden", 0x84, 0x100);
    U pc = make_class("PlayerController", "Actor", engine);
    prop(pc, "ObjectProperty", "Pawn", 0x60, Ptr);
    U lp = make_class("LocalPlayer", "Object", engine);
    prop(lp, "ObjectProperty", "Actor", 0x60, Ptr);
    U ge = make_class("GameEngine", "Object", engine);
    U players = prop(ge, "ArrayProperty", "GamePlayers", 0x60, Ptr + 8);
    at<U>(players, Payload) = new_property("ObjectProperty", "GamePlayers", players, 0, Ptr);

    U soldier = make_class("Soldier", "Pawn", game);
    prop(soldier, "IntProperty", "HP", 0x100, 4);
    prop(soldier, "IntProperty", "Gold", 0x104, 4);

    U f = function(soldier, "GodHealth", 12);
    prop(f, "FloatProperty", "NewHealth", 0, 4, Parm);
    boolean(f, "bAnnounce", 4, 1, Parm);
    g_return_value = prop(f, "FloatProperty", "ReturnValue", 8, 4, Return);
    boolean(function(soldier, "SetGodMode", 4), "bOn", 0, 1, Parm);
    prop(function(soldier, "GodGold", 4), "IntProperty", "Amount", 0, 4, Parm);
    function(soldier, "GodRefill", 0);
    f = function(soldier, "GodItems", 28);
    for (int i = 0; i < 7; i++) prop(f, "IntProperty", std::string("Item") + char('A' + i), i * 4, 4, Parm);
    prop(function(soldier, "GodWeapon", Ptr), "ObjectProperty", "Weapon", 0, Ptr, Parm);
    for (int i = 0; i < 3; i++) {
        f = function(soldier, std::string("CountThing") + char('A' + i), 4);
        prop(f, "IntProperty", "ReturnValue", 0, 4, Return);
    }
    prop(make_class("Crate", "Actor", game), "IntProperty", "Ammo", 0x60, 4);  // nothing of it is live

    // Neither is a declared property: the engine's default object, and an object of a game class with such a name.
    object("BoolProperty", "Default__BoolProperty", core);
    make_class("ThingProperty", "Object", game);
    U thing = object("ThingProperty", "ThingProperty", object("Pawn", "Holder", game));
    memset((void*)(thing + Outer + 3 * Ptr), 0xFF, 0x80);

    object("Enum", "EStance", game);
    make_class("WidgetBlueprintGeneratedClass", "Class", engine);
    make_class("HudWidget_C", "Object", game, "WidgetBlueprintGeneratedClass");

    // Another soldier comes first, so only following the local player finds the right one.
    g_npc = object("Soldier", "Grunt", game);
    at<int>(g_npc, 0x100) = 5;
    g_pawn = object("Soldier", "Hero", game);
    at<float>(g_pawn, 0x80) = 75;
    at<uint32_t>(g_pawn, 0x84) = 0x100;
    at<int>(g_pawn, 0x100) = 40;
    U control = object("PlayerController", "PlayerController_0", game), local = object("LocalPlayer", "LocalPlayer_0", game);
    U ge0 = object("GameEngine", "GameEngine_0", game);
    at<U>(control, 0x60) = g_pawn;
    at<U>(local, 0x60) = control;
    U data = alloc(16);
    at<U>(data, 0) = local;
    at<Array>(ge0, 0x60) = { data, 1, 4 };
}

// ---- checks ------------------------------------------------------------------

static std::unique_ptr<loathe::Engine> start()
{
    auto e = loathe::engines::make_unreal();
    e->resolve_bindings();
    CHECK(e->ready());
    return e;
}

static std::string id_of(U o)
{
    char buffer[24];
    snprintf(buffer, sizeof buffer, "uobj:0x%llX", (unsigned long long)o);
    return buffer;
}

// The row for owner.member, from the usable rows or the unusable ones.
static json row(const json& found, const std::string& owner, const std::string& member)
{
    for (auto& c : found["categories"])
        for (auto& r : c["items"])
            if (r.value("owner", "") == owner && r.value("member", "") == member) return r;
    for (auto& r : found["unusable"])
        if (r.value("owner", "") == owner && r.value("member", "") == member) return r;
    return json::object();
}

static std::string thrown(const std::function<void()>& fn)
{
    try { fn(); } catch (const std::exception& e) { return e.what(); }
    return "";
}

static std::string slurp(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(in), {} };
}

static void calls_and_values()
{
    auto e = start();
    const auto ref = [](const char* property) { return json{ { "class", "Soldier" }, { "property", property } }; };

    // On/off values share one DWORD. Reading and writing touch only their own bit.
    CHECK(e->read_ref(ref("bGodMode")) == json(false));
    CHECK(e->read_ref(ref("bHidden")) == json(true));
    CHECK(e->write_ref(ref("bGodMode"), true));
    CHECK(at<uint32_t>(g_pawn, 0x84) == 0x101);
    CHECK(e->write_ref(ref("bHidden"), false));
    CHECK(at<uint32_t>(g_pawn, 0x84) == 0x1);
    at<uint32_t>(g_pawn, 0x84) = 0x100;

    const auto invoke = [&](const char* member, json args) {
        return e->invoke({ { "id", id_of(g_pawn) }, { "member", member }, { "args", args } })["result"];
    };
    std::string error = thrown([&] {
        CHECK(invoke("GodHealth", { 42.5, true }) == json(75.0));
        CHECK(at<float>(g_pawn, 0x80) == 42.5f);
        invoke("SetGodMode", { true });
        CHECK(at<uint32_t>(g_pawn, 0x84) == 0x101);
        invoke("GodGold", { 9 });
        CHECK(at<int>(g_pawn, 0x104) == 9);
    });
    if (!error.empty()) printf("call: %s\n", error.c_str());
    CHECK(error.empty());
    CHECK(g_calls == 3);
    CHECK(g_bad_result == 0);

    const auto found = loathe::self::discover_split(e->discover(json::object()));
    const auto hp = row(found, "Soldier", "HP");
    CHECK(hp.value("usable", false));
    CHECK(hp.value("reason", "x").empty());
    CHECK(hp.value("target", "") == "Hero");
    CHECK(hp.value("value", 0) == 40);
    const auto set = row(found, "Soldier", "GodHealth");
    CHECK(set.value("usable", false));
    CHECK(set.value("params", json()) == json::parse(R"([{"name":"NewHealth","type":"float","kind":"number"},{"name":"bAnnounce","type":"bool","kind":"bool"}])"));
    CHECK(set.value("target", "") == "Hero");
    CHECK(set.contains("ref"));
    CHECK(row(found, "Soldier", "SetGodMode").value("argType", "") == "bool");
    CHECK(row(found, "Soldier", "GodGold").value("usable", false));
    CHECK(row(found, "Soldier", "GodRefill").value("score", 0) > set.value("score", 0));
    const auto many = row(found, "Soldier", "GodItems");
    CHECK(!many.value("usable", true));
    CHECK(many.value("reason", "") == reason::needs("more than six values"));
    CHECK(row(found, "Soldier", "GodWeapon").value("reason", "").starts_with("Needs a value Seer cannot supply: "));
    CHECK(row(found, "Crate", "Ammo").value("reason", "") == reason::no_object);
    bool local = false;
    for (auto& c : found["categories"])
        if (c["id"] == "localPlayer")
            for (auto& r : c["items"]) {
                local = true;
                CHECK(r.value("usable", false) && r.value("reason", "x").empty() && r["params"].is_array() && r.value("target", "") == "Hero");
            }
    CHECK(local);

    // An object that is destroyed between listing and clicking is a message, not a crash.
    const int slot = at<int>(g_pawn, Index);
    g_object_slots[slot] = 0;
    CHECK(thrown([&] { invoke("SetGodMode", { true }); }) == "this object is gone");
    CHECK(thrown([&] { e->set({ { "id", id_of(g_pawn) }, { "member", "HP" }, { "value", 1 } }); }) == "this object is gone");
    CHECK(thrown([&] { e->inspect({ { "id", id_of(g_pawn) } }); }) == "this object is gone");
    g_object_slots[slot] = g_pawn;

    const auto dir = std::filesystem::current_path() / "dump";
    e->dump(dir);
    CHECK(slurp(dir / "unreal" / "enums.txt").find("EStance") != std::string::npos);

    std::map<std::string, loathe::types::Type> listed;
    // The dashboard reads values while a dump runs, so the engine is not locked while a type is written.
    std::vector<std::future<nlohmann::json>> reads;
    bool answered = true;
    CHECK(e->types([&](const loathe::types::Type& t) {
        listed[t.name] = t;
        if (answered) {
            reads.push_back(std::async(std::launch::async, [&] { return e->read_ref(ref("HP")); }));
            answered = reads.back().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
        }
    }));
    CHECK(answered);
    CHECK(listed["ASoldier"].base == "APawn");
    CHECK(listed["EStance"].kind == "enum");
    // Function flags are not guessed on UE3, so there are none and no native addresses.
    bool parameters = false;
    for (auto& m : listed["ASoldier"].methods) {
        CHECK(m.flags.empty() && m.rva < 0);
        if (m.name == "GodHealth") parameters = m.params.size() == 3 && m.ret == "float";
    }
    CHECK(parameters);
    const auto facts = e->dump_facts();
    CHECK(facts["layout"]["layout"] == "ue3" && !facts["layout"].contains("UFunction.FunctionFlags"));
    CHECK(facts["missing"].dump().find("Function flags were not found") != std::string::npos);
    CHECK(!facts.contains("GWorld"));
}

static void unmeasured()
{
    // A mask with two bits and a return value without its flag: neither can be measured.
    at<uint32_t>(g_god_mode, BoolMask) = 3;
    at<uint64_t>(g_return_value, Flags) = Parm;
    auto e = start();
    const int before = g_calls;
    const uint32_t bits = at<uint32_t>(g_pawn, 0x84);
    CHECK(!e->write_ref({ { "class", "Soldier" }, { "property", "bHidden" } }, false));
    CHECK(at<uint32_t>(g_pawn, 0x84) == bits);
    CHECK(!thrown([&] { e->invoke({ { "id", id_of(g_pawn) }, { "member", "GodRefill" }, { "args", json::array() } }); }).empty());
    CHECK(g_calls == before);
    const auto found = loathe::self::discover_split(e->discover(json::object()));
    CHECK(row(found, "Soldier", "GodRefill").value("reason", "") == reason::needs("unknown parameters"));
    CHECK(row(found, "Soldier", "HP").value("usable", false));
    at<uint32_t>(g_god_mode, BoolMask) = 1;
    at<uint64_t>(g_return_value, Flags) = Return;
}

static void no_process_event()
{
    std::filesystem::remove("mod_offsets.json");
    loathe::targets::load();
    auto e = start();
    const auto found = loathe::self::discover_split(e->discover(json::object()));
    CHECK(row(found, "Soldier", "GodHealth").value("reason", "") == reason::no_call);
    CHECK(row(found, "Soldier", "HP").value("usable", false));
}

// ---- the engine's texts, and code next to them that uses the tables ----------

static volatile int g_sink;
__declspec(noinline) static void name_code()
{
    OutputDebugStringW(L"Hardcoded name '%s' at index %i was duplicated");
    g_sink = g_names.num + g_decoy.num;
}
// As in A Hat in Time: another text ends right before this one.
static const struct { char before[8]; wchar_t text[28]; } g_object_text = { "DevLive", L"MaxObjectsNotConsideredByGC" };
static volatile int g_narrow_sink;
__declspec(noinline) static void narrow_code()
{
    OutputDebugStringA("SEER_TEST_NARROW_TEXT");  // the form UE4.23 and later use
    g_narrow_sink = 1;
}
__declspec(noinline) static void object_code()
{
    OutputDebugStringW(g_object_text.text);
    g_sink = g_objects.num;
}

// The engine's own facts. The other info() is about the game.
static json facts_of(const loathe::Engine& e) { return e.info(); }

static void other_ways()
{
    const auto tables = [](const loathe::Engine& e) {
        const auto i = facts_of(e);
        return i["GObjects"] == loathe::util::hex((U)&g_objects) && i["GNames"] == loathe::util::hex((U)&g_names);
    };
    auto& kind = loathe::detail::mod().games[0].engine;

    // The engine kind is wrong: the Unreal 3 layout is tried before giving up.
    kind = "ue5";
    auto wrong = start();
    CHECK(facts_of(*wrong)["layout"] == "ue3");
    CHECK(tables(*wrong));
    CHECK(wrong->read_ref({ { "class", "Soldier" }, { "property", "HP" } }) == json(40));
    kind = "ue3";

    const auto narrow = loathe::engines::anchor_slots({ "SEER_TEST_NARROW_TEXT" });
    CHECK(std::find(narrow.begin(), narrow.end(), (U)&g_narrow_sink) != narrow.end());

    // Without the data scan, the engine's texts lead to the same tables.
    SetEnvironmentVariableA("SEER_UNREAL_SKIP", "scan");
    auto anchored = start();
    CHECK(tables(*anchored));
    CHECK(anchored->read_ref({ { "class", "Soldier" }, { "property", "HP" } }) == json(40));

    // A second table that passes too: neither is taken.
    memcpy(g_decoy_slots, g_name_slots, sizeof g_name_slots);
    g_decoy = { (U)g_decoy_slots, g_names.num, g_names.max };
    auto torn = loathe::engines::make_unreal();
    torn->resolve_bindings();
    CHECK(!torn->ready());
    CHECK(facts_of(*torn)["GNames"] == loathe::util::hex(0));
    g_decoy = {};
    SetEnvironmentVariableA("SEER_UNREAL_SKIP", nullptr);
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const auto dir = std::filesystem::temp_directory_path() / ("seer-fake-ue3-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(dir);
    std::filesystem::current_path(dir);

    auto process_event = &FakeObject::ProcessEvent;
    static_assert(sizeof process_event == sizeof(void*));
    memcpy(&g_vtable[2], &process_event, sizeof process_event);
    g_objects.data = (U)g_object_slots;
    g_names.data = (U)g_name_slots;
    name_id("None");
    name_id("ByteProperty");  // entry 1 in every engine
    world();

    auto& mod = loathe::detail::mod();
    mod.games = { { "fake", "Fake UE3", "ue3", {} } };
    mod.game = 0;
    std::ofstream("mod_offsets.json") << R"({"unreal":{"offsets":{"UObject.ProcessEvent":2}}})";
    loathe::targets::load();

    // Calls run on the thread of the game's window: this one.
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = L"UnrealWindow";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"Fake UE3 Game", WS_OVERLAPPEDWINDOW, 40, 40, 320, 200, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(w, SW_SHOWNOACTIVATE);

    name_code();
    narrow_code();
    object_code();
    calls_and_values();
    other_ways();
    unmeasured();
    no_process_event();

    std::error_code ec;
    std::filesystem::current_path(dir.parent_path(), ec);
    std::filesystem::remove_all(dir, ec);
    printf("%d failed\n", g_failed);
    return g_failed ? 1 : 0;
}
