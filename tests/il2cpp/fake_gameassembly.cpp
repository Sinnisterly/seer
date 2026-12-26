// A fake GameAssembly.dll for testing Seer's IL2CPP engine without a real IL2CPP
// game. It exports the il2cpp_* functions Seer uses, with a tiny object model laid
// out like the real runtime (object header, strings, arrays, boxed values, struct
// field offsets that include the header). Like Unity, calls into the Unity API
// throw unless they come from the main thread.
//
// Game content: a Player GameObject with Transform and Player components, a World
// object with a child, a plain GameManager kept in a static field of Globals.
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace {

constexpr size_t P = sizeof(void*);
constexpr size_t H = 2 * P;  // object header: klass, monitor

struct Class;
struct Type
{
    int te = 0;
    Class* klass = nullptr;
    bool byref = false;
};

struct Field
{
    const char* name;
    Type* type;
    size_t offset;
    int flags;
    alignas(16) uint8_t sdata[32] = {};
};

struct Method
{
    void* code;  // must be first: MethodInfo::methodPointer
    const char* name;
    Class* klass;
    std::vector<Type*> params;
    std::vector<const char*> pnames;
    Type* ret;
    uint32_t flags;
    bool unity;  // Unity API: main thread only
    std::function<void*(void* self, void** args)> impl;
};

struct Prop
{
    const char* name;
    Method* get;
    Method* set;
};

struct Image;
struct Class
{
    const char* name;
    const char* ns;
    Class* parent = nullptr;
    Image* image = nullptr;
    Type byval;
    std::vector<Field*> fields;
    std::vector<Method*> methods;
    std::vector<Prop*> props;
    bool valuetype = false, enumt = false, flags_enum = false;
    Type* enum_base = nullptr;
    int flags = 1;  // public
    size_t size = H;  // instance size (header included)
    Class* element = nullptr;
    Class* declaring = nullptr;
    std::vector<Class*> interfaces;
    std::vector<Class*> nested;
    std::vector<struct Event*> events;
};

// Like libil2cpp's EventInfo, it starts with the name, the type and the declaring class.
struct Event
{
    const char* name;
    Type* type;
    Class* parent;
    Method* add = nullptr;
};

struct Image
{
    const char* name;
    std::vector<Class*> classes;
};

struct Assembly
{
    Image* image;
};

DWORD g_main = 0;
std::vector<Assembly*> g_asms;
std::vector<void*> g_objects;  // every Unity object, for FindObjectsOfType
int g_domain = 1;

extern "C" void fake_code() {}

// Real compiled methods, called through methodPointer the way IL2CPP calls them,
// so that skipping one is checked against the compiler's calling convention.
struct V2 { float x, y; };
struct V3 { float x, y, z; };
struct V5 { float a, b, c, d, e; };
volatile int g_seed = 7;
float ret_float(void*) { return (float)g_seed; }
double ret_double(void*) { return g_seed * 2.0; }
int64_t ret_long(void*) { return ((int64_t)g_seed << 32) + g_seed; }
V2 ret_v2(void*) { return { (float)g_seed, 2 }; }
V3 ret_v3(void*) { return { (float)g_seed, 2, 3 }; }
V5 ret_v5(void*) { return { (float)g_seed, 2, 3, 4, 5 }; }
int g_slot = 9;
int* ret_ref(void*) { return &g_slot; }
// Code of their own for the skip checks.
void tick_code(void*) { g_slot += 1; }
void drain_code(void*) { g_slot += 2; }
// Code with known callers, for "used by". Each body differs, so the linker keeps them apart.
#ifdef _MSC_VER
#define KEEP __declspec(noinline)
#else
#define KEEP __attribute__((noinline))
#endif
volatile int g_used;
KEEP void relay_ping(void*) { g_used = g_used + 1; }
KEEP void relay_get(void*) { g_used = g_used + 2; }
KEEP void relay_set(void*) { g_used = g_used + 3; }
KEEP void relay_twin(void*) { g_used = g_used + 4; }  // TwinA and TwinB, as if the linker folded them
KEEP void relay_call(void* p) { relay_ping(p); g_used = g_used + 5; }
KEEP void relay_level(void* p) { relay_get(p); relay_set(p); g_used = g_used + 6; }
KEEP void relay_twins(void* p) { relay_twin(p); g_used = g_used + 7; }
KEEP void relay_lambda(void* p) { relay_ping(p); g_used = g_used + 8; }
// Leaves a nonzero value in the float return register, so a skip must clear it.
double poison_value() { return 99.1; }  // nonzero in its low 32 bits too
double (*volatile g_poison)() = poison_value;

Image* image(const char* name)
{
    auto* i = new Image{ name, {} };
    g_asms.push_back(new Assembly{ i });
    return i;
}

Class* cls(Image* img, const char* ns, const char* name, Class* parent, int te = 0x12)
{
    auto* c = new Class{};
    c->name = name;
    c->ns = ns;
    c->parent = parent;
    c->image = img;
    c->byval.te = te;
    c->byval.klass = c;
    c->size = parent ? parent->size : H;
    img->classes.push_back(c);
    return c;
}

Type* T(Class* c) { return &c->byval; }

Field* field(Class* c, const char* name, Class* type, size_t size, int flags = 6)
{
    auto* f = new Field{ name, T(type), 0, flags };
    if (!(flags & 0x10)) {
        size_t align = size >= P ? P : size;
        c->size = (c->size + align - 1) / align * align;
        f->offset = c->size;
        c->size += size;
    }
    c->fields.push_back(f);
    return f;
}

Method* method(Class* c, const char* name, Class* ret, std::vector<std::pair<Class*, const char*>> ps, std::function<void*(void*, void**)> impl,
               bool is_static = false, bool unity = false, uint32_t extra = 0)
{
    auto* m = new Method{ (void*)&fake_code, name, c, {}, {}, T(ret), (uint32_t)(6 | (is_static ? 0x10 : 0) | extra), unity, std::move(impl) };
    for (auto& [t, n] : ps) {
        m->params.push_back(T(t));
        m->pnames.push_back(n);
    }
    c->methods.push_back(m);
    return m;
}

void* alloc(Class* c)
{
    auto* o = (uint8_t*)calloc(1, c->size + 16);
    *(Class**)o = c;
    return o;
}

template <class V> V& at(void* o, size_t off) { return *(V*)((uint8_t*)o + off); }

void* box(Class* c, const void* data, size_t n)
{
    void* o = alloc(c);
    memcpy((uint8_t*)o + H, data, n);
    return o;
}

Class *g_object, *g_string, *g_int, *g_float, *g_bool, *g_void, *g_type, *g_exception, *g_intptr, *g_long;
Class *u_object, *u_component, *u_transform, *u_go, *u_behaviour, *u_mono, *u_vec3, *u_app, *u_sysinfo, *u_gdt;
Class *p_player, *p_team, *p_stats, *p_manager, *p_globals, *p_nested;
Field* f_cached;
}  // namespace
extern "C" __declspec(dllexport) void* fake_slots[3] = {};
namespace {

void* str(const std::string& s)
{
    void* o = calloc(1, H + 4 + (s.size() + 1) * 2);
    *(Class**)o = g_string;
    at<int32_t>(o, H) = (int32_t)s.size();
    for (size_t i = 0; i < s.size(); i++) at<uint16_t>(o, H + 4 + i * 2) = (uint8_t)s[i];
    return o;
}

std::string text(void* s)
{
    if (!s) return "";
    std::string out;
    int32_t n = at<int32_t>(s, H);
    for (int32_t i = 0; i < n; i++) out += (char)at<uint16_t>(s, H + 4 + i * 2);
    return out;
}

void* array(Class* elem, const std::vector<void*>& items)
{
    static std::vector<Class*> kinds;
    Class* ac = nullptr;
    for (auto* k : kinds)
        if (k->element == elem) ac = k;
    if (!ac) {
        std::string* n = new std::string(std::string(elem->name) + "[]");
        ac = new Class{};
        ac->name = n->c_str();
        ac->ns = elem->ns;
        ac->parent = g_object;
        ac->element = elem;
        ac->byval.te = 0x1D;
        ac->byval.klass = ac;
        kinds.push_back(ac);
    }
    void* o = calloc(1, 4 * P + items.size() * P);
    *(Class**)o = ac;
    at<uintptr_t>(o, 3 * P) = items.size();
    for (size_t i = 0; i < items.size(); i++) at<void*>(o, 4 * P + i * P) = items[i];
    return o;
}

bool is_a(Class* k, Class* base)
{
    for (; k; k = k->parent)
        if (k == base) return true;
    return false;
}

// ---- the scene ----

struct Go
{
    void* go;
    void* tr;
};

size_t o_go_name, o_go_active, o_go_layer, o_go_tr, o_go_comps, o_comp_go, o_tr_parent, o_tr_kids, o_tr_pos, o_tr_scale;
size_t o_obj_name;
size_t o_tr_v[4];

Go make_go(const char* name, void* parent_tr)
{
    void* go = alloc(u_go);
    at<void*>(go, f_cached->offset) = go;  // non-null native pointer: alive
    at<void*>(go, o_obj_name) = str(name);
    at<uint8_t>(go, o_go_active) = 1;
    void* tr = alloc(u_transform);
    at<void*>(tr, f_cached->offset) = tr;
    at<void*>(tr, o_comp_go) = go;
    at<void*>(tr, o_tr_parent) = parent_tr;
    at<std::vector<void*>*>(tr, o_tr_kids) = new std::vector<void*>();
    float one[3] = { 1, 1, 1 };
    memcpy((uint8_t*)tr + o_tr_scale, one, 12);
    if (parent_tr) at<std::vector<void*>*>(parent_tr, o_tr_kids)->push_back(tr);
    at<void*>(go, o_go_tr) = tr;
    at<std::vector<void*>*>(go, o_go_comps) = new std::vector<void*>{ tr };
    g_objects.push_back(go);
    g_objects.push_back(tr);
    return { go, tr };
}

void* add_comp(Go g, Class* c)
{
    void* o = alloc(c);
    at<void*>(o, f_cached->offset) = o;
    at<void*>(o, o_comp_go) = g.go;
    at<std::vector<void*>*>(g.go, o_go_comps)->push_back(o);
    g_objects.push_back(o);
    return o;
}

void* g_player = nullptr;
void* g_manager = nullptr;
Field *pf_health, *pf_gold, *pf_god, *pf_name, *pf_team, *pf_spawn, *pf_speed, *pf_stats, *pf_instance, *mf_day, *gf_manager, *sf_stamina;

void* unbox_arg(void** args, int i) { return args[i]; }

int g_self_on = 0, g_self_off = 0;

// Turns a feature off through Seer's C API. Every entry starts with its 64-byte id.
void turn_off(const char* id)
{
    const HMODULE seer = GetModuleHandleW(L"version.dll");
    auto count = (int (*)())GetProcAddress(seer, "Loathe_FeatureCount");
    auto get = (int (*)(int, void*))GetProcAddress(seer, "Loathe_GetFeature");
    auto set = (int (*)(const char*, int))GetProcAddress(seer, "Loathe_SetFeatureEnabled");
    if (!count || !get || !set) return;
    alignas(8) static char entry[1024];
    for (int i = 0, n = count(); i < n; i++)
        if (get(i, entry) && !strcmp(entry, id)) set(id, 0);
}

void build()
{
    Image* core = image("mscorlib.dll");
    g_object = cls(core, "System", "Object", nullptr, 0x1C);
    cls(core, "System", "FlagsAttribute", g_object);
    g_string = cls(core, "System", "String", g_object, 0x0E);
    g_int = cls(core, "System", "Int32", g_object, 0x08);
    if (getenv("FAKE_CORE_FIELDS")) {  // what Seer learns the layout of a field from
        Class* c = cls(core, "System", "Char", g_object, 0x03);
        field(g_string, "m_stringLength", g_int, 4);
        field(g_string, "m_firstChar", c, 2);
        field(g_int, "m_value", g_int, 4);
    }
    g_float = cls(core, "System", "Single", g_object, 0x0C);
    g_bool = cls(core, "System", "Boolean", g_object, 0x02);
    g_void = cls(core, "System", "Void", g_object, 0x01);
    g_intptr = cls(core, "System", "IntPtr", g_object, 0x18);
    g_type = cls(core, "System", "Type", g_object);
    g_exception = cls(core, "System", "Exception", g_object);
    for (auto* c : { g_int, g_float, g_bool, g_void, g_intptr }) c->valuetype = true;
    g_int->size = H + 4;
    g_float->size = H + 4;
    g_bool->size = H + 1;
    g_intptr->size = H + P;
    g_long = cls(core, "System", "Int64", g_object, 0x0A);
    g_long->size = H + 8;
    g_long->valuetype = true;
    Class* g_ulong = cls(core, "System", "UInt64", g_object, 0x0B);
    g_ulong->size = H + 8;
    g_ulong->valuetype = true;
    field(g_type, "_impl", g_intptr, P, 1);
    field(g_exception, "_message", g_string, P, 1);

    Image* ue = image("UnityEngine.CoreModule.dll");
    u_object = cls(ue, "UnityEngine", "Object", g_object);
    f_cached = field(u_object, "m_CachedPtr", g_intptr, P, 1);
    o_obj_name = field(u_object, "_fakeName", g_string, P, 1)->offset;
    u_component = cls(ue, "UnityEngine", "Component", u_object);
    o_comp_go = field(u_component, "_fakeGo", g_object, P, 1)->offset;
    u_vec3 = cls(ue, "UnityEngine", "Vector3", g_object, 0x11);
    u_vec3->valuetype = true;
    field(u_vec3, "x", g_float, 4);
    field(u_vec3, "y", g_float, 4);
    field(u_vec3, "z", g_float, 4);
    field(u_vec3, "kEpsilon", g_float, 4, 0x10 | 0x40 | 6);
    u_transform = cls(ue, "UnityEngine", "Transform", u_component);
    o_tr_parent = field(u_transform, "_fakeParent", g_object, P, 1)->offset;
    o_tr_kids = field(u_transform, "_fakeKids", g_intptr, P, 1)->offset;
    o_tr_v[0] = o_tr_pos = field(u_transform, "_fakePos", u_vec3, 12, 1)->offset;
    o_tr_v[1] = field(u_transform, "_fakeLocal", u_vec3, 12, 1)->offset;
    o_tr_v[2] = field(u_transform, "_fakeEuler", u_vec3, 12, 1)->offset;
    o_tr_v[3] = o_tr_scale = field(u_transform, "_fakeScale", u_vec3, 12, 1)->offset;
    u_behaviour = cls(ue, "UnityEngine", "Behaviour", u_component);
    u_mono = cls(ue, "UnityEngine", "MonoBehaviour", u_behaviour);
    u_go = cls(ue, "UnityEngine", "GameObject", u_object);
    o_go_active = field(u_go, "_fakeActive", g_bool, 1, 1)->offset;
    o_go_layer = field(u_go, "_fakeLayer", g_int, 4, 1)->offset;
    o_go_tr = field(u_go, "_fakeTr", g_object, P, 1)->offset;
    o_go_comps = field(u_go, "_fakeComps", g_intptr, P, 1)->offset;
    // A game that locks its cursor and hides it.
    static int32_t lock_state = 1;
    static uint8_t cursor_shown = 0;
    Class* u_cursor = cls(ue, "UnityEngine", "Cursor", g_object);
    method(u_cursor, "get_lockState", g_int, {}, [](void*, void**) { return box(g_int, &lock_state, 4); }, true, true);
    method(u_cursor, "set_lockState", g_void, { { g_int, "value" } }, [](void*, void** a) { lock_state = *static_cast<int32_t*>(a[0]); return static_cast<void*>(nullptr); }, true, true);
    method(u_cursor, "get_visible", g_bool, {}, [](void*, void**) { return box(g_bool, &cursor_shown, 1); }, true, true);
    method(u_cursor, "set_visible", g_void, { { g_bool, "value" } }, [](void*, void** a) { cursor_shown = *static_cast<uint8_t*>(a[0]); return static_cast<void*>(nullptr); }, true, true);
    u_app = cls(ue, "UnityEngine", "Application", g_object);
    u_sysinfo = cls(ue, "UnityEngine", "SystemInfo", g_object);
    u_gdt = cls(ue, "UnityEngine.Rendering", "GraphicsDeviceType", g_object, 0x11);
    u_gdt->valuetype = u_gdt->enumt = true;
    u_gdt->enum_base = T(g_int);
    field(u_gdt, "value__", g_int, 4);

    auto I = [](int v) { return box(g_int, &v, 4); };
    auto B = [](bool v) { uint8_t b = v; return box(g_bool, &b, 1); };

    // UnityEngine.Object
    method(u_object, "get_name", g_string, {}, [](void* s, void**) { return at<void*>(s, o_obj_name); }, false, true, 0x800);
    method(u_object, "set_name", g_void, { { g_string, "value" } }, [](void* s, void** a) { at<void*>(s, o_obj_name) = a[0]; return (void*)nullptr; }, false, true, 0x800);
    auto find = [](Class* k, bool inactive) {
        std::vector<void*> hits;
        for (void* o : g_objects) {
            Class* c = *(Class**)o;
            if (!is_a(c, k)) continue;
            void* go = is_a(c, u_go) ? o : at<void*>(o, o_comp_go);
            if (!inactive && !at<uint8_t>(go, o_go_active)) continue;
            hits.push_back(o);
        }
        return array(k, hits);
    };
    if (!getenv("FAKE_NO_SHORT_FIND"))  // a game keeps only the overloads it uses
        method(u_object, "FindObjectsOfType", u_object, { { g_type, "type" } }, [find](void*, void** a) { return find(at<Type*>(a[0], H)->klass, false); }, true, true);
    method(u_object, "FindObjectsOfType", u_object, { { g_type, "type" }, { g_bool, "includeInactive" } },
           [find](void*, void** a) { return find(at<Type*>(a[0], H)->klass, *(uint8_t*)a[1] != 0); }, true, true);
    // Component
    method(u_component, "get_gameObject", u_go, {}, [](void* s, void**) { return at<void*>(s, o_comp_go); }, false, true, 0x800);
    method(u_component, "get_transform", u_transform, {}, [](void* s, void**) { return at<void*>(at<void*>(s, o_comp_go), o_go_tr); }, false, true, 0x800);
    u_component->props.push_back(new Prop{ "gameObject", u_component->methods[0], nullptr });
    u_component->props.push_back(new Prop{ "transform", u_component->methods[1], nullptr });
    // Transform
    auto vget = [](size_t off) { return [off](void* s, void**) { return box(u_vec3, (uint8_t*)s + off, 12); }; };
    auto vset = [](size_t off) { return [off](void* s, void** a) { memcpy((uint8_t*)s + off, a[0], 12); return (void*)nullptr; }; };
    method(u_transform, "get_parent", u_transform, {}, [](void* s, void**) { return at<void*>(s, o_tr_parent); }, false, true, 0x800);
    method(u_transform, "get_childCount", g_int, {}, [I](void* s, void**) { return I((int)at<std::vector<void*>*>(s, o_tr_kids)->size()); }, false, true, 0x800);
    method(u_transform, "GetChild", u_transform, { { g_int, "index" } }, [](void* s, void** a) { return at<std::vector<void*>*>(s, o_tr_kids)->at(*(int*)a[0]); }, false, true);
    const char* names[4] = { "position", "localPosition", "localEulerAngles", "localScale" };
    for (int i = 0; i < 4; i++) {
        size_t off = o_tr_v[i];
        std::string* g = new std::string(std::string("get_") + names[i]);
        std::string* st = new std::string(std::string("set_") + names[i]);
        Method* gm = method(u_transform, g->c_str(), u_vec3, {}, vget(off), false, true, 0x800);
        Method* sm = method(u_transform, st->c_str(), g_void, { { u_vec3, "value" } }, vset(off), false, true, 0x800);
        u_transform->props.push_back(new Prop{ names[i], gm, sm });
    }
    // GameObject
    method(u_go, "get_transform", u_transform, {}, [](void* s, void**) { return at<void*>(s, o_go_tr); }, false, true, 0x800);
    method(u_go, "get_activeSelf", g_bool, {}, [B](void* s, void**) { return B(at<uint8_t>(s, o_go_active)); }, false, true, 0x800);
    method(u_go, "SetActive", g_void, { { g_bool, "value" } }, [](void* s, void** a) { at<uint8_t>(s, o_go_active) = *(uint8_t*)a[0]; return (void*)nullptr; }, false, true);
    method(u_go, "get_layer", g_int, {}, [I](void* s, void**) { return I(at<int>(s, o_go_layer)); }, false, true, 0x800);
    method(u_go, "set_layer", g_void, { { g_int, "value" } }, [](void* s, void** a) { at<int>(s, o_go_layer) = *(int*)a[0]; return (void*)nullptr; }, false, true, 0x800);
    method(u_go, "get_tag", g_string, {}, [](void*, void**) { return str("Untagged"); }, false, true, 0x800);
    method(u_go, "GetComponents", u_component, { { g_type, "type" } }, [](void* s, void** a) {
        Class* k = at<Type*>(a[0], H)->klass;
        std::vector<void*> hits;
        for (void* c : *at<std::vector<void*>*>(s, o_go_comps))
            if (is_a(*(Class**)c, k)) hits.push_back(c);
        return array(k, hits);
    }, false, true);
    // Application, SystemInfo
    method(u_app, "get_version", g_string, {}, [](void*, void**) { return str("2.4.1"); }, true, true, 0x800);
    method(u_app, "get_productName", g_string, {}, [](void*, void**) { return str("Fake IL2CPP Game"); }, true, true, 0x800);
    method(u_app, "get_companyName", g_string, {}, [](void*, void**) { return str("Seer Tests"); }, true, true, 0x800);
    method(u_sysinfo, "get_graphicsDeviceType", u_gdt, {}, [](void*, void**) { int v = 2; return box(u_gdt, &v, 4); }, true, true, 0x800);

    // ---- the game ----
    Image* game = image("Assembly-CSharp.dll");
    p_team = cls(game, "", "Team", g_object, 0x11);
    p_team->valuetype = p_team->enumt = true;
    p_team->enum_base = T(g_int);
    field(p_team, "value__", g_int, 4);
    int red = 0, blue = 1;
    memcpy(field(p_team, "Red", p_team, 4, 0x10 | 0x40 | 6)->sdata, &red, 4);
    memcpy(field(p_team, "Blue", p_team, 4, 0x10 | 0x40 | 6)->sdata, &blue, 4);
    p_stats = cls(game, "Game", "PlayerStats", g_object);
    sf_stamina = field(p_stats, "stamina", g_float, 4);
    p_player = cls(game, "Game", "Player", u_mono);
    pf_instance = field(p_player, "Instance", p_player, P, 0x10 | 6);
    pf_health = field(p_player, "health", g_float, 4);
    field(p_player, "maxHealth", g_float, 4);
    pf_gold = field(p_player, "gold", g_int, 4);
    pf_god = field(p_player, "godMode", g_bool, 1);
    pf_name = field(p_player, "playerName", g_string, P);
    pf_team = field(p_player, "team", p_team, 4);
    pf_spawn = field(p_player, "spawn", u_vec3, 12);
    pf_stats = field(p_player, "stats", p_stats, P);
    field(p_player, "xp", g_long, 8);  // 64-bit fields for the dashboard test
    field(p_player, "coins", g_ulong, 8);
    pf_speed = field(p_player, "<Speed>k__BackingField", g_float, 4, 1);
    Method* gs = method(p_player, "get_Speed", g_float, {}, [](void* s, void**) { return box(g_float, (uint8_t*)s + pf_speed->offset, 4); }, false, false, 0x800);
    Method* ss = method(p_player, "set_Speed", g_void, { { g_float, "value" } }, [](void* s, void** a) { at<float>(s, pf_speed->offset) = *(float*)a[0]; return (void*)nullptr; }, false, false, 0x800);
    p_player->props.push_back(new Prop{ "Speed", gs, ss });
    // Same name and argument count as the real Heal, and listed first.
    method(p_player, "Heal", g_void, { { g_int, "ticks" } }, [](void*, void**) { return (void*)nullptr; });
    method(p_player, "Heal", g_void, { { g_float, "amount" } }, [](void* s, void** a) { at<float>(s, pf_health->offset) += *(float*)a[0]; return (void*)nullptr; });
    method(p_player, "SetGodMode", g_void, { { g_bool, "on" } }, [](void* s, void** a) { at<uint8_t>(s, pf_god->offset) = *(uint8_t*)a[0]; return (void*)nullptr; });
    method(p_player, "AddGold", g_int, { { g_int, "amount" } }, [I](void* s, void** a) { at<int>(s, pf_gold->offset) += *(int*)a[0]; return I(at<int>(s, pf_gold->offset)); });
    method(p_player, "Teleport", g_void, { { u_vec3, "to" } }, [](void* s, void** a) {
        void* tr = at<void*>(at<void*>(s, o_comp_go), o_go_tr);
        memcpy((uint8_t*)tr + o_tr_pos, a[0], 12);
        return (void*)nullptr;
    });
    method(p_player, "Rename", g_void, { { g_string, "name" } }, [](void* s, void** a) { at<void*>(s, pf_name->offset) = a[0]; return (void*)nullptr; });
    method(p_player, "SetTeam", g_void, { { p_team, "team" } }, [](void* s, void** a) { at<int>(s, pf_team->offset) = *(int*)a[0]; return (void*)nullptr; });
    method(p_player, "ResetAll", g_void, {}, [](void*, void**) { return (void*)nullptr; }, true);
    // Looks a target up after a moment, long enough for a rescan to have started.
    method(p_player, "FindTarget", g_void, {}, [](void*, void**) {
        Sleep(300);
        const HMODULE seer = GetModuleHandleW(L"version.dll");
        if (auto find = (uintptr_t (*)(const char*))GetProcAddress(seer, "Loathe_GetTarget")) find("Any");
        return (void*)nullptr;
    });
    // Turns off the "self-off" feature that is calling it, like a mod reacting from game code.
    method(p_player, "SelfOff", g_void, { { g_bool, "on" } }, [](void*, void** a) {
        if (*(uint8_t*)a[0]) { turn_off("self-off"); g_self_on++; }
        else g_self_off++;
        return (void*)nullptr;
    });
    method(p_player, "Update", g_void, {}, [](void*, void**) { return (void*)nullptr; }, false, false, 0);
    p_manager = cls(game, "Game", "GameManager", g_object);
    mf_day = field(p_manager, "day", g_int, 4);
    p_globals = cls(game, "Game", "Globals", g_object);
    gf_manager = field(p_globals, "manager", p_manager, P, 0x10 | 6);
    p_nested = cls(game, "Game", "Settings", g_object);
    p_nested->declaring = p_manager;
    field(p_nested, "volume", g_float, 4);

    // ---- the scene ----
    Go player = make_go("Player", nullptr);
    make_go("Camera", player.tr);
    Go world = make_go("World", nullptr);
    make_go("Sun", world.tr);
    g_player = add_comp(player, p_player);
    at<float>(g_player, pf_health->offset) = 100;
    at<float>(g_player, pf_health->offset + 4) = 100;
    at<int>(g_player, pf_gold->offset) = 50;
    at<void*>(g_player, pf_name->offset) = str("Hero");
    at<float>(g_player, pf_speed->offset) = 5;
    float sp[3] = { 1, 2, 3 };
    memcpy((uint8_t*)g_player + pf_spawn->offset, sp, 12);
    void* stats = alloc(p_stats);
    at<float>(stats, sf_stamina->offset) = 80;
    at<void*>(g_player, pf_stats->offset) = stats;
    memcpy(pf_instance->sdata, &g_player, P);
    // Model the legacy managed slot layout, with a removed entry before the live member.
    auto roster = cls(game, "Game", "Roster", g_object);
    auto record = cls(game, "Game", "HeroRecord", g_object);
    auto id = field(record, "Id", g_int, 4);
    auto hp = field(record, "health", g_int, 4);
    for (bool map : {true, false}) {
        auto slot = cls(game, "Game", map ? "Entry" : "Slot", g_object, 0x11);
        slot->valuetype = true;
        auto hash = field(slot, "hashCode", g_int, 4);
        field(slot, "next", g_int, 4);
        auto key = map ? field(slot, "key", g_int, 4) : nullptr;
        auto value = field(slot, "value", record, P);
        auto stride = slot->size - H;
        auto entries = array(slot, std::vector<void*>(2 * stride / P));
        at<uintptr_t>(entries, 3 * P) = 2;
        at<int>(entries, H + hash->offset) = -1;
        auto member = alloc(record);
        at<int>(member, id->offset) = 19;
        at<int>(member, hp->offset) = map ? 83 : 49;
        if (map) at<int>(entries, H + stride + key->offset) = 7;
        at<void*>(entries, H + stride + value->offset) = member;
        auto container = cls(game, "System.Collections.Generic", map ? "Dictionary`2" : "HashSet`1", g_object, 0x15);
        auto storage = field(container, map ? "_entries" : "_slots", *(Class**)entries, P);
        field(container, "_version", g_int, 4);
        auto collection = alloc(container);
        at<void*>(collection, storage->offset) = entries;
        auto holder = field(roster, map ? "Players" : "Party", container, P, 0x16);
        memcpy(holder->sdata, &collection, P);
    }
    // A short global class with a static manager and a private list of characters.
    auto globals = cls(game, "Game", "GM", g_object);
    auto sessionClass = cls(game, "Game", "SessionManager", g_object);
    auto actor = cls(game, "Game", "CharacterController", g_object);
    auto current = field(actor, "_currentHp", g_float, 4, 1);
    auto character = alloc(actor);
    at<float>(character, current->offset) = 37.5f;
    auto backing = array(actor, {character, nullptr});
    auto list = cls(game, "System.Collections.Generic", "List`1", g_object, 0x15);
    auto items = field(list, "_items", *(Class**)backing, P);
    auto length = field(list, "_size", g_int, 4);
    method(list, "get_Item", actor, {{g_int, "index"}}, [items,length](void* self, void** args) -> void* {
        int index = *(int*)args[0];
        if (index < 0 || index >= at<int>(self, length->offset)) return nullptr;
        return at<void*>(at<void*>(self, items->offset), 4 * P + index * P);
    });
    auto characters = alloc(list);
    at<int>(characters, length->offset) = 1;
    at<void*>(characters, items->offset) = backing;
    auto mainCharacters = field(sessionClass, "_mainCharacters", list, P, 1);
    auto session = alloc(sessionClass);
    at<void*>(session, mainCharacters->offset) = characters;
    memcpy(field(globals, "Core", sessionClass, P, 0x16)->sdata, &session, P);
    // A plain C# singleton and a Unity object that the game replaces while it runs.
    static Class* p_run;
    static Field *run_current, *run_turns, *boss_hp;
    static void* boss;
    p_run = cls(game, "Game", "Run", g_object);
    run_current = field(p_run, "Current", p_run, P, 0x10 | 6);
    run_turns = field(p_run, "turns", g_int, 4);
    field(p_run, "title", g_string, P, 0x10 | 6);
    auto new_run = [](int turns) {
        void* run = alloc(p_run);
        at<int>(run, run_turns->offset) = turns;
        memcpy(run_current->sdata, &run, P);
    };
    new_run(1);
    method(p_run, "NewGame", g_void, {}, [new_run](void*, void**) { new_run(2); return (void*)nullptr; }, true);
    static Class* p_boss;
    p_boss = cls(game, "Game", "Boss", u_mono);
    boss_hp = field(p_boss, "hp", g_int, 4);
    boss = add_comp(make_go("Boss", nullptr), p_boss);
    at<int>(boss, boss_hp->offset) = 300;
    method(p_boss, "Respawn", g_void, {}, [](void*, void**) {
        std::erase(g_objects, boss);
        at<void*>(boss, f_cached->offset) = nullptr;  // destroyed, but still in memory
        boss = add_comp(make_go("Boss", nullptr), p_boss);
        at<int>(boss, boss_hp->offset) = 450;
        return (void*)nullptr;
    }, true);
    static Class* v2;
    static Class* v3;
    static Class* v5;

    static Class* g_double;
    g_double = cls(core, "System", "Double", g_object, 0x0D);
    g_double->size = H + 8;
    g_double->valuetype = true;
    auto vector = [&](const char* name, int fields) {
        auto* c = cls(game, "Game", name, g_object, 0x11);
        c->valuetype = true;
        const char* names[5] = { "a", "b", "c", "d", "e" };
        for (int i = 0; i < fields; i++) field(c, names[i], g_float, 4);
        return c;
    };
    v2 = vector("Two", 2);
    v3 = vector("Three", 3);
    v5 = vector("Five", 5);
    auto combat = cls(game, "Game", "Combat", g_object);
    auto compiled = [&](const char* name, Class* ret, void* code, std::function<void*(void*)> call) {
        Method* m = method(combat, name, ret, {}, {}, true);
        m->code = code;
        m->impl = [m, call](void*, void**) { return call(m->code); };
    };
#define COMPILED(name, ret, type, fn) compiled(name, ret, (void*)&fn, [](void* code) { g_poison(); type v = ((type(*)(void*))code)(nullptr); return box(ret, &v, sizeof v); })
    COMPILED("Float", g_float, float, ret_float);
    COMPILED("Double", g_double, double, ret_double);
    COMPILED("Long", g_long, int64_t, ret_long);
    COMPILED("Two", v2, V2, ret_v2);
    COMPILED("Three", v3, V3, ret_v3);
    COMPILED("Five", v5, V5, ret_v5);
#undef COMPILED
    compiled("Ref", g_int, (void*)&ret_ref, [](void* code) { return box(g_int, ((int* (*)(void*))code)(nullptr), 4); });
    static Type int_ref{ 0x08, g_int, true };
    combat->methods.back()->ret = &int_ref;
    // A method the class lists twice still has one owner.
    auto timer = cls(game, "Game", "Timer", g_object);
    method(timer, "Tick", g_void, {}, [](void*, void**) { return (void*)nullptr; }, true)->code = (void*)&tick_code;
    timer->methods.push_back(timer->methods.back());
    cls(ue, "Game", "Relay", g_object);  // an engine type of the same name, which loses to the game's
    auto relay = cls(game, "Game", "Relay", g_object);
    field(relay, "count", g_int, 4);
    auto real = [&](Class* c, const char* name, void (*code)(void*), uint32_t extra = 0) {
        Method* m = method(c, name, g_void, {}, [](void*, void**) { return (void*)nullptr; }, false, false, extra);
        m->code = (void*)code;
        return m;
    };
    real(relay, "Ping", relay_ping);
    relay->props.push_back(new Prop{ "Level", real(relay, "get_Level", relay_get, 0x800), real(relay, "set_Level", relay_set, 0x800) });
    real(relay, "TwinA", relay_twin), real(relay, "TwinB", relay_twin);
    real(relay, "Call", relay_call), real(relay, "Raise", relay_level), real(relay, "Twins", relay_twins);
    auto closure = cls(game, "Game", "<>c", g_object);
    closure->declaring = relay;
    real(closure, "<Later>b__0_0", relay_lambda);
    // A method inherited from a generic instance, which no image lists.
    auto pool = cls(game, "Game", "Pool`1", g_object);
    game->classes.pop_back();
    method(pool, "Drain", g_void, {}, [](void*, void**) { return (void*)nullptr; }, true)->code = (void*)&drain_code;
    cls(game, "Game", "BulletPool", pool);
    // What Discover has to judge: constants, read-only members, and functions with parameters.
    method(p_player, "Fly", g_void, { { g_float, "speed" }, { g_int, "count" }, { g_string, "tag" }, { p_team, "team" } }, [](void* s, void** a) {
        at<float>(s, pf_speed->offset) = *(float*)a[0] + *(int*)a[1];
        at<int>(s, pf_team->offset) = *(int*)a[3];
        return (void*)nullptr;
    });
    auto nothing = [](void*, void**) { return (void*)nullptr; };
    method(p_player, "FlyFast", g_void, { { g_float, "factor" } }, nothing);
    method(p_player, "GhostForm", g_void, {}, nothing);
    method(p_player, "Immortal", g_void, { { u_vec3, "at" } }, nothing);
    method(p_player, "GhostAll", g_void, { { g_int, "a" }, { g_int, "b" }, { g_int, "c" }, { g_int, "d" }, { g_int, "e" }, { g_int, "f" }, { g_int, "g" } }, nothing);
    method(p_player, "OnGodDamaged", g_void, {}, nothing);
    // Two overloads: the one Seer can call must win.
    method(p_player, "Noclip", g_void, { { u_vec3, "at" } }, nothing);
    method(p_player, "Noclip", g_void, { { g_int, "ticks" } }, nothing);
    auto tuning = cls(game, "Game", "DebugTuning", g_object);
    const int five = 5;
    memcpy(field(tuning, "MaxHealth", g_int, 4, 0x10 | 0x40 | 6)->sdata, &five, 4);
    memcpy(field(tuning, "Max", g_int, 4, 0x10 | 0x40 | 6)->sdata, &five, 4);
    const int start = 7311;
    const float mana = 7311;
    memcpy(field(tuning, "goldStart", g_int, 4, 0x10 | 0x20 | 6)->sdata, &start, 4);
    memcpy(field(tuning, "mana", g_float, 4, 0x10 | 6)->sdata, &mana, 4);
    field(tuning, "health", g_float, 4);
    Method* get_stamina = method(tuning, "get_Stamina", g_float, {}, [](void*, void**) { float v = 1; return box(g_float, &v, 4); }, false, false, 0x800);
    tuning->props.push_back(new Prop{ "Stamina", get_stamina, nullptr });
    // Enums whose values do not fit int32 the same way.
    auto numbers = [&](const char* name, int te, size_t size) {
        auto* c = cls(core, "System", name, g_object, te);
        c->valuetype = true;
        c->size = H + size;
        return c;
    };
    auto wide_enum = [&](const char* name, Class* base, size_t size, const char* value, int64_t number) {
        auto* c = cls(game, "Game", name, g_object, 0x11);
        c->valuetype = c->enumt = true;
        c->enum_base = T(base);
        field(c, "value__", base, size);
        memcpy(field(c, value, c, size, 0x10 | 0x40 | 6)->sdata, &number, size);
    };
    wide_enum("Mask", numbers("UInt32", 0x09, 4), 4, "All", 0xFFFFFFFF);
    wide_enum("Big", g_long, 8, "Huge", 1ll << 40);
    wide_enum("Small", numbers("Int16", 0x06, 2), 2, "Minus", -1);
    // Static enum values: an ordinary one, a [Flags] one and one with more names than a dropdown holds.
    auto loadout = cls(game, "Game", "Loadout", g_object);
    field(loadout, "team", p_team, 4, 0x10 | 6);
    auto choice_enum = [&](const char* name, int count) {
        auto* c = cls(game, "Game", name, g_object, 0x11);
        c->valuetype = c->enumt = true;
        c->enum_base = T(g_int);
        for (int i = 0; i < count; i++)
            memcpy(field(c, _strdup(("V" + std::to_string(i)).c_str()), c, 4, 0x10 | 0x40 | 6)->sdata, &i, 4);
        return c;
    };
    auto bits = choice_enum("Bits", 3);
    bits->flags_enum = true;
    field(loadout, "bits", bits, 4, 0x10 | 6);
    field(loadout, "many", choice_enum("Many", 65), 4, 0x10 | 6);
    // A Unity object the game destroys without making another.
    static void* ghost;
    auto phantom = cls(game, "Game", "Phantom", u_mono);
    field(phantom, "hp", g_int, 4);
    ghost = add_comp(make_go("Phantom", nullptr), phantom);
    method(phantom, "Roar", g_void, {}, nothing);
    method(phantom, "Vanish", g_void, {}, [](void*, void**) {
        std::erase(g_objects, ghost);
        at<void*>(ghost, f_cached->offset) = nullptr;
        return (void*)nullptr;
    }, true);
    g_manager = alloc(p_manager);
    at<int>(g_manager, mf_day->offset) = 3;
    memcpy(gf_manager->sdata, &g_manager, P);
    // A static root in a nested class. libil2cpp gives nested classes no namespace.
    auto session_state = cls(game, "", "SessionState", g_object);
    session_state->declaring = p_manager;
    auto party = cls(game, "Game", "Party", g_object);
    auto member = cls(game, "Game", "Member", g_object);
    auto member_health = field(member, "health", g_int, 4);
    void* nested_member = alloc(member);
    at<int>(nested_member, member_health->offset) = 64;
    Field* leader = field(party, "player", member, P);
    void* nested_party = alloc(party);
    at<void*>(nested_party, leader->offset) = nested_member;
    memcpy(field(session_state, "state", party, P, 0x10 | 6)->sdata, &nested_party, P);
    // Reference fields of a base class, an interface, object and an array, and values to put in them.
    auto unit = cls(game, "Game", "Unit", g_object);
    // For the type list: a derived class, statics, a value type that is a generic instance,
    // an event, a nested type and a class that cannot be read.
    field(unit, "hp", g_int, 4);
    field(unit, "origin", u_vec3, 12, 0x10 | 6);
    auto died = cls(game, "Game", "OnDied", cls(core, "System", "MulticastDelegate", g_object));
    unit->events = { new Event{ "Died", T(died), unit },
                     new Event{ "Spawned", T(died), unit, method(unit, "add_Spawned", g_void, { { died, "value" } }, [](void*, void**) { return (void*)nullptr; }, true) } };
    p_manager->nested = { p_nested, session_state };
    auto nullable = cls(game, "System", "Nullable`1", g_object, 0x15);
    game->classes.pop_back();
    nullable->valuetype = true;
    nullable->size = H + 8;
    auto broken = cls(game, "Game", "Broken", g_object);
    field(broken, "ok", g_int, 4);
    broken->interfaces = { (Class*)(uintptr_t)8 };
    auto target = cls(game, "Game", "ITarget", nullptr);
    target->flags |= 0x20;
    auto soldier = cls(game, "Game", "Soldier", unit);
    soldier->interfaces = { target };
    field(soldier, "rank", g_int, 4);
    field(soldier, "bonus", nullable, 8);
    method(soldier, "Aim", g_int, { { u_vec3, "at" }, { p_team, "int" } }, [I](void*, void**) { return I(0); });
    auto holder = cls(game, "Game", "Holder", g_object);
    auto keep = [&](const char* name, Class* type, void* value, int te = 0x12) {
        Field* f = field(holder, name, type, P, 0x10 | 6);
        static std::vector<Type*> types;
        types.push_back(new Type{ te, type });
        f->type = types.back();
        memcpy(f->sdata, &value, P);
    };
    void* squad = array(soldier, { alloc(soldier) });
    void* units = array(unit, {});
    keep("soldier", soldier, alloc(soldier));
    keep("squad", *(Class**)squad, squad, 0x1D);
    keep("stranger", p_manager, g_manager);
    keep("asUnit", unit, nullptr);
    keep("asTarget", target, nullptr);
    keep("asObject", g_object, nullptr, 0x1C);
    keep("asUnits", *(Class**)units, nullptr, 0x1D);
    // What a game's data section holds once it has used a class, a method and a string.
    fake_slots[0] = p_player;
    fake_slots[1] = p_player->methods.back();
    fake_slots[2] = str("Loaded literal");
    // The real field offsets, for the test that compiles il2cpp.h.
    FILE* f = nullptr;
    if (fopen_s(&f, "fake_offsets.txt", "w") || !f) return;
    for (auto* c : game->classes) {
        if (c->enumt || strchr(c->name, '`') || (c->flags & 0x20)) continue;
        std::string cn = *c->ns ? std::string(c->ns) + "_" + c->name : c->name;
        if (c->declaring) cn = *c->ns ? std::string(c->ns) + "_" + c->declaring->name + "_" + c->name : std::string(c->declaring->name) + "_" + c->name;
        for (Class* k = c; k; k = k->parent)
            for (auto* x : k->fields) {
                if (k->image != game && k != c) continue;
                if ((x->flags & (0x40 | 0x10)) || x->name[0] == '<') continue;
                fprintf(f, "%s %s %zu\n", cn.c_str(), x->name, x->offset - (c->valuetype ? H : 0));
            }
    }
    fclose(f);
}

size_t value_size(Type* t)
{
    switch (t->te) {
    case 0x02: return 1;
    case 0x06: return 2;
    case 0x08: case 0x09: case 0x0C: return 4;
    case 0x0A: case 0x0B: case 0x0D: return 8;
    case 0x11: return t->klass->size - H;
    default: return P;
    }
}

}  // namespace

#define API extern "C" __declspec(dllexport)

// Called by the test host on its main thread.
API void fake_setup()
{
    g_main = GetCurrentThreadId();
    build();
    // For the value scanner: its own allocation, with a double across the 1 MB read boundary.
    static auto* block = static_cast<char*>(VirtualAlloc(nullptr, 2 << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    const double edge = 123456.789;
    memcpy(block + (1 << 20) - 4, &edge, sizeof edge);
}

API void fake_status(char* out, int n)
{
    void* tr = at<void*>(at<void*>(g_player, o_comp_go), o_go_tr);
    float* pos = (float*)((uint8_t*)tr + o_tr_pos);
    snprintf(out, n, "health %g gold %d god %d speed %g team %d name %s pos (%g, %g, %g) day %d active %d self %d/%d", at<float>(g_player, pf_health->offset),
             at<int>(g_player, pf_gold->offset), at<uint8_t>(g_player, pf_god->offset), at<float>(g_player, pf_speed->offset),
             at<int>(g_player, pf_team->offset), text(at<void*>(g_player, pf_name->offset)).c_str(), pos[0], pos[1], pos[2],
             at<int>(g_manager, mf_day->offset), at<uint8_t>(at<void*>(g_player, o_comp_go), o_go_active), g_self_on, g_self_off);
}

API void* il2cpp_domain_get() { return g_main ? &g_domain : nullptr; }
static thread_local bool worker_attached = false;
static volatile LONG workers = 0, invalid_detach = 0, total = 0;
API void* il2cpp_thread_current() { return GetCurrentThreadId() == g_main || worker_attached ? &g_domain : nullptr; }
API void* il2cpp_thread_attach(void*) {
    if (!il2cpp_thread_current()) {
        worker_attached = true;
        InterlockedIncrement(&workers);
        InterlockedIncrement(&total);
    }
    return &g_domain;
}
API void il2cpp_thread_detach(void* thread) {
    if (!worker_attached || thread != &g_domain) { InterlockedIncrement(&invalid_detach); return; }
    worker_attached = false;
    InterlockedDecrement(&workers);
}
API int fake_attaches() { return total; }
API int fake_balanced() { return total > 0 && !workers && !invalid_detach; }
API void** il2cpp_domain_get_assemblies(void*, size_t* n)
{
    *n = g_asms.size();
    return (void**)g_asms.data();
}
API void* il2cpp_assembly_get_image(void* a) { return ((Assembly*)a)->image; }
API const char* il2cpp_image_get_name(void* i) { return ((Image*)i)->name; }
API size_t il2cpp_image_get_class_count(void* i) { return ((Image*)i)->classes.size(); }
API void* il2cpp_image_get_class(void* i, size_t n) { return n < ((Image*)i)->classes.size() ? ((Image*)i)->classes[n] : nullptr; }
API const char* il2cpp_class_get_name(void* k) { return ((Class*)k)->name; }
API const char* il2cpp_class_get_namespace(void* k) { return ((Class*)k)->ns; }
API void* il2cpp_class_get_parent(void* k) { return ((Class*)k)->parent; }
API void* il2cpp_class_get_declaring_type(void* k) { return ((Class*)k)->declaring; }

template <class V> void* iterate(std::vector<V*>& list, void** it)
{
    size_t i = (size_t)*it;
    if (i >= list.size()) return nullptr;
    *it = (void*)(i + 1);
    return list[i];
}
API void* il2cpp_class_get_fields(void* k, void** it) { return iterate(((Class*)k)->fields, it); }
API void* il2cpp_class_get_methods(void* k, void** it) { return iterate(((Class*)k)->methods, it); }
API void* il2cpp_class_get_properties(void* k, void** it) { return iterate(((Class*)k)->props, it); }
API void* il2cpp_class_get_events(void* k, void** it) { return iterate(((Class*)k)->events, it); }
API void* il2cpp_class_get_interfaces(void* k, void** it) { return iterate(((Class*)k)->interfaces, it); }
API void* il2cpp_class_get_nested_types(void* k, void** it) { return iterate(((Class*)k)->nested, it); }
API int32_t il2cpp_class_instance_size(void* k) { return (int32_t)((Class*)k)->size; }
#ifndef FAKE_NO_CLASS_FROM_NAME
API void* il2cpp_class_from_name(void* i, const char* ns, const char* name)
{
    for (auto* c : ((Image*)i)->classes)
        if (!strcmp(c->ns, ns) && !strcmp(c->name, name) && !c->declaring) return c;
    return nullptr;
}
#endif
API void* il2cpp_class_get_type(void* k) { return &((Class*)k)->byval; }
#ifndef FAKE_NO_CLASS_FROM_TYPE
API void* il2cpp_class_from_type(void* t) { return ((Type*)t)->klass; }
#endif
API bool il2cpp_class_is_enum(void* k) { return ((Class*)k)->enumt; }
API void* il2cpp_class_enum_basetype(void* k) { return ((Class*)k)->enum_base; }
API bool il2cpp_class_has_attribute(void* k, void* attribute) { return ((Class*)k)->flags_enum && std::string(((Class*)attribute)->name) == "FlagsAttribute"; }
API bool il2cpp_class_is_valuetype(void* k) { return ((Class*)k)->valuetype; }
API int32_t il2cpp_class_value_size(void* k, uint32_t* align)
{
    if (align) *align = 4;
    return (int32_t)(((Class*)k)->size - H);
}
API int il2cpp_class_get_flags(void* k) { return ((Class*)k)->flags; }
API bool il2cpp_class_is_interface(void* k) { return (((Class*)k)->flags & 0x20) != 0; }
API bool il2cpp_class_is_assignable_from(void* to, void* from)
{
    auto* t = (Class*)to;
    auto* f = (Class*)from;
    if (t->element && f->element) return !f->element->valuetype && il2cpp_class_is_assignable_from(t->element, f->element);
    for (auto* k = f; k; k = k->parent)
        if (k == t || std::find(k->interfaces.begin(), k->interfaces.end(), t) != k->interfaces.end()) return true;
    return t == g_object;
}
API void* il2cpp_class_get_element_class(void* k) { return ((Class*)k)->element; }
// Like libil2cpp, this takes the element class. An array class is a reference, so it gets a pointer's size.
API int il2cpp_class_array_element_size(void* k) { return ((Class*)k)->valuetype ? (int)(((Class*)k)->size - H) : (int)P; }
API const char* il2cpp_field_get_name(void* f) { return ((Field*)f)->name; }
API size_t il2cpp_field_get_offset(void* f) { return ((Field*)f)->offset; }
API void* il2cpp_field_get_type(void* f) { return ((Field*)f)->type; }
API int il2cpp_field_get_flags(void* f) { return ((Field*)f)->flags; }
API void il2cpp_field_static_get_value(void* f, void* out) { memcpy(out, ((Field*)f)->sdata, value_size(((Field*)f)->type)); }
// Like libil2cpp, a value type is read from in, and a reference type is in itself.
API void il2cpp_field_static_set_value(void* f, void* in)
{
    auto* field = (Field*)f;
    memcpy(field->sdata, field->type->klass->valuetype ? in : &in, value_size(field->type));
}
API const char* il2cpp_property_get_name(void* p) { return ((Prop*)p)->name; }
API void* il2cpp_property_get_get_method(void* p) { return ((Prop*)p)->get; }
API void* il2cpp_property_get_set_method(void* p) { return ((Prop*)p)->set; }
API char* il2cpp_type_get_name(void* t)
{
    Class* k = ((Type*)t)->klass;
    std::string n = std::string(k->ns) + (*k->ns ? "." : "");
    if (k->declaring) n += std::string(k->declaring->name) + ".";
    n += k->name;
    return _strdup(n.c_str());
}
API int il2cpp_type_get_type(void* t) { return ((Type*)t)->te; }
API void* il2cpp_type_get_object(void* t)
{
    void* o = alloc(g_type);
    at<void*>(o, H) = t;
    return o;
}
API bool il2cpp_type_is_byref(void* t) { return ((Type*)t)->byref; }
API const char* il2cpp_method_get_name(void* m) { return ((Method*)m)->name; }
API uint32_t il2cpp_method_get_param_count(void* m) { return (uint32_t)((Method*)m)->params.size(); }
API void* il2cpp_method_get_param(void* m, uint32_t i) { return i < ((Method*)m)->params.size() ? ((Method*)m)->params[i] : nullptr; }
API const char* il2cpp_method_get_param_name(void* m, uint32_t i) { return i < ((Method*)m)->pnames.size() ? ((Method*)m)->pnames[i] : nullptr; }
API void* il2cpp_method_get_return_type(void* m) { return ((Method*)m)->ret; }
API uint32_t il2cpp_method_get_flags(void* m, uint32_t* iflags)
{
    if (iflags) *iflags = 0;
    return ((Method*)m)->flags;
}
API bool il2cpp_method_is_generic(void*) { return false; }
API void* il2cpp_runtime_invoke(void* m, void* obj, void** args, void** exc)
{
    auto* mi = (Method*)m;
    *exc = nullptr;
    if (mi->unity && GetCurrentThreadId() != g_main) {
        void* e = alloc(g_exception);
        at<void*>(e, H) = str(std::string("UnityException: ") + mi->name + " can only be called from the main thread.");
        *exc = e;
        return nullptr;
    }
    return mi->impl(obj, args);
}
API void* il2cpp_object_get_class(void* o) { return *(Class**)o; }
API void* il2cpp_object_unbox(void* o) { return (uint8_t*)o + H; }
API void* il2cpp_string_new(const char* s) { return str(s); }
API uint32_t il2cpp_array_length(void* a) { return (uint32_t)at<uintptr_t>(a, 3 * P); }
API void il2cpp_gc_wbarrier_set_field(void*, void** at_, void* v) { *at_ = v; }
API void il2cpp_format_exception(void* e, char* out, int n) { snprintf(out, n, "%s", text(at<void*>(e, H)).c_str()); }
API void il2cpp_free(void* p) { free(p); }

struct SeerRttiProbe { virtual int probe() { return 1; } };  // for the dump's C++ class list
API void* fake_rtti() { static SeerRttiProbe probe; return &probe; }
