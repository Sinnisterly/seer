// FakeUE-Win64-Shipping.exe <case>: a game whose memory looks like a packaged Unreal game,
// to test Seer's Unreal engine without one. The offsets are the engine's own, taken from
// the PDB-made tables of UE4SS (https://github.com/UE4SS-RE/RE-UE4SS, assets), not from Seer.
//
// Cases: 4.18 4.20 4.24 4.27 5.2 5.3 5.6 5.7 5.8, plus
//   outline   5.4 with name numbers in the name pool (UE_FNAME_OUTLINE_NUMBER)
//   case      5.2 with case-preserving names
//   studio    5.4 with a reordered object table, moved UObject fields and none of
//             the PlayerController functions whose flags Seer knows
//   blind     5.3 where the dump's extras cannot be verified
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "version.lib")

using U = uintptr_t;

struct Family
{
    bool flat, pool, ffield;
    int index, cls, name, outer, base;          // UObject
    int super, children, child_props, size;     // UStruct, UField::Next is at base
    int ff_next, ff_name, ffc_name;             // FField, FFieldClass
    int dim, offset, own;                       // FProperty: ArrayDim, Offset_Internal, first byte after it
    int inner;                                  // FArrayProperty::Inner
    int func_flags, item_object;
    int data, max, num, max_chunks, num_chunks, table;  // object table
    bool enum_split, doubles;
    int name_text, name_bytes;                  // where text starts in a pool entry, sizeof(FName)
    int process_event;
} F;

template <class T> T& at(U a, int64_t off) { return *reinterpret_cast<T*>(a + off); }
static U alloc(size_t n) { return (U)calloc(1, n); }

// ---- code ---------------------------------------------------------------------------

// Where the engine keeps these in UClass. UFunction's are relative to FunctionFlags.
constexpr int CastFlags = 0x100, DefaultObject = 0x180, NumParms = 4, ParmsSize = 6, ReturnOffset = 8, Func = 0x28;
static bool g_blind;

// Native thunks, the script interpreter, GWorld and two more slots for a World: a cache
// the code never reads, and a twin it reads as often as GWorld, filled in the blind case.
template <int N> __declspec(noinline) void Thunk() { OutputDebugStringA(N ? N == 1 ? "one" : "two" : "none"); }
static volatile U g_world, g_cached_world, g_twin_world;
template <int N> __declspec(noinline) void UseWorld() { if (g_world == N) OutputDebugStringA("world"); }
template <int N> __declspec(noinline) void UseTwin() { if (g_twin_world == N) OutputDebugStringA("twin"); }

// Native functions with known callers, for "used by": a thunk calls its real function and a helper.
static volatile int g_ran;
__declspec(noinline) void Helper() { g_ran = g_ran + 1; }
__declspec(noinline) void RealOne() { g_ran = g_ran + 2; }
__declspec(noinline) void RealTwo() { RealOne(); g_ran = g_ran + 3; }
__declspec(noinline) void PlainCaller() { RealOne(); g_ran = g_ran + 4; }
__declspec(noinline) void ExecOne() { Helper(); RealOne(); g_ran = g_ran + 5; }
__declspec(noinline) void ExecTwo() { Helper(); RealTwo(); g_ran = g_ran + 6; }

// ---- names ----------------------------------------------------------------

alignas(16) static uint8_t g_name_pool[0x10 + 8 * 64];  // FNamePool: lock, CurrentBlock, CurrentByteCursor, Blocks
static void* g_names_ptr;                               // UE4.18 to 4.22: TNameEntryArray*
static std::map<std::string, int> g_ids;
static int g_count;

static int pool_put(const void* data, size_t n)
{
    const int stride = F.name_text == 2 ? 2 : 4;
    int& block = at<int>((U)g_name_pool, 8);
    int& cursor = at<int>((U)g_name_pool, 12);
    U* blocks = &at<U>((U)g_name_pool, 0x10);
    n = (n + stride - 1) / stride * stride;
    if (!blocks[0]) blocks[0] = alloc(65536 * stride);
    if (cursor + n > size_t(65536 * stride)) blocks[++block] = alloc(65536 * stride), cursor = 0;
    const int id = block << 16 | cursor / stride;
    memcpy((void*)(blocks[block] + cursor), data, n);
    cursor += (int)n;
    return id;
}

static int name_id(const std::string& s)
{
    if (auto it = g_ids.find(s); it != g_ids.end()) return it->second;
    int id;
    if (F.pool) {
        uint8_t e[256]{};
        const bool keep_case = F.name_text == 6;
        const uint16_t header = keep_case ? uint16_t(s.size() << 1) : uint16_t(s.size() << 6 | (s.size() * 7 % 31) << 1);
        if (keep_case) *(int*)e = 0x1234;
        *(uint16_t*)(e + F.name_text - 2) = header;
        memcpy(e + F.name_text, s.data(), s.size());
        id = pool_put(e, F.name_text + s.size());
    } else {
        id = g_count++;
        if (!g_names_ptr) g_names_ptr = (void*)alloc(8 * 128 + 8);
        U* chunks = (U*)g_names_ptr;
        if (!chunks[id / 16384]) chunks[id / 16384] = alloc(16384 * 8), at<int>((U)g_names_ptr, 8 * 128 + 4) = id / 16384 + 1;
        U e = alloc(0x10 + s.size() + 1);
        at<int>(e, 0) = id << 1;
        memcpy((void*)(e + 0x10), s.data(), s.size());
        at<U>(chunks[id / 16384], id % 16384 * 8) = e;
        at<int>((U)g_names_ptr, 8 * 128) = g_count;
    }
    return g_ids[s] = id;
}

static void put_name(U where, const std::string& s, int number = -1)
{
    const int id = name_id(s);
    if (F.name_bytes == 4) {
        at<int>(where, 0) = id;
        if (number >= 0) {  // an entry without text: which name, which number
            uint8_t e[10]{};
            *(int*)(e + 2) = id, *(int*)(e + 6) = number + 1;
            at<int>(where, 0) = pool_put(e, sizeof e);
        }
        return;
    }
    at<int>(where, 0) = id;
    if (F.name_bytes == 12) at<int>(where, 4) = id, at<int>(where, 8) = number + 1;
    else at<int>(where, 4) = number + 1;
}

// ---- objects ----------------------------------------------------------------

alignas(16) static uint8_t g_objects[0x100];
static std::vector<U> g_all;
static U g_vtable[90];
static std::map<std::string, U> C, S;  // classes and structs by name
static U g_core, g_engine, g_game;

static void add(U o, U cls, const std::string& name, U outer, int number = -1)
{
    at<U>(o, 0) = (U)g_vtable;
    at<int>(o, F.index) = (int)g_all.size();
    at<U>(o, F.cls) = cls;
    put_name(o + F.name, name, number);
    at<U>(o, F.outer) = outer;
    g_all.push_back(o);
}
static U object(const char* cls, const std::string& name, U outer, int number = -1)
{
    U o = alloc(at<int>(C.at(cls), F.size) + 0x40);
    add(o, C.at(cls), name, outer, number);
    return o;
}

static U make_class(const char* name, const char* super, U package)
{
    U c = C.count(name) ? C[name] : (C[name] = alloc(0x300));
    add(c, C["Class"], name, package);
    at<U>(c, F.super) = super ? C.at(super) : 0;
    at<int>(c, F.size) = super ? at<int>(C.at(super), F.size) : F.base;
    at<int>(c, F.size + 4) = 8;  // MinAlignment
    return c;
}

static U field_class(const std::string& name)
{
    static std::map<std::string, U> made;
    U& c = made[name];
    if (!c) c = alloc(0x80), at<U>(c, 0) = F.ffc_name ? (U)g_vtable : 0, put_name(c + F.ffc_name, name);
    return c;
}

static U new_property(const std::string& type, const std::string& name, U owner, int offset, int size)
{
    U p = alloc(0x100);
    if (F.ffield) {
        at<U>(p, 0) = (U)g_vtable;
        at<U>(p, 8) = field_class(type);
        at<U>(p, 0x10) = owner | (F.ff_next == 0x18);  // FFieldVariant, tagged since 5.1.1
        at<uint8_t>(p, 0x18) = F.ff_next != 0x18;
        put_name(p + F.ff_name, name);
    } else {
        if (!C.count(type)) make_class(type.c_str(), "Property", g_core);
        add(p, C[type], name, owner);
    }
    at<int>(p, F.dim) = 1;
    at<int>(p, F.dim + 4) = size;
    at<uint64_t>(p, F.dim + 8) = 0x41000201;
    at<int>(p, F.offset) = offset;
    return p;
}

// Links to the end of the list, as the engine does for a class it registers.
static void link(U owner, U item, bool property)
{
    const bool field = property && F.ffield;
    const int next = field ? F.ff_next : F.base;
    U* slot = &at<U>(owner, field ? F.child_props : F.children);
    while (*slot) slot = &at<U>(*slot, next);
    *slot = item;
}

static U prop(U owner, const std::string& type, const std::string& name, int offset, int size, uint64_t flags = 0)
{
    U p = new_property(type, name, owner, offset, size);
    if (flags) at<uint64_t>(p, F.dim + 8) = flags;
    link(owner, p, true);
    if (flags & 0x80) {  // a parameter: the function counts them
        ++at<uint8_t>(owner, F.func_flags + NumParms);
        auto& end = at<uint16_t>(owner, F.func_flags + ParmsSize);
        if (offset + size > end) end = uint16_t(offset + size);
        if (flags & 0x400) at<uint16_t>(owner, F.func_flags + ReturnOffset) = uint16_t(offset);
    }
    if (int end = offset + size; at<int>(owner, F.size) < end) at<int>(owner, F.size) = end;
    return p;
}
static void bits(U p, uint8_t mask) { at<uint8_t>(p, F.own) = 1, at<uint8_t>(p, F.own + 1) = 0, at<uint8_t>(p, F.own + 2) = mask, at<uint8_t>(p, F.own + 3) = mask == 1 ? 0xFF : mask; }
static void refers(U p, U what) { at<U>(p, F.own) = what; }

static U make_struct(const char* name, U package)
{
    U s = S[name] = alloc(0x200);
    add(s, C["ScriptStruct"], name, package);
    at<int>(s, F.size + 4) = 4;
    return s;
}

static U function(U owner, const char* name, uint32_t flags)
{
    U f = alloc(0x200);
    add(f, C["Function"], name, owner);
    link(owner, f, false);
    at<uint32_t>(f, F.func_flags) = flags;
    at<uint16_t>(f, F.func_flags + ReturnOffset) = 0xFFFF;
    static int made;
    void (*code)() = !(flags & 0x400) ? (g_blind && ++made % 2 ? &Thunk<2> : &Thunk<0>) : &Thunk<1>;
    at<U>(f, F.func_flags + Func) = (U)code;
    return f;
}
enum : uint64_t { Parm = 0x80, Out = 0x100, Return = 0x400 | 0x100 | 0x80 };

// ---- calls ------------------------------------------------------------------------

static U g_set_health, g_shift, g_double, g_pawn, g_crash;
static DWORD g_main;
static int g_wrong_thread;

static __declspec(noinline) void run(U o, U f, uint8_t* p)
{
    if (GetCurrentThreadId() != g_main) g_wrong_thread++;
    if (f == g_set_health) {  // float SetHealth(float NewHealth, bool bAnnounce, FString Label)
        float& health = at<float>(o, F.base + 0x40);
        const float old = health;
        if (p[4] && at<int>((U)p, 0x10) == 5 && !wcscmp(at<const wchar_t*>((U)p, 8), L"heal")) health = at<float>((U)p, 0);
        at<float>((U)p, 0x18) = old;
    } else if (f == g_shift) {  // FVector Shift(FVector By)
        for (int i = 0; i < 3; i++)
            if (F.doubles) at<double>((U)p, 24 + i * 8) = at<double>((U)p, i * 8) * 2;
            else at<float>((U)p, 12 + i * 4) = at<float>((U)p, i * 4) * 2;
    } else if (f == g_double) at<int64_t>((U)p, 8) = at<int64_t>((U)p, 0) * 2;
}

// What the real one does first: look at two bits of the function's flags.
template <int Flags> __declspec(noinline) void ProcessEvent(U o, U f, uint8_t* params)
{
    if (!(at<uint32_t>(f, Flags) & 0x400)) { OutputDebugStringA("script"); g_wrong_thread += 0; }
    if (at<uint32_t>(f, Flags) & 0x400000) OutputDebugStringA("out");
    run(o, f, params);
}
template <int Flags> __declspec(noinline) void Decoy(U, U f, uint8_t*)
{
    if (at<uint32_t>(f, Flags) & 0x400) OutputDebugStringA("decoy");
}
static __declspec(noinline) void Plain(U o, U, uint8_t*) { if (!o) OutputDebugStringA("plain"); }

template <int Flags> void fill_vtable(int event)
{
    for (auto& v : g_vtable) v = (U)&Plain;
    g_vtable[event - 5] = (U)&Decoy<Flags>;
    g_vtable[event] = (U)&ProcessEvent<Flags>;
}

// ---- the game -----------------------------------------------------------------------

static void world()
{
    name_id("None");
    name_id("ByteProperty");
    for (int i = 0; i < 9000; i++) name_id("EngineName" + std::to_string(i));  // a real game has over 100,000
    C["Class"] = alloc(0x300), C["Package"] = alloc(0x300);
    auto package = [](const char* n) { U p = alloc(0x100); add(p, C["Package"], n, 0); return p; };
    g_core = package("/Script/CoreUObject");
    make_class("Object", nullptr, g_core);
    at<int>(C["Object"], F.size + 4) = 1;  // no properties, so no more than a byte
    make_class("Field", "Object", g_core), at<int>(C["Field"], F.size) = F.base + 8;
    make_class("Struct", "Field", g_core), at<int>(C["Struct"], F.size) = F.func_flags;
    make_class("Class", "Struct", g_core), make_class("ScriptStruct", "Struct", g_core), make_class("Function", "Struct", g_core);
    make_class("Enum", "Field", g_core), make_class("Package", "Object", g_core);
    if (!F.ffield) make_class("Property", "Field", g_core);
    g_engine = package("/Script/Engine");
    g_game = package("/Script/ShooterGame");
    for (int i = 0; i < 60; i++) make_class(("Filler" + std::string(1, char('A' + i % 26)) + char('A' + i / 26)).c_str(), "Object", g_engine);

    const char* real = F.doubles ? "DoubleProperty" : "FloatProperty";
    const int w = F.doubles ? 8 : 4;
    U guid = make_struct("Guid", g_core);
    for (int i = 0; i < 4; i++) prop(guid, "IntProperty", std::string(1, char('A' + i)), i * 4, 4);
    U color = make_struct("Color", g_core);
    for (int i = 0; i < 4; i++) prop(color, "ByteProperty", std::string(1, "BGRA"[i]), i, 1);
    U vector = make_struct("Vector", g_core);
    for (int i = 0; i < 3; i++) prop(vector, real, std::string(1, char('X' + i)), i * w, w);
    U stats = make_struct("PlayerStats", g_game);
    prop(stats, "FloatProperty", "Stamina", 0, 4), prop(stats, "IntProperty", "Level", 4, 4);

    // enum class EWeapon { Fist, Rifle, Rocket = 10 }
    U weapon_enum = object("Enum", "EWeapon", g_game);
    const char* names[] = { "EWeapon::Fist", "EWeapon::Rifle", "EWeapon::Rocket" };
    const int64_t values[] = { 0, 1, 10 };
    if (F.enum_split) {
        U n = alloc(64), v = alloc(64);
        for (int i = 0; i < 3; i++) put_name(n + i * F.name_bytes, names[i]), at<int64_t>(v, i * 8) = values[i];
        at<U>(weapon_enum, F.base + 0x18) = n | 1, at<U>(weapon_enum, F.base + 0x20) = v | 1, at<int>(weapon_enum, F.base + 0x28) = 3;
    } else {
        const int stride = (F.name_bytes + 7) / 8 * 8 + 8;
        U n = alloc(128);
        // Before 4.15 the value is one byte, and the rest of its eight bytes is left over memory.
        const uint64_t junk = F.flat ? 0x1e93590000 : 0;
        for (int i = 0; i < 3; i++) put_name(n + i * stride, names[i]), at<uint64_t>(n, i * stride + stride - 8) = junk | values[i];
        at<U>(weapon_enum, F.base + 0x18) = n, at<int>(weapon_enum, F.base + 0x20) = 3, at<int>(weapon_enum, F.base + 0x24) = 4;
    }

    const int b = F.base;
    U canvas = make_class("Canvas", "Object", g_engine);
    const char* fields[] = { "OrgX", "OrgY", "ClipX", "ClipY" };
    for (int i = 0; i < 4; i++) prop(canvas, "FloatProperty", fields[i], b + i * 4, 4);
    U actor = make_class("Actor", "Object", g_engine);
    bits(prop(actor, "BoolProperty", "bHidden", b, 1), 4);
    bits(prop(actor, "BoolProperty", "bCanBeDamaged", b, 1), 8);
    prop(actor, "FloatProperty", "CustomTimeDilation", b + 4, 4);
    prop(actor, "NameProperty", "NetDriverName", b + 8, F.name_bytes);
    prop(actor, "FloatProperty", "InitialLifeSpan", b + 0x20, 4), prop(actor, "FloatProperty", "LifeSpan", b + 0x24, 4);
    U weapon = make_class("Weapon", "Actor", g_game);
    prop(weapon, "IntProperty", "Ammo", b + 0x18, 4);
    U kind = prop(weapon, "EnumProperty", "Kind", b + 0x1C, 1);
    refers(kind, 0), at<U>(kind, F.own + 8) = weapon_enum;
    at<U>(prop(weapon, "ByteProperty", "Slot", b + 0x1D, 1), F.own) = 0;
    at<U>(prop(weapon, "ByteProperty", "Mode", b + 0x1E, 1), F.own) = weapon_enum;

    U pawn = make_class("Pawn", "Actor", g_engine);
    U health = prop(pawn, "FloatProperty", "Health", b + 0x40, 4);
    prop(pawn, "Int64Property", "Gold", b + 0x48, 8);
    refers(prop(pawn, "StructProperty", "Stats", b + 0x50, 8), stats);
    refers(prop(pawn, "StructProperty", "Location", b + 0x58, 3 * w), vector);
    U scores = prop(pawn, "ArrayProperty", "Scores", b + 0x70, 16);
    at<U>(scores, F.inner) = new_property("IntProperty", "Scores", scores, 0, 4);
    U guns = prop(pawn, "ArrayProperty", "Weapons", b + 0x80, 16);
    at<U>(guns, F.inner) = new_property("ObjectProperty", "Weapons", guns, 0, 8);
    refers(at<U>(guns, F.inner), weapon);
    U ammo = prop(pawn, "MapProperty", "AmmoById", b + 0x90, 80);
    at<U>(ammo, F.own) = new_property("IntProperty", "AmmoById_Key", ammo, 0, 4);
    at<U>(ammo, F.own + 8) = new_property("IntProperty", "AmmoById", ammo, 4, 4);
    prop(pawn, "StrProperty", "Title", b + 0xE0, 16);
    refers(prop(pawn, "ObjectProperty", "Weapon", b + 0xF0, 8), weapon);
    U god_mode = prop(pawn, "BoolProperty", "bGodMode", b + 0xF8, 1);
    bits(god_mode, 1);
    U unlocked = prop(pawn, "SetProperty", "Unlocked", b + 0x100, 80);
    at<U>(unlocked, F.own) = new_property("IntProperty", "Unlocked", unlocked, 0, 4);

    prop(pawn, "IntProperty", "MP", b + 0x150, 4);
    g_set_health = function(pawn, "SetHealth", 0x04020400);
    prop(g_set_health, "FloatProperty", "NewHealth", 0, 4, Parm);
    bits(prop(g_set_health, "BoolProperty", "bAnnounce", 4, 1, Parm), 1);
    prop(g_set_health, "StrProperty", "Label", 8, 16, Parm);
    prop(g_set_health, "FloatProperty", "ReturnValue", 0x18, 4, Return);
    g_shift = function(pawn, "Shift", 0x04C20400);
    refers(prop(g_shift, "StructProperty", "By", 0, 3 * w, Parm), vector);
    refers(prop(g_shift, "StructProperty", "ReturnValue", 3 * w, 3 * w, Return), vector);
    // Blueprint events: not native, so their Func is the script interpreter.
    prop(function(pawn, "OnDamaged", 0x08020800), "FloatProperty", "Amount", 0, 4, Parm);
    prop(function(pawn, "OnHealed", 0x08420800), "FloatProperty", "Amount", 0, 4, Parm | Out);
    U library = make_class("MathLibrary", "Object", g_game);
    g_double = function(library, "Double", 0x14022401);
    prop(g_double, "Int64Property", "Value", 0, 8, Parm), prop(g_double, "Int64Property", "ReturnValue", 8, 8, Return);

    U pc = make_class("PlayerController", "Actor", g_engine);
    refers(prop(pc, "ObjectProperty", "Pawn", b + 0x18, 8), pawn);
    const bool unknown = F.index == 8;  // studio
    function(pc, unknown ? "WasKeyPressed" : "WasInputKeyJustPressed", 0x54020401);
    function(pc, unknown ? "Talk" : "ToggleSpeaking", 0x20600), function(pc, unknown ? "Travel" : "SwitchLevel", 0x20600);
    U lp = make_class("LocalPlayer", "Object", g_engine);
    refers(prop(lp, "ObjectProperty", "PlayerController", b + 8, 8), pc);
    U gi = make_class("GameInstance", "Object", g_engine);
    U players = prop(gi, "ArrayProperty", "LocalPlayers", b + 8, 16);
    at<U>(players, F.inner) = new_property("ObjectProperty", "LocalPlayers", players, 0, 8);
    refers(at<U>(players, F.inner), lp);
    prop(gi, "IntProperty", "Money", b + 0x20, 4);
    U gvc = make_class("GameViewportClient", "Object", g_engine);
    refers(prop(gvc, "ObjectProperty", "GameInstance", b + 8, 8), gi);
    make_class("Level", "Object", g_engine), make_class("Crate", "Actor", g_game);
    make_class("BlueprintGeneratedClass", "Class", g_engine);
    prop(make_class("MoveComp", "Object", g_engine), "FloatProperty", "MaxSpeed", b, 4);
    function(make_class("Turret", "Actor", g_game), "Fire", 0x04020400);

    // What Discover has to find, and what it has to leave out.
    for (int i = 0; i < 12; i++) make_class(("Player" + std::string(1, char('A' + i)) + "Thing").c_str(), "Actor", g_engine);
    U hero_class = make_class("HeroCharacter", "Pawn", g_game);
    prop(hero_class, "IntProperty", "HP", b + 0x158, 4), prop(hero_class, "IntProperty", "MaxHP", b + 0x15C, 4);
    U god = function(hero_class, "SetGodMode", 0x04020400);
    bits(prop(god, "BoolProperty", "bOn", 0, 1, Parm), 1);
    prop(function(hero_class, "GiveGodItem", 0x04020400), "IntProperty", "Count", 0, 4, Parm);
    function(hero_class, "ExecuteUbergraph_GodHero", 0x04020400), function(hero_class, "ReceiveDebugTick", 0x04020400);
    U blueprint_class = C["BP_Hero_C"] = alloc(0x300);
    add(blueprint_class, C["BlueprintGeneratedClass"], "BP_Hero_C", package("/Game/BP_Hero"));
    at<U>(blueprint_class, F.super) = hero_class, at<int>(blueprint_class, F.size) = at<int>(hero_class, F.size);
    at<int>(blueprint_class, F.size + 4) = 8;
    prop(blueprint_class, "IntProperty", "Coins", b + 0x160, 4);
    // Blueprint events have none of public, private and protected, and a Blueprint-heavy
    // game has more of them than native functions. One keeps a return offset of its own.
    for (int i = 0; i < 30; i++) {
        U f = function(blueprint_class, ("BndEvt_" + std::to_string(i)).c_str(), 0x08000000);
        if (i == 0) at<uint16_t>(f, F.func_flags + ReturnOffset) = 4;
    }
    U user_widget = make_class("UserWidget", "Object", package("/Script/UMG"));
    prop(make_class("HeroHealthBar", "UserWidget", g_game), "IntProperty", "MaxHP", at<int>(user_widget, F.size), 4);
    U anim = make_class("AnimInstance", "Object", g_engine);
    prop(make_class("HeroAnimator", "AnimInstance", g_game), "FloatProperty", "JumpExp", at<int>(anim, F.size), 4);
    U cheats = make_class("CheatManager", "Object", g_engine);
    function(cheats, "God", 0x04020400);
    U hero_cheats = make_class("HeroCheatManager", "CheatManager", g_game);
    function(hero_cheats, "ForceGetItem", 0x04020400);
    prop(function(hero_cheats, "AddMoney", 0x04020400), "IntProperty", "Amount", 0, 4, Parm);

    kind = prop(function(hero_cheats, "GiveGodWeapon", 0x04020400), "EnumProperty", "Kind", 0, 1, Parm);
    at<U>(kind, F.own + 8) = weapon_enum;
    // Blueprint code that names properties and functions, and one damaged Script array.
    auto script = [&](const char* name, std::vector<std::pair<int, U>> code, int extra = 0) {
        U f = function(C["BP_Hero_C"], name, 0x08000000), data = alloc(128);
        int n = 0;
        for (auto [op, pointer] : code) {
            at<uint8_t>(data, n++) = (uint8_t)op;
            if (pointer) at<U>(data, n) = pointer, n += sizeof(U);
        }
        at<uint8_t>(data, n++) = 0x53;  // EX_EndOfScript
        at<U>(f, F.size + 8) = data, at<int>(f, F.size + 16) = n + extra, at<int>(f, F.size + 20) = n;
    };
    script("UseWrite", { { 0x0F, health }, { 0x01, health } });
    script("UseRead", { { 0x01, health } });
    script("UseBool", { { 0x14, 0 }, { 0x01, god_mode } });
    script("UseCall", { { 0x1C, g_set_health }, { 0x16, 0 } });
    script("Damaged", { { 0x01, health } }, 64);
    make_class("Relay", "Object", g_engine), C.erase("Relay");  // an engine class of the same name, which loses to the game's
    U relay = make_class("Relay", "Object", g_game);
    U one = function(relay, "RelayOne", 0x04020401), two = function(relay, "RelayTwo", 0x04020401);
    at<U>(one, F.func_flags + Func) = (U)&ExecOne, at<U>(two, F.func_flags + Func) = (U)&ExecTwo;
    PlainCaller();
    make_class("WidgetBlueprintGeneratedClass", "Class", g_engine);
    U hud = alloc(0x300);
    add(hud, C["WidgetBlueprintGeneratedClass"], "HudWidget_C", package("/Game/Hud"));
    at<U>(hud, F.super) = user_widget, at<int>(hud, F.size) = at<int>(user_widget, F.size);
    at<int>(hud, F.size + 4) = 8;

    object("Function", "Default__Function", g_core);  // every game has this blank one: no flags and no code
    U default_pawn = object("Pawn", "Default__Pawn", g_engine);
    U default_math = object("MathLibrary", "Default__MathLibrary", g_game), default_turret = object("Turret", "Default__Turret", g_game);
    at<U>(C["Pawn"], DefaultObject) = default_pawn;
    at<U>(C["MathLibrary"], DefaultObject) = default_math, at<U>(C["Turret"], DefaultObject) = default_turret;
    const std::pair<const char*, uint64_t> casts[] = { { "Class", 0x29 }, { "ScriptStruct", 0x19 }, { "Function", 0x80009 },
                                                      { "Package", 0x400000000 }, { "Actor", 0x1000000000 } };
    for (auto& [name, bits] : casts) at<uint64_t>(C[name], CastFlags) = bits;
    make_class("World", "Object", g_engine);
    g_world = object("World", "Arena", g_game);
    g_cached_world = object("World", "Menu", g_game);
    if (g_blind) g_twin_world = g_cached_world;
    // Templates come before the live component: a default subobject and a Blueprint component template.
    at<float>(object("MoveComp", "CharMoveComp", default_pawn), b) = 100;
    U blueprint = C["BP_Hero_C"];
    at<float>(object("MoveComp", "Move_GEN_VARIABLE", blueprint), b) = 200;
    U level = object("Level", "PersistentLevel", g_game);
    for (int i = 0; i < 70000; i++) object("Crate", "Crate", level, i);  // more than one chunk of objects
    U rifle = object("Weapon", "Rifle", level, 3), pistol = object("Weapon", "Pistol", level);
    at<int>(rifle, b + 0x18) = 30, at<int>(pistol, b + 0x18) = 12, at<uint8_t>(rifle, b + 0x1C) = 1;
    U p = g_pawn = object("Pawn", "Hero", level, 0);
    at<uint8_t>(p, b) = 8 | 1;
    at<float>(p, b + 4) = 1;
    put_name(p + b + 8, "GameNetDriver", 6);
    at<float>(p, b + 0x40) = 75.5f, at<int64_t>(p, b + 0x48) = 9007199254740993;
    at<float>(p, b + 0x50) = 50, at<int>(p, b + 0x54) = 7;
    for (int i = 0; i < 3; i++)
        if (F.doubles) at<double>(p, b + 0x58 + i * 8) = 100.25 * (i + 1);
        else at<float>(p, b + 0x58 + i * 4) = 100.25f * (i + 1);
    at<float>(object("MoveComp", "CharMoveComp", p), b) = 600;
    U champion = object("BP_Hero_C", "Champion", level);
    at<int>(champion, b + 0x158) = 40, at<int>(champion, b + 0x15C) = 90, at<int>(champion, b + 0x160) = 250;
    object("HeroCheatManager", "Cheats", level);
    U data = alloc(64);
    at<int>(data, 0) = 11, at<int>(data, 4) = 22, at<int>(data, 8) = 33;
    at<U>(p, b + 0x70) = data, at<int>(p, b + 0x78) = 3, at<int>(p, b + 0x7C) = 8;
    data = alloc(64), at<U>(data, 0) = rifle, at<U>(data, 8) = pistol;
    at<U>(p, b + 0x80) = data, at<int>(p, b + 0x88) = 2, at<int>(p, b + 0x8C) = 4;
    auto sparse = [&](int where, std::vector<int> e, int stride) {
        U d = alloc(256);
        const int n = (int)e.size() / stride;
        for (int i = 0; i < n; i++) {
            for (int k = 0; k < stride; k++) at<int>(d, (i * (stride + 2) + k) * 4) = e[i * stride + k];
            at<int>(d, (i * (stride + 2) + stride) * 4) = i - 1;
        }
        at<U>(p, where) = d, at<int>(p, where + 8) = n, at<int>(p, where + 12) = 4;
        at<uint32_t>(p, where + 16) = (1u << n) - 1, at<int>(p, where + 40) = n, at<int>(p, where + 44) = 128;
        at<int>(p, where + 48) = -1, at<int>(p, where + 72) = 1;
    };
    sparse(b + 0x90, { 1, 90, 7, 120 }, 2), sparse(b + 0x100, { 5, 6 }, 1);
    static wchar_t title[] = L"Captain";
    at<wchar_t*>(p, b + 0xE0) = title, at<int>(p, b + 0xE8) = 8, at<int>(p, b + 0xEC) = 8;
    at<U>(p, b + 0xF0) = rifle;
    U control = object("PlayerController", "PlayerController", level, 0), local = object("LocalPlayer", "LocalPlayer", g_game, 0);
    U instance = object("GameInstance", "GameInstance", g_game, 0), viewport = object("GameViewportClient", "GameViewportClient", g_game, 0);
    at<U>(control, b + 0x18) = p, at<U>(local, b + 8) = control;
    data = alloc(8), at<U>(data, 0) = local, at<U>(instance, b + 8) = data, at<int>(instance, b + 16) = at<int>(instance, b + 20) = 1;
    at<U>(viewport, b + 8) = instance;
}

static void publish()
{
    const int n = (int)g_all.size(), size = 0x18, per = F.flat ? 2 << 20 : 65536, chunks = (n + per - 1) / per, room = F.flat ? 1 : 33;
    U table = (U)g_objects + F.table, list = alloc(room * 8);
    for (int c = 0; c < chunks; c++) at<U>(list, c * 8) = (U)VirtualAlloc(nullptr, size_t(F.flat ? n : per) * size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    for (int i = 0; i < n; i++) at<U>(at<U>(list, i / per * 8), size_t(i % per) * size + F.item_object) = g_all[i];
    if (F.flat) { at<U>(table, 0) = at<U>(list, 0), at<int>(table, 8) = per, at<int>(table, 12) = n; return; }
    at<U>(table, F.data) = list;
    at<int>(table, F.max) = room * per, at<int>(table, F.num) = n, at<int>(table, F.max_chunks) = room, at<int>(table, F.num_chunks) = chunks;
}

int main(int argc, char** argv)
{
    const std::string v = argc > 1 ? argv[1] : "5.3";
    const bool old = v == "4.18" || v == "4.20" || v == "4.24", u425 = v == "4.27" || v == "5.2" || v == "case";
    const int s = v == "4.24" || !old ? 0x10 : 0;  // FStructBaseChain
    F = { v == "4.18", v != "4.18" && v != "4.20", !old,
          0x0C, 0x10, 0x18, 0x20, 0x28,
          0x30 + s, 0x38 + s, 0x50, old ? 0x40 + s : 0x58,
          u425 ? 0x20 : 0x18, u425 ? 0x28 : 0x20, v == "5.8" ? 8 : 0,
          u425 ? 0x38 : 0x30, u425 ? 0x4C : 0x44, u425 ? 0x78 : 0x70,
          old ? 0x70 : 0x78,
          old ? 0x88 + s : 0xB0, v == "5.7" || v == "5.8" ? 8 : 0,
          0, 0x10, 0x14, 0x18, 0x1C, 0x10,
          v == "5.7" || v == "5.8", v[0] == '5' || v == "case" || v == "outline" || v == "studio",
          2, 8, old ? 0x42 : v == "4.27" ? 0x44 : 0x4D };
    if (v == "5.8") F.data = 0, F.num = 8, F.max = 0xC, F.num_chunks = 0x10, F.max_chunks = 0x14, F.table = 0;
    if (v == "outline") F.name_bytes = 4;
    if (v == "case") {  // a 12 byte FName pushes what follows it
        F.name_text = 6, F.name_bytes = 12, F.outer += 8, F.base += 8, F.super += 8, F.children += 8, F.child_props += 8, F.size += 8, F.func_flags += 8;
        F.own += 8, F.inner += 8;
    }
    if (v == "studio") {  // index, name, outer and class swapped, table reordered
        F.index = 8, F.name = 0x10, F.outer = 0x18, F.cls = 0x20;
        F.data = 0x18, F.max = 0x10, F.num = 0, F.max_chunks = 0x14, F.num_chunks = 0x20;
    }
    g_blind = v == "blind";
    g_main = GetCurrentThreadId();
    if (F.func_flags == 0x88) fill_vtable<0x88>(F.process_event);
    else if (F.func_flags == 0x98) fill_vtable<0x98>(F.process_event);
    else if (F.func_flags == 0xB8) fill_vtable<0xB8>(F.process_event);
    else fill_vtable<0xB0>(F.process_event);
    DWORD handle = 0;
    GetFileVersionInfoSizeW(L"kernel32.dll", &handle);  // imports version.dll, so Seer loads
    world();
    if (v != "never") publish();  // "never": the object table stays empty

    // The code a game reads GWorld with.
    UseWorld<1>(), UseWorld<2>(), UseWorld<3>(), UseWorld<4>(), UseWorld<5>(), UseWorld<6>();
    UseTwin<1>(), UseTwin<2>(), UseTwin<3>(), UseTwin<4>(), UseTwin<5>(), UseTwin<6>();
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wcscpy(wcsrchr(path, L'\\') + 1, L"world.txt");
    if (FILE* out = _wfopen(path, L"w")) {
        fprintf(out, "%llu", (unsigned long long)((U)&g_world - (U)GetModuleHandleW(nullptr)));
        fclose(out);
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW, wc.hInstance = GetModuleHandleW(nullptr), wc.lpszClassName = L"UnrealWindow";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"Fake Unreal Game", WS_OVERLAPPEDWINDOW, 40, 40, 320, 200, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(w, SW_SHOWNOACTIVATE);
    for (const ULONGLONG end = GetTickCount64() + 120000; GetTickCount64() < end && !g_wrong_thread;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT || !IsWindow(w)) return 0;
            DispatchMessageW(&m);
        }
        Sleep(5);
    }
    return g_wrong_thread ? 3 : 0;
}
