// Lua scripts for menus. Shared menus carry scripts written by strangers, so three rules hold:
//  - Lua gets no file, process, loader or debug library (they are not even built, see Deps.cmake).
//  - The game is reached only through the functions below, which ask refusal() before every use.
//  - Every entry into Lua has a time limit, and every state a memory limit.
// All Lua runs on one thread of Seer's own. Lua is built as C++, so its errors are C++ throws.
#include "loathe/script.hpp"

#include "core/internal.hpp"
#include "features/hotkey.hpp"
#include "loathe/engine.hpp"
#include "loathe/features.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"
#include "loathe/world.hpp"
#include "self/pieces.hpp"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <windows.h>
#include <bcrypt.h>
#include <process.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>
#include <utility>

namespace loathe::script {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr size_t kMemory = 32 * 1024 * 1024, kSource = 200 * 1024;
constexpr auto kLimit = std::chrono::seconds(2);
constexpr int kHook = 100;          // instructions between looks at the clock
constexpr size_t kRunning = 8;      // scripts at once
constexpr size_t kHandlers = 50;    // timers, keys, draw functions or controls per script
constexpr size_t kShapes = 500;
constexpr size_t kLogLines = 500;
constexpr double kWork = 5e8;       // the most one string search may cost, see pattern_guard
constexpr lua_Integer kList = 1000000;  // the longest list a table function takes

// ---- what a script may not touch ---------------------------------------------

// name is p, or something inside p.
bool under(const std::string& name, std::string_view p)
{
    return name.size() >= p.size() && name.compare(0, p.size(), p) == 0 &&
           (name.size() == p.size() || std::string_view(".+`[<").find(name[p.size()]) != std::string_view::npos);
}

std::string lower_plain(const std::string& s)  // "call_deferred" and "CallDeferred" are one name
{
    std::string out;
    for (char c : s)
        if (c != '_') out += (char)std::tolower((unsigned char)c);
    return out;
}

bool one_of(const std::string& s, std::initializer_list<std::string_view> list) { return std::find(list.begin(), list.end(), s) != list.end(); }

bool system_class(const std::string& name)
{
    // Of .NET itself only plain data is allowed: much of the rest can reach files, the network,
    // other programs, or any method by its name.
    if (under(name, "System")) {
        if (under(name, "System.Collections")) return false;
        for (const char* safe : { "System.Object", "System.String", "System.ValueType", "System.Enum", "System.Array", "System.Boolean",
                                  "System.Byte", "System.SByte", "System.Int16", "System.UInt16", "System.Int32", "System.UInt32", "System.Int64",
                                  "System.UInt64", "System.Single", "System.Double", "System.Decimal", "System.Char", "System.Math",
                                  "System.DateTime", "System.TimeSpan", "System.Guid", "System.Nullable", "System.Random", "System.Text.StringBuilder" })
            if (under(name, safe)) return false;
        return true;
    }
    for (const char* p : { "Microsoft", "Mono", "MonoMod", "Internal", "Interop", "Newtonsoft", "HarmonyLib", "BepInEx", "MelonLoader", "LoatheBridge",
                           "SeerCode", "Steamworks", "Epic", "Ionic", "ICSharpCode", "MoonSharp", "NLua", "XLua", "IronPython", "RoslynCSharp",
                           "UnityEditor", "UnityEngine.Application", "UnityEngine.Networking", "UnityEngine.WWW", "UnityEngine.WWWForm",
                           "UnityEngine.ScreenCapture", "UnityEngine.PlayerPrefs", "UnityEngine.Windows", "UnityEngine.Profiling",
                           "UnityEngine.Diagnostics", "UnityEngine.CrashReporting", "UnityEngine.Analytics", "UnityEngine.AddressableAssets",
                           "UnityEngine.ResourceManagement", "UnityEngine.Video", "UnityEngine.Purchasing", "UnityEngine.Microphone",
                           "UnityEngine.WebCamTexture", "UnityEngine.Caching", "Unity.Services", "Unity.Networking", "Unity.IO", "Mirror", "Photon",
                           "FishNet", "Discord", "Galaxy", "BestHTTP", "RestSharp", "SQLite", "SharpCompress", "SevenZip", "ES3Internal" })
        if (under(name, p)) return true;
    return name.rfind("UnityEngine.AssetBundle", 0) == 0 || name.rfind("ES3", 0) == 0;  // ES3 is Easy Save, which writes files
}

bool godot_class(const std::string& name)
{
    std::string n = lower_plain(name);
    for (const char* p : { "http", "streampeer", "packetpeer", "enet", "websocket", "webrtc", "multiplayer", "javascript", "javaclass",
                           "gdextension", "nativeextension", "nativescript" })
        if (n.rfind(p, 0) == 0) return true;
    return one_of(n, { "os", "fileaccess", "diraccess", "file", "directory", "engine", "enginedebugger", "classdb", "script", "gdscript", "csharpscript",
                       "resourceloader", "resourcesaver", "expression", "thread", "workerthreadpool", "ip", "tcpserver", "udpserver", "udsserver",
                       "socketserver", "scenemultiplayer", "configfile", "projectsettings", "marshalls", "crypto", "cryptokey", "x509certificate",
                       "zipreader", "zippacker", "pckpacker", "image", "displayserver", "moviewriter", "editorinterface", "gd" });
}

bool unreal_class(const std::string& name)
{
    const std::string n = lower_plain(name);
    for (const char* p : { "http", "socket", "fileutil", "filelibrary", "filemanager", "python", "webbrowser", "download", "varest", "netdriver", "renderinglibrary", "imagewrit", "pathslibrary", "assetregistry",
                          "mediaplayer", "mediasource" })
        if (n.find(p) != std::string::npos) return true;
    return one_of(n, { "kismetsystemlibrary", "blueprintplatformlibrary", "platformlibrary", "console" });
}

const char* refused_member(const std::string& engine, bool godot, const std::string& member)
{
    static const char* why = "scripts are not allowed to use this";
    const std::string m = lower_plain(member);
    for (const char* p : { "consolecommand", "consoleexec", "sendtoconsole", "launchurl", "openurl", "clienttravel", "servertravel" })
        if (m.find(p) != std::string::npos) return why;
    if ((engine == "unity" || engine == "dotnet") &&
        one_of(m, { "sendmessage", "sendmessageupwards", "broadcastmessage", "invoke", "invokerepeating", "startcoroutine", "dynamicinvoke" }))
        return why;  // each runs a method picked by its name
    if (engine == "unreal" && one_of(m, { "savegametoslot", "asyncsavegametoslot", "deletegameinslot", "clienttravel", "clientteamtravel", "servertravel",
                                          "openlevel", "openlevelbyname", "openlevelbysoftobjectptr", "k2settimer", "k2settimerfornexttick", "quitgame",
                                          "processconsoleexec", "exec" }))
        return why;
    if (godot && one_of(m, { "call", "callv", "calldeferred", "calldeferredthreadgroup", "callthreadsafe", "callgroup", "callgroupflags", "propagatecall",
                             "set", "setdeferred", "setindexed", "setthreadsafe", "setdeferredthreadgroup", "setgroup", "setgroupflags", "setscript", "script",
                             "new", "rpc", "rpcid", "bytestovarwithobjects", "strtovar", "loadresourcepack" }))
        return why;
    return nullptr;
}

}  // namespace

// The one place that decides what a script may touch.
const char* refusal(const std::string& engine, const json& chain, const std::string& member)
{
    static const char* unknown = "Seer can not tell what kind of object this is, so scripts may not use it";
    if (!chain.is_array() || chain.empty()) return unknown;
    bool godot = engine == "godot";
    std::vector<std::string> names;
    for (auto& c : chain) {
        if (!c.is_string() || c.get_ref<const std::string&>().empty()) return unknown;
        std::string n = c.get<std::string>();
        if (n.rfind("Godot.", 0) == 0) n = n.substr(6), godot = true;
        names.push_back(std::move(n));
    }
    for (auto& n : names)
        if (system_class(n) || (godot && godot_class(n)) || (engine == "unreal" && unreal_class(n)))
            return "scripts are not allowed to use this: it can reach your files, other programs or the network";
    return member.empty() ? nullptr : refused_member(engine, godot, member);
}

namespace {

// ---- state -------------------------------------------------------------------

struct Restore { bool enabled = false, was_enabled = false, value = false; double was_value = 0; };
struct Timer { double every; Clock::time_point next; int fn; };
struct KeyBind { hotkey::Key key; hotkey::Watch watch; int fn; };
struct Control { std::string kind, title; int fn; bool on = false; double value = 0, min = 0, max = 0; };

struct State
{
    std::string id, hash, source;
    bool from_menu = false;         // started by the menu, so it follows the menu
    std::atomic<bool> stop{ false };
    // The rest belongs to the script thread.
    lua_State* L = nullptr;
    size_t used = 0;
    Clock::time_point deadline{};
    std::string dead;               // why it may run no further
    int draw_table = LUA_NOREF;
    std::vector<Timer> timers;
    std::vector<KeyBind> keys;
    std::vector<int> draws;
    std::vector<Control> controls;  // append only, a row id is the index
    std::vector<Shape> shapes;
    std::map<std::string, Restore> features;
    std::map<std::string, Clock::time_point> complained;
};

struct Item { std::string id, title, text, hash; };

std::mutex g_mutex;  // never held while Lua or a game engine runs
std::condition_variable g_wake;
std::map<std::string, std::shared_ptr<State>> g_states;
std::vector<std::shared_ptr<State>> g_closing;
std::deque<std::pair<std::string, json>> g_actions;
std::deque<json> g_log;
uint64_t g_seq = 0, g_run_ids = 0;
std::set<std::string> g_on, g_off, g_failed;  // script hashes. failed is not saved.
bool g_choices_loaded = false;
std::shared_ptr<const std::vector<Shape>> g_shapes = std::make_shared<const std::vector<Shape>>();
std::shared_ptr<const json> g_rows = std::make_shared<const json>(json::array());
std::function<void(const std::string&)> g_notify;
std::atomic<float> g_width{ 0 }, g_height{ 0 };
std::vector<Engine*> g_test_engines;
HANDLE g_thread = nullptr;
bool g_quit = false;

std::string no_addresses(const std::string& s)
{
    static const std::regex hex("0x[0-9A-Fa-f]{4,}");
    return std::regex_replace(s, hex, "?");
}

void log_line(const std::string& id, const char* level, const std::string& text, int line = 0)
{
    json row = { { "id", id }, { "level", level }, { "text", util::cut(no_addresses(text), 500) } };
    if (line > 0) row["line"] = line;
    std::lock_guard lock(g_mutex);
    row["seq"] = ++g_seq;
    g_log.push_back(std::move(row));
    if (g_log.size() > kLogLines) g_log.pop_front();
}

// "script:12: message" is where Lua puts the line.
std::pair<std::string, int> split_error(std::string e)
{
    static const std::regex at("^script:([0-9]{1,7}): ?");
    std::smatch m;
    int line = 0;
    if (std::regex_search(e, m, at)) line = std::stoi(m[1]), e = e.substr(m[0].length());
    return { e, line };
}

std::string sha256(const std::string& text)
{
    unsigned char out[32]{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)text.data(), (ULONG)text.size(), out, sizeof(out)) != 0)
        throw std::runtime_error("Windows could not check this script");
    std::string s;
    for (unsigned char c : out) s += "0123456789abcdef"[c >> 4], s += "0123456789abcdef"[c & 15];
    return s;
}

// ---- the player's choices ----------------------------------------------------

constexpr const char* kChoices = "mod_scripts.json";

void load_choices_locked()
{
    if (g_choices_loaded) return;
    g_choices_loaded = true;
    const auto file = files::load_json(paths::file(kChoices));
    for (auto [name, set] : { std::pair{ "on", &g_on }, std::pair{ "off", &g_off } })
        if (file.doc.is_object() && file.doc.contains(name) && file.doc[name].is_array())
            for (auto& h : file.doc[name])
                if (h.is_string() && set->size() < 1000) set->insert(h.get<std::string>());
}

void choose(const std::string& hash, bool on)
{
    std::lock_guard lock(g_mutex);
    load_choices_locked();
    (on ? g_on : g_off).insert(hash);
    (on ? g_off : g_on).erase(hash);
    g_failed.erase(hash);
    if (!files::write_atomic(paths::file(kChoices), json{ { "on", g_on }, { "off", g_off } }.dump()))
        log::warn("Scripts", "could not save which scripts are turned on");
}

// Turned on by this player on this PC. An exported menu's own scripts are part of the DLL the
// player chose to run, so those start on until the player turns them off.
bool allowed_locked(const std::string& hash)
{
    load_choices_locked();
    return g_on.contains(hash) || (detail::player() && !g_off.contains(hash));
}

std::vector<Item> menu_items()
{
    std::vector<Item> out;
    const json layout = menu::layout();
    for (auto& tab : layout.value("tabs", json::array()))
        for (auto& it : tab.value("items", json::array()))
            if (it.value("type", "") == "script") {
                const std::string text = it.value("text", "");
                out.push_back({ it.value("id", ""), it.value("title", "Script"), text, sha256(text) });
            }
    return out;
}

// ---- Lua plumbing ------------------------------------------------------------

State& of(lua_State* L) { return **static_cast<State**>(lua_getextraspace(L)); }

bool over(State& s)
{
    if (!s.dead.empty()) return true;
    if (s.stop) s.dead = "stopped";
    else if (Clock::now() > s.deadline) s.dead = "took too long";
    return !s.dead.empty();
}

void hook(lua_State* L, lua_Debug*)
{
    State& s = of(L);
    if (!over(s)) return;
    // From now on every instruction fails, so a pcall that catches this gets nowhere.
    lua_sethook(L, hook, LUA_MASKCOUNT, 1);
    luaL_where(L, 0);  // level 0: inside a hook that is the running function, so the line is right
    lua_pushstring(L, s.dead.c_str());
    lua_concat(L, 2);
    lua_error(L);
}

void check_time(lua_State* L)
{
    if (over(of(L))) {
        lua_sethook(L, hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "%s", of(L).dead.c_str());
    }
}

void* alloc(void* ud, void* p, size_t osize, size_t nsize)
{
    State& s = *static_cast<State*>(ud);
    if (!p) osize = 0;  // then osize is the kind of object, not a size
    if (nsize == 0) {
        std::free(p);
        s.used -= osize;
        return nullptr;
    }
    if (nsize > osize) {
        if (s.used - osize + nsize > kMemory) return nullptr;
        // Big allocations are slow instructions, which the hook alone would count too kindly.
        if (nsize > 65536 && s.L && over(s)) return nullptr;
    }
    void* q = std::realloc(p, nsize);
    if (q) s.used += nsize - osize;
    return q;
}

int panic(lua_State*) { throw std::runtime_error("the script broke Lua"); }

// C++ exceptions from the game engines become Lua errors with a line number.
template <lua_CFunction F> int safe(lua_State* L)
{
    std::string why;
    try {
        return F(L);
    } catch (const std::exception& e) {
        why = no_addresses(e.what());
    }
    return luaL_error(L, "%s", why.c_str());
}

std::string text_arg(lua_State* L, int i, size_t most)
{
    size_t n = 0;
    const char* s = luaL_checklstring(L, i, &n);
    return util::cut(std::string(s, n), most);
}

double number_arg(lua_State* L, int i)
{
    const double v = luaL_checknumber(L, i);
    luaL_argcheck(L, std::isfinite(v), i, "not a finite number");
    return v;
}

// ---- references to the game --------------------------------------------------

// What Lua holds. It only ever comes from an engine: a script can not make one from text.
struct Ref
{
    std::string engine, id, type, member, name;  // type: the class page, for static members
};
constexpr const char* kRef = "seer.ref";

void push_ref(lua_State* L, Ref ref)
{
    void* at = lua_newuserdatauv(L, sizeof(Ref), 0);
    new (at) Ref(std::move(ref));
    luaL_setmetatable(L, kRef);
}

Ref* to_ref(lua_State* L, int i) { return static_cast<Ref*>(luaL_testudata(L, i, kRef)); }

Ref& ref_arg(lua_State* L, int i)
{
    Ref* r = to_ref(L, i);
    if (!r) luaL_argerror(L, i, "expected a game value from seer.find or seer.all (was it nil?)");
    return *r;
}

std::vector<Engine*> engine_list()
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_test_engines.empty()) return g_test_engines;
    }
    return engines::all();
}

Engine& engine_of(const std::string& id)
{
    for (Engine* e : engine_list())
        if (e->id() == id) return *e;
    throw std::runtime_error("that part of the game is not running");
}

// Asked right before every use, of the object that is about to be used.
const char* reach(Engine& e, const std::string& id, const std::string& member)
{
    return refusal(e.id(), e.script_chain({ { "id", id } }), member);
}

void must_reach(Engine& e, const std::string& id, const std::string& member)
{
    if (const char* why = reach(e, id, member)) throw std::runtime_error(why);
}

bool object_id(const std::string& s) { return s.rfind("obj:", 0) == 0 || s.rfind("uobj:", 0) == 0 || s.rfind("cls:", 0) == 0; }

// An object an engine handed back: a ref, or nil when scripts may not have it.
void push_link(lua_State* L, Engine& e, const std::string& id, const std::string& name)
{
    if (reach(e, id, "")) lua_pushnil(L);
    else push_ref(L, { e.id(), id, "", "", util::cut(name, 200) });
}

// Engine values to Lua. Object ids become checked refs and addresses never get through.
void push_value(lua_State* L, Engine& e, const json& v, int depth = 0)
{
    luaL_checkstack(L, 4, "value too deep");
    if (v.is_boolean()) lua_pushboolean(L, v.get<bool>());
    else if (v.is_number_integer()) lua_pushinteger(L, (lua_Integer)v.get<int64_t>());
    else if (v.is_number()) lua_pushnumber(L, v.get<double>());
    else if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        if (object_id(s)) push_link(L, e, s, "");
        else if (s.rfind("@0x", 0) == 0) lua_pushnil(L);
        else lua_pushlstring(L, s.data(), s.size());
    } else if ((v.is_array() || v.is_object()) && depth < 4) {
        lua_newtable(L);
        lua_Integer n = 0;
        if (v.is_array())
            for (auto& x : v) {
                push_value(L, e, x, depth + 1);
                lua_rawseti(L, -2, ++n);
            }
        else
            for (auto& [k, x] : v.items()) {
                lua_pushlstring(L, k.data(), k.size());
                push_value(L, e, x, depth + 1);
                lua_rawset(L, -3);
            }
    } else lua_pushnil(L);
}

// Lua values to what a game takes: true/false, numbers, text and short lists of numbers.
json arg_value(lua_State* L, int i)
{
    switch (lua_type(L, i)) {
    case LUA_TNONE:
    case LUA_TNIL: return nullptr;
    case LUA_TBOOLEAN: return lua_toboolean(L, i) != 0;
    case LUA_TNUMBER:
        if (lua_isinteger(L, i)) return (int64_t)lua_tointeger(L, i);
        return number_arg(L, i);
    case LUA_TSTRING: {
        size_t n = 0;
        const char* p = lua_tolstring(L, i, &n);
        const std::string s(p, n);
        // Some engines read these as "the object at this address".
        if (n > 4096 || object_id(s) || s.rfind("0x", 0) == 0 || s.rfind("@0x", 0) == 0) throw std::runtime_error("that text can not be given to the game");
        return s;
    }
    case LUA_TTABLE: {
        json list = json::array();
        const lua_Unsigned n = lua_rawlen(L, i);
        if (n == 0 || n > 16) throw std::runtime_error("only a short list of numbers can be given to the game");
        for (lua_Unsigned k = 1; k <= n; k++) {
            lua_rawgeti(L, i, (lua_Integer)k);
            list.push_back(number_arg(L, -1));
            lua_pop(L, 1);
        }
        return list;
    }
    default: throw std::runtime_error("only numbers, text and true or false can be given to the game");
    }
}

struct Found { std::string owner; json row; };

// The row for a member on the object's page, or on the class page for static ones.
Found look_up(Engine& e, const Ref& ref, const std::string& member, bool method)
{
    for (const std::string& owner : { ref.id, ref.type }) {
        if (owner.empty()) continue;
        must_reach(e, owner, member);
        json ask = { { "id", owner } };
        if (!method) ask["member"] = member;  // the page leaves out the engine's own values, unless one is asked for
        const json page = e.inspect(ask);
        for (auto& section : page.value("sections", json::array()))
            for (auto& row : section.value("members", json::array()))
                if (row.value("name", "") == member && (row.value("kind", "") == "method") == method) return { owner, row };
    }
    return { ref.id, nullptr };
}

// The member a call is about: the one in the ref, or the name given after it.
std::string member_of(lua_State* L, const Ref& ref, int& next)
{
    if (!ref.member.empty()) return ref.member;
    return text_arg(L, next++, 200);
}

int api_find(lua_State* L)
{
    check_time(L);
    if (Ref* from = to_ref(L, 1)) {
        Ref r = *from;
        r.member = text_arg(L, 2, 200);
        must_reach(engine_of(r.engine), r.id, r.member);
        push_ref(L, std::move(r));
        return 1;
    }
    const std::string name = text_arg(L, 1, 200);
    const size_t dot = name.find_last_of('.');
    for (bool split : { false, true }) {
        if (split && dot == std::string::npos) break;
        const std::string cls = split ? name.substr(0, dot) : name, member = split ? name.substr(dot + 1) : "";
        if (cls.empty() || (split && member.empty())) continue;
        for (Engine* e : engine_list()) {
            const json found = e->script_find({ { "name", cls }, { "limit", 1 } });
            if (!found.is_object()) continue;
            Ref r{ e->id(), "", found.value("type", ""), member, cls };
            const json objects = found.value("objects", json::array());
            r.id = objects.empty() ? r.type : objects[0].value("id", "");
            if (!objects.empty()) r.name = util::cut(objects[0].value("name", cls), 200);
            if (r.id.empty()) continue;
            must_reach(*e, r.id, member);
            check_time(L);
            push_ref(L, std::move(r));
            return 1;
        }
    }
    lua_pushnil(L);
    lua_pushfstring(L, "%s was not found in the game right now", name.c_str());
    return 2;
}

int api_all(lua_State* L)
{
    check_time(L);
    const std::string name = text_arg(L, 1, 200);
    const lua_Integer limit = std::clamp<lua_Integer>(luaL_optinteger(L, 2, 500), 1, 500);
    for (Engine* e : engine_list()) {
        const json found = e->script_find({ { "name", name }, { "limit", limit } });
        if (!found.is_object()) continue;
        lua_newtable(L);
        lua_Integer n = 0;
        for (auto& o : found.value("objects", json::array())) {
            if (n >= limit) break;
            check_time(L);
            const std::string id = o.value("id", "");
            must_reach(*e, id, "");
            push_ref(L, { e->id(), id, found.value("type", ""), "", util::cut(o.value("name", name), 200) });
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    lua_newtable(L);
    return 1;
}

int api_get(lua_State* L)
{
    check_time(L);
    const Ref ref = ref_arg(L, 1);
    Engine& e = engine_of(ref.engine);
    int next = 2;
    if (ref.member.empty() && lua_isnoneornil(L, 2)) {  // an object itself: its name
        must_reach(e, ref.id, "");
        lua_pushlstring(L, ref.name.data(), ref.name.size());
        return 1;
    }
    const std::string member = member_of(L, ref, next);
    const Found f = look_up(e, ref, member, false);
    check_time(L);
    if (f.row.is_null()) return luaL_error(L, "there is no value called %s here", member.c_str());
    const json link = f.row.value("link", json()), value = f.row.value("value", json());
    if (link.is_string()) push_link(L, e, link.get<std::string>(), value.is_string() ? value.get<std::string>() : value.dump());
    else push_value(L, e, value);
    return 1;
}

int api_set(lua_State* L)
{
    check_time(L);
    const Ref ref = ref_arg(L, 1);
    Engine& e = engine_of(ref.engine);
    int next = 2;
    const std::string member = member_of(L, ref, next);
    luaL_checkany(L, next);
    const json value = arg_value(L, next);
    const Found f = look_up(e, ref, member, false);
    must_reach(e, f.owner, member);
    check_time(L);
    e.set({ { "id", f.owner }, { "member", member }, { "value", value } });
    return 0;
}

int api_call(lua_State* L)
{
    check_time(L);
    const Ref ref = ref_arg(L, 1);
    Engine& e = engine_of(ref.engine);
    int next = 2;
    const std::string member = member_of(L, ref, next);
    json args = json::array();
    if (lua_gettop(L) - next >= 16) return luaL_error(L, "too many values for one call");
    for (int i = next; i <= lua_gettop(L); i++) args.push_back(arg_value(L, i));
    const Found f = look_up(e, ref, member, true);
    must_reach(e, f.owner, member);
    check_time(L);
    const json r = e.invoke({ { "id", f.owner }, { "member", member }, { "args", args } });
    const json result = r.is_object() ? r.value("result", json()) : json();
    if (r.is_object() && r.contains("link") && r["link"].is_string())
        push_link(L, e, r["link"].get<std::string>(), result.is_string() ? result.get<std::string>() : result.dump());
    else push_value(L, e, result);
    return 1;
}

// ---- features, events, drawing, world ----------------------------------------

features::View feature_named(const std::string& name)
{
    const auto views = features::snapshot();
    for (auto& v : views)
        if (v.id == name) return v;
    for (auto& v : views)
        if (v.name == name) return v;
    throw std::runtime_error("there is no feature called " + name);
}

Restore& remember(State& s, const features::View& v)
{
    Restore& r = s.features[v.id];
    if (!r.enabled && !r.value) r.was_enabled = v.enabled, r.was_value = v.value;
    return r;
}

// The id is an upvalue, so :on() and .on() both work.
int feature_switch(lua_State* L, bool on)
{
    check_time(L);
    const features::View v = feature_named(lua_tostring(L, lua_upvalueindex(1)));
    if (v.is_action) {
        if (on && !features::trigger(v.id)) return luaL_error(L, "the feature could not run");
        return 0;
    }
    remember(of(L), v).enabled = true;
    if (!features::set_enabled(v.id, on)) return luaL_error(L, "the feature could not be switched, see the log");
    return 0;
}
int feature_on(lua_State* L) { return feature_switch(L, true); }
int feature_off(lua_State* L) { return feature_switch(L, false); }
int feature_set(lua_State* L)
{
    check_time(L);
    const double value = number_arg(L, lua_istable(L, 1) ? 2 : 1);
    const features::View v = feature_named(lua_tostring(L, lua_upvalueindex(1)));
    remember(of(L), v).value = true;
    if (!features::set_value(v.id, value)) return luaL_error(L, "the feature does not take a number");
    return 0;
}

int api_feature(lua_State* L)
{
    check_time(L);
    const features::View v = feature_named(text_arg(L, 1, 200));
    lua_createtable(L, 0, 3);
    for (auto [name, fn] : { std::pair{ "on", &safe<feature_on> }, std::pair{ "off", &safe<feature_off> }, std::pair{ "set", &safe<feature_set> } }) {
        lua_pushlstring(L, v.id.data(), v.id.size());
        lua_pushcclosure(L, fn, 1);
        lua_setfield(L, -2, name);
    }
    return 1;
}

// Keeps the function at index i for later.
int keep(lua_State* L, int i, size_t have)
{
    luaL_checktype(L, i, LUA_TFUNCTION);
    if (have >= kHandlers) luaL_error(L, "a script can have at most %d of these", (int)kHandlers);
    lua_pushvalue(L, i);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

Clock::time_point after(double seconds) { return Clock::now() + milliseconds((int64_t)(std::min(seconds, 1e6) * 1000)); }

int api_every(lua_State* L)
{
    const double every = std::max(number_arg(L, 1), 0.05);
    State& s = of(L);
    const int fn = keep(L, 2, s.timers.size());
    s.timers.push_back({ every, after(every), fn });
    return 0;
}

int api_on_key(lua_State* L)
{
    const std::string name = text_arg(L, 1, 32);
    const hotkey::Key key = hotkey::parse(name);
    if (!key.valid()) return luaL_error(L, "%s is not a key name, use one like H, F5 or Ctrl+H", name.c_str());
    State& s = of(L);
    const int fn = keep(L, 2, s.keys.size());
    s.keys.push_back({ key, {}, fn });
    return 0;
}

int api_draw(lua_State* L)
{
    State& s = of(L);
    s.draws.push_back(keep(L, 1, s.draws.size()));
    return 0;
}

int api_notify(lua_State* L)
{
    check_time(L);
    const std::string text = text_arg(L, 1, 200);
    log_line(of(L).id, "info", text);
    std::function<void(const std::string&)> show;
    {
        std::lock_guard lock(g_mutex);
        show = g_notify;
    }
    if (show) show(text);
    return 0;
}

// A value as text, without ever showing where it lives in memory.
void push_text(lua_State* L, int i)
{
    i = lua_absindex(L, i);
    if (luaL_getmetafield(L, i, "__tostring") != LUA_TNIL) {
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        if (lua_type(L, -1) != LUA_TSTRING) luaL_error(L, "__tostring must return text");
        return;
    }
    switch (lua_type(L, i)) {
    case LUA_TNIL:
    case LUA_TBOOLEAN:
    case LUA_TNUMBER:
    case LUA_TSTRING: luaL_tolstring(L, i, nullptr); break;
    default: lua_pushstring(L, luaL_typename(L, i));
    }
}

int safe_tostring(lua_State* L)
{
    luaL_checkany(L, 1);
    push_text(L, 1);
    return 1;
}

int api_log(lua_State* L)
{
    check_time(L);
    std::string line;
    for (int i = 1, n = lua_gettop(L); i <= n && line.size() < 500; i++) {
        push_text(L, i);
        if (i > 1) line += "  ";
        size_t len = 0;
        const char* s = lua_tolstring(L, -1, &len);
        line.append(s, std::min<size_t>(len, 500));
        lua_pop(L, 1);
    }
    log_line(of(L).id, "info", line);
    return 0;
}

uint32_t color_arg(lua_State* L, int i)
{
    if (lua_isnoneornil(L, i)) return 0xffffff;
    const std::string s = text_arg(L, i, 8);
    if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        luaL_argerror(L, i, "a color looks like #3ddc84");
    return (uint32_t)std::stoul(s.substr(1), nullptr, 16);
}

// d:text(...) puts the table first.
int draw_shape(lua_State* L, Shape::Kind kind, int numbers)
{
    State& s = of(L);
    Shape shape;
    shape.kind = kind;
    float* at[] = { &shape.a, &shape.b, &shape.c, &shape.d };
    for (int i = 0; i < numbers; i++) *at[i] = (float)std::clamp(number_arg(L, i + 2), -1e6, 1e6);
    if (kind == Shape::Text) shape.text = text_arg(L, 4, 200);
    shape.color = color_arg(L, numbers + (kind == Shape::Text ? 3 : 2));
    if (s.shapes.size() < kShapes) s.shapes.push_back(std::move(shape));
    return 0;
}
int d_text(lua_State* L) { return draw_shape(L, Shape::Text, 2); }
int d_box(lua_State* L) { return draw_shape(L, Shape::Box, 4); }
int d_line(lua_State* L) { return draw_shape(L, Shape::Line, 4); }
int d_circle(lua_State* L) { return draw_shape(L, Shape::Circle, 3); }

void push_vector(lua_State* L, const double v[3])
{
    lua_createtable(L, 0, 3);
    const char* names[] = { "x", "y", "z" };
    for (int i = 0; i < 3; i++) {
        lua_pushnumber(L, v[i]);
        lua_setfield(L, -2, names[i]);
    }
}

bool camera_now(world::Camera& camera)
{
    for (Engine* e : engine_list())
        if (e->world_camera(camera) && camera.ok) return true;
    return false;
}

void screen_size(double& w, double& h)
{
    w = g_width, h = g_height;
    if (w > 0 && h > 0) return;
    struct Best { RECT rect{}; long area = 0; } best;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        RECT r{};
        Best& b = *reinterpret_cast<Best*>(out);
        if (pid == GetCurrentProcessId() && IsWindowVisible(window) && GetClientRect(window, &r) && r.right * r.bottom > b.area)
            b = { r, r.right * r.bottom };
        return TRUE;
    }, (LPARAM)&best);
    w = best.area ? best.rect.right : 1280, h = best.area ? best.rect.bottom : 720;
}

int api_camera(lua_State* L)
{
    check_time(L);
    world::Camera c;
    if (!camera_now(c)) return lua_pushnil(L), 1;
    lua_createtable(L, 0, 4);
    push_vector(L, c.pos), lua_setfield(L, -2, "pos");
    push_vector(L, c.forward), lua_setfield(L, -2, "forward");
    push_vector(L, c.up), lua_setfield(L, -2, "up");
    lua_pushnumber(L, c.fov_y), lua_setfield(L, -2, "fov");
    return 1;
}

int api_player(lua_State* L)
{
    check_time(L);
    for (Engine* e : engine_list()) {
        const json p = e->world_player();
        if (!p.is_object() || !p.contains("pos") || !p["pos"].is_array() || p["pos"].size() != 3) continue;
        double pos[3];
        for (int i = 0; i < 3; i++) pos[i] = p["pos"][i].get<double>();
        push_vector(L, pos);
        lua_pushstring(L, p.value("map", "").c_str()), lua_setfield(L, -2, "map");
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int api_project(lua_State* L)
{
    check_time(L);
    double point[3];
    if (lua_istable(L, 1)) {
        const char* names[] = { "x", "y", "z" };
        for (int i = 0; i < 3; i++) {
            lua_pushstring(L, names[i]);
            lua_rawget(L, 1);
            point[i] = number_arg(L, -1);
            lua_pop(L, 1);
        }
    } else
        for (int i = 0; i < 3; i++) point[i] = number_arg(L, i + 1);
    world::Camera c;
    double w, h, x = 0, y = 0;
    screen_size(w, h);
    if (!camera_now(c) || !world::project(c, w, h, point, x, y)) return lua_pushnil(L), 1;
    lua_pushnumber(L, x);
    lua_pushnumber(L, y);
    return 2;
}

int add_control(lua_State* L, Control c, int fn_arg)
{
    State& s = of(L);
    c.fn = keep(L, fn_arg, s.controls.size());
    s.controls.push_back(std::move(c));
    return 0;
}
int api_button(lua_State* L) { return add_control(L, { "button", text_arg(L, 1, 80), 0 }, 2); }
int api_toggle(lua_State* L) { return add_control(L, { "toggle", text_arg(L, 1, 80), 0 }, 2); }
int api_slider(lua_State* L)
{
    Control c{ "slider", text_arg(L, 1, 80), 0 };
    c.min = number_arg(L, 2), c.max = number_arg(L, 3);
    luaL_argcheck(L, c.max > c.min, 3, "the biggest value must be above the smallest");
    c.value = std::clamp(number_arg(L, 4), c.min, c.max);
    return add_control(L, std::move(c), 5);
}

// ---- the sandbox -------------------------------------------------------------

// Calls the library function kept as the first upvalue with the arguments as they are.
int original(lua_State* L)
{
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

// __gc runs with the time limit switched off, and __close can run that way too.
int safe_setmetatable(lua_State* L)
{
    if (lua_istable(L, 2))
        for (const char* key : { "__gc", "__close" }) {
            lua_pushstring(L, key);
            if (lua_rawget(L, 2) != LUA_TNIL) return luaL_error(L, "scripts can not use %s", key);
            lua_pop(L, 1);
        }
    return original(L);
}

// A new coroutine counts its instructions from zero, so starting one looks at the clock itself.
int timed(lua_State* L)
{
    check_time(L);
    return original(L);
}

int safe_rep(lua_State* L)
{
    check_time(L);
    size_t n = 0, sep = 0;
    luaL_checklstring(L, 1, &n);
    luaL_optlstring(L, 3, "", &sep);
    const lua_Integer times = luaL_checkinteger(L, 2);
    if (times > (1 << 20) || (times > 0 && (double)(n + sep) * (double)times > (1 << 20))) return luaL_error(L, "string.rep result too large");
    return original(L);
}

// The pattern matcher runs in C where the hook can not fire, and a few repeats in one pattern make
// it take longer than anyone will wait. So the worst case is worked out before it starts.
void pattern_guard(lua_State* L, bool plain)
{
    check_time(L);
    size_t n = 0, m = 0;
    luaL_checklstring(L, 1, &n);
    const char* p = luaL_checklstring(L, 2, &m);
    if (n > (1 << 20) || m > 200) luaL_error(L, "text or pattern too long to search");
    if ((double)(n + 1) * (double)(m + 1) > kWork) luaL_error(L, "text too long for this search");
    if (plain) return;
    int repeats = 0;
    for (size_t i = 0; i < m; i++) {
        if (p[i] == '%') {
            if (i + 1 < m && (p[i + 1] == 'b' || (p[i + 1] >= '1' && p[i + 1] <= '9'))) repeats++;  // these scan text too
            i++;
        } else if (p[i] == '[') {
            size_t j = i + 1;
            if (j < m && p[j] == '^') j++;
            if (j < m && p[j] == ']') j++;
            while (j < m && p[j] != ']') j += p[j] == '%' ? 2 : 1;
            i = j;
        } else if (p[i] == '*' || p[i] == '+' || p[i] == '-' || p[i] == '?') repeats++;
    }
    // gmatch does not anchor on ^, so it tries every start like the rest.
    const int starts = m > 0 && p[0] == '^' && !lua_tointeger(L, lua_upvalueindex(2)) ? 0 : 1;
    if (repeats && std::pow((double)n + 1, repeats + starts) > kWork) luaL_error(L, "this pattern could take too long on text this long, make it simpler");
}
int safe_find(lua_State* L) { return pattern_guard(L, lua_toboolean(L, 4)), original(L); }
int safe_match(lua_State* L) { return pattern_guard(L, false), original(L); }

int safe_format(lua_State* L)
{
    check_time(L);
    size_t n = 0;
    const char* f = luaL_checklstring(L, 1, &n);
    for (size_t i = 0; i < n; i++) {
        if (f[i] != '%') continue;
        i++;
        while (i < n && f[i] && std::string_view("-+ #0123456789.").find(f[i]) != std::string_view::npos) i++;
        if (i < n && f[i] == 'p') return luaL_error(L, "%%p is not available");
    }
    for (int i = 2, top = lua_gettop(L); i <= top; i++) {
        const int t = lua_type(L, i);
        if (t == LUA_TNIL || t == LUA_TBOOLEAN || t == LUA_TNUMBER || t == LUA_TSTRING) continue;
        push_text(L, i);
        lua_replace(L, i);
    }
    return original(L);
}

// The table functions loop in C. Only plain tables of a sane length are let through.
void plain_list(lua_State* L, int i)
{
    check_time(L);
    luaL_checktype(L, i, LUA_TTABLE);
    if (lua_getmetatable(L, i)) luaL_error(L, "this works only on a table without a metatable");
    if (lua_rawlen(L, i) > (lua_Unsigned)kList) luaL_error(L, "the list is too long");
}
void short_range(lua_State* L, lua_Integer from, lua_Integer to)
{
    if (to >= from && (lua_Unsigned)to - (lua_Unsigned)from >= (lua_Unsigned)kList) luaL_error(L, "the range is too long");
}
int safe_list(lua_State* L) { return plain_list(L, 1), original(L); }  // insert, remove, sort
int safe_range(lua_State* L)  // unpack and concat
{
    plain_list(L, 1);
    const int first = (int)lua_tointeger(L, lua_upvalueindex(2));
    short_range(L, luaL_optinteger(L, first, 1), luaL_optinteger(L, first + 1, (lua_Integer)lua_rawlen(L, 1)));
    return original(L);
}
int safe_move(lua_State* L)
{
    plain_list(L, 1);
    if (!lua_isnoneornil(L, 5)) plain_list(L, 5);
    short_range(L, luaL_checkinteger(L, 2), luaL_checkinteger(L, 3));
    return original(L);
}

// lib.name = fn, with the library's own function (and extra, when given) as upvalues.
void wrap(lua_State* L, const char* lib, const char* name, lua_CFunction fn, int extra = 0)
{
    if (lib) lua_getglobal(L, lib);
    else lua_pushglobaltable(L);
    lua_getfield(L, -1, name);
    lua_pushinteger(L, extra);
    lua_pushcclosure(L, fn, 2);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

void drop(lua_State* L, const char* lib, const char* name)
{
    if (lib) lua_getglobal(L, lib);
    else lua_pushglobaltable(L);
    lua_pushnil(L);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
}

void set_functions(lua_State* L, std::initializer_list<luaL_Reg> list)
{
    for (auto& r : list) {
        lua_pushcfunction(L, r.func);
        lua_setfield(L, -2, r.name);
    }
}

int ref_text(lua_State* L)
{
    const Ref& r = *static_cast<Ref*>(luaL_checkudata(L, 1, kRef));
    const std::string text = r.member.empty() ? r.name : r.name + "." + r.member;
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}
int ref_gc(lua_State* L)
{
    static_cast<Ref*>(luaL_checkudata(L, 1, kRef))->~Ref();
    return 0;
}

// Runs inside lua_pcall.
int setup(lua_State* L)
{
    for (auto [name, open] : { std::pair{ "_G", luaopen_base }, std::pair{ "string", luaopen_string }, std::pair{ "table", luaopen_table },
                               std::pair{ "math", luaopen_math }, std::pair{ "utf8", luaopen_utf8 }, std::pair{ "coroutine", luaopen_coroutine } }) {
        luaL_requiref(L, name, open, 1);
        lua_pop(L, 1);
    }
    // xpcall's handler and coroutine.close can both run code with the time limit switched off.
    for (const char* name : { "load", "loadfile", "dofile", "require", "collectgarbage", "print", "xpcall", "warn" }) drop(L, nullptr, name);
    drop(L, "string", "dump");
    drop(L, "coroutine", "close");

    wrap(L, nullptr, "setmetatable", safe_setmetatable);
    wrap(L, "coroutine", "create", timed);
    wrap(L, "coroutine", "resume", timed);
    wrap(L, "string", "rep", safe_rep);
    wrap(L, "string", "find", safe_find);
    for (const char* name : { "match", "gsub" }) wrap(L, "string", name, safe_match);
    wrap(L, "string", "gmatch", safe_match, 1);
    wrap(L, "string", "format", safe_format);
    for (const char* name : { "insert", "remove", "sort" }) wrap(L, "table", name, safe_list);
    wrap(L, "table", "unpack", safe_range, 2);
    wrap(L, "table", "concat", safe_range, 3);
    wrap(L, "table", "move", safe_move);

    lua_pushcfunction(L, safe_tostring);
    lua_setglobal(L, "tostring");
    lua_pushliteral(L, "");
    if (lua_getmetatable(L, -1)) {
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "__metatable");
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    luaL_newmetatable(L, kRef);
    set_functions(L, { { "__tostring", ref_text }, { "__gc", ref_gc } });
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);

    lua_newtable(L);  // seer
    set_functions(L, { { "find", safe<api_find> }, { "all", safe<api_all> }, { "get", safe<api_get> }, { "set", safe<api_set> },
                       { "call", safe<api_call> }, { "feature", safe<api_feature> }, { "every", safe<api_every> }, { "on_key", safe<api_on_key> },
                       { "notify", safe<api_notify> }, { "log", safe<api_log> }, { "draw", safe<api_draw> } });
    lua_newtable(L);
    set_functions(L, { { "camera", safe<api_camera> }, { "player", safe<api_player> }, { "project", safe<api_project> } });
    lua_setfield(L, -2, "world");
    lua_newtable(L);
    set_functions(L, { { "button", safe<api_button> }, { "toggle", safe<api_toggle> }, { "slider", safe<api_slider> } });
    lua_setfield(L, -2, "menu");
    lua_setglobal(L, "seer");
    lua_getglobal(L, "seer");
    lua_getfield(L, -1, "log");
    lua_setglobal(L, "print");
    lua_pop(L, 1);

    lua_newtable(L);  // the d that draw functions get
    set_functions(L, { { "text", safe<d_text> }, { "box", safe<d_box> }, { "line", safe<d_line> }, { "circle", safe<d_circle> } });
    for (const char* name : { "width", "height" }) {
        lua_pushinteger(L, 0);
        lua_setfield(L, -2, name);
    }
    of(L).draw_table = luaL_ref(L, LUA_REGISTRYINDEX);

    // wrap, written over the checked create and resume: the library's own one closes coroutines.
    static const char kWrap[] =
        "local create, resume, fail = coroutine.create, coroutine.resume, error\n"
        "local function pass(ok, ...) if not ok then fail((...), 0) end return ... end\n"
        "coroutine.wrap = function(f) local co = create(f) return function(...) return pass(resume(co, ...)) end end\n";
    if (luaL_loadbufferx(L, kWrap, sizeof(kWrap) - 1, "=seer", "t") != LUA_OK) lua_error(L);
    lua_call(L, 0, 0);
    return 0;
}

lua_State* new_state(State& s)
{
    lua_State* L = lua_newstate(alloc, &s);
    if (!L) throw std::runtime_error("not enough memory for a script");
    *static_cast<State**>(lua_getextraspace(L)) = &s;
    lua_atpanic(L, panic);
    return L;
}

std::string error_text(lua_State* L)
{
    return lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "the script failed with an error that is not text";
}

// ---- running -----------------------------------------------------------------

// The function and its arguments are already on the stack. Every way into script code is here.
bool enter(State& s, int args)
{
    s.deadline = Clock::now() + kLimit;
    if (over(s)) return lua_settop(s.L, 0), false;
    lua_sethook(s.L, hook, LUA_MASKCOUNT, kHook);
    bool ok = false;
    std::string why;
    try {
        ok = lua_pcall(s.L, args, 0, 0) == LUA_OK;
        if (!ok) why = error_text(s.L);
        lua_settop(s.L, 0);
    } catch (const std::exception& e) {
        s.dead = why = e.what();
    }
    if (ok && s.dead.empty()) return true;
    if (s.dead == "stopped") return false;
    auto [text, line] = split_error(why);
    if (!s.dead.empty()) text = s.dead;
    // A callback that fails every tick says so once every few seconds.
    if (s.complained.size() > 100) s.complained.clear();
    auto& last = s.complained[text + std::to_string(line)];
    if (Clock::now() - last > std::chrono::seconds(5)) log_line(s.id, "error", text, line), last = Clock::now();
    return false;
}

void boot(State& s)
{
    s.L = new_state(s);
    s.deadline = Clock::now() + kLimit;
    lua_pushcfunction(s.L, setup);
    if (lua_pcall(s.L, 0, 0, 0) != LUA_OK) {
        s.dead = "could not start: " + error_text(s.L);
        log_line(s.id, "error", s.dead);
        return;
    }
    // Text only: Lua does not check bytecode, and bad bytecode can do anything.
    if (luaL_loadbufferx(s.L, s.source.data(), s.source.size(), "=script", "t") != LUA_OK) {
        s.dead = error_text(s.L);
        const auto [text, line] = split_error(s.dead);
        log_line(s.id, "error", text, line);
        return;
    }
    if (!enter(s, 0) && s.dead.empty()) s.dead = "error";  // a script whose first run fails is not left half set up
}

// A stopped script gives its features back and takes its drawing and controls with it.
void close(State& s)
{
    for (auto& [id, r] : s.features) {
        if (r.enabled) features::set_enabled(id, r.was_enabled);
        if (r.value) features::set_value(id, r.was_value);
    }
    s.features.clear();
    s.shapes.clear();
    if (s.L) lua_close(s.L);
    s.L = nullptr;
}

void sync_menu(const std::vector<Item>& items)
{
    std::lock_guard lock(g_mutex);
    std::set<std::string> wanted;
    for (const Item& item : items) {
        if (!allowed_locked(item.hash) || g_failed.contains(item.hash)) continue;
        wanted.insert(item.id);
        auto it = g_states.find(item.id);
        if (it != g_states.end() && (!it->second->from_menu || (it->second->hash == item.hash && !it->second->stop))) continue;
        if (it == g_states.end() && g_states.size() >= kRunning) continue;
        auto s = std::make_shared<State>();
        s->id = item.id, s->source = item.text, s->hash = item.hash, s->from_menu = true;
        if (it != g_states.end()) it->second->stop = true, g_closing.push_back(it->second);
        g_states[item.id] = s;
    }
    // Turned off, removed, or its text changed.
    for (auto& [id, s] : g_states)
        if (s->from_menu && !wanted.contains(id)) s->stop = true;
}

void publish(const std::vector<Item>& items)
{
    std::vector<std::shared_ptr<State>> states;
    {
        std::lock_guard lock(g_mutex);
        for (auto& [id, s] : g_states)
            if (s->L && !s->stop) states.push_back(s);
    }
    auto shapes = std::make_shared<std::vector<Shape>>();
    json rows = json::array();
    std::set<std::string> listed;
    auto controls = [&](const State& s) {
        for (size_t i = 0; i < s.controls.size(); i++) {
            const Control& c = s.controls[i];
            json row = { { "id", std::to_string(i) + ":" + s.id }, { "kind", c.kind }, { "title", c.title } };
            if (c.kind == "toggle") row["on"] = c.on;
            if (c.kind == "slider") row["value"] = c.value, row["min"] = c.min, row["max"] = c.max;
            rows.push_back(std::move(row));
        }
    };
    for (const Item& item : items) {
        auto it = std::find_if(states.begin(), states.end(), [&](auto& s) { return s->id == item.id; });
        rows.push_back({ { "id", "s:" + item.id }, { "kind", "script" }, { "title", item.title }, { "on", it != states.end() } });
        if (it != states.end()) controls(**it), listed.insert(item.id);
    }
    for (auto& s : states) {
        if (!listed.contains(s->id)) controls(*s);
        shapes->insert(shapes->end(), s->shapes.begin(), s->shapes.end());
    }
    std::lock_guard lock(g_mutex);
    g_shapes = std::move(shapes);
    if (*g_rows != rows) {
        g_rows = std::make_shared<const json>(std::move(rows));
        self::menu_touch();
    }
}

void handle(const std::vector<Item>& items, const std::string& row, const json& value)
{
    if (row.rfind("s:", 0) == 0) {
        for (const Item& item : items)
            if (item.id == row.substr(2)) {
                bool running;
                {
                    std::lock_guard lock(g_mutex);
                    running = g_states.contains(item.id);
                }
                const bool on = value.is_boolean() ? value.get<bool>() : !running;
                choose(item.hash, on);
                if (!on) stop(item.id);
            }
        return;  // sync_menu starts what was turned on
    }
    const size_t colon = row.find(':');
    if (colon == std::string::npos || colon == 0 || colon > 3 || row.find_first_not_of("0123456789") != colon) return;
    std::shared_ptr<State> s;
    {
        std::lock_guard lock(g_mutex);
        if (auto it = g_states.find(row.substr(colon + 1)); it != g_states.end()) s = it->second;
    }
    const size_t n = std::stoul(row.substr(0, colon));
    if (!s || !s->L || !s->dead.empty() || n >= s->controls.size()) return;
    Control& c = s->controls[n];
    const int fn = c.fn;  // the callback may add controls, which moves c
    if (c.kind == "button") {
        lua_rawgeti(s->L, LUA_REGISTRYINDEX, fn);
        enter(*s, 0);
    } else if (c.kind == "toggle") {
        c.on = value.is_boolean() ? value.get<bool>() : !c.on;
        const bool on = c.on;
        lua_rawgeti(s->L, LUA_REGISTRYINDEX, fn);
        lua_pushboolean(s->L, on);
        enter(*s, 1);
    } else if (value.is_number() && std::isfinite(value.get<double>())) {
        c.value = std::clamp(value.get<double>(), c.min, c.max);
        const double v = c.value;
        lua_rawgeti(s->L, LUA_REGISTRYINDEX, fn);
        lua_pushnumber(s->L, v);
        enter(*s, 1);
    }
}

void tick(State& s, bool frame)
{
    const auto now = Clock::now();
    // By index: a callback may add more.
    for (size_t i = 0; i < s.timers.size() && s.dead.empty() && !s.stop; i++) {
        if (now < s.timers[i].next) continue;
        s.timers[i].next = after(s.timers[i].every);
        lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.timers[i].fn);
        enter(s, 0);
    }
    for (size_t i = 0; i < s.keys.size() && s.dead.empty() && !s.stop; i++) {
        if (hotkey::typing() || !s.keys[i].watch.pressed(s.keys[i].key)) continue;
        lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.keys[i].fn);
        enter(s, 0);
    }
    if (!frame || s.draws.empty()) return;
    s.shapes.clear();
    double w, h;
    screen_size(w, h);
    for (size_t i = 0; i < s.draws.size() && s.dead.empty() && !s.stop; i++) {
        try {
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.draws[i]);
            lua_rawgeti(s.L, LUA_REGISTRYINDEX, s.draw_table);
            for (auto [name, size] : { std::pair{ "width", w }, std::pair{ "height", h } }) {
                lua_pushstring(s.L, name);
                lua_pushinteger(s.L, (lua_Integer)size);
                lua_rawset(s.L, -3);
            }
            enter(s, 1);
        } catch (const std::exception& e) {
            s.dead = e.what();
        }
    }
}

unsigned __stdcall run_scripts(void*)
{
    std::vector<Item> items;
    Clock::time_point menu_at{}, frame_at{};
    uint64_t menu_seen = ~0ull;
    for (;;) {
        std::deque<std::pair<std::string, json>> actions;
        {
            std::unique_lock lock(g_mutex);
            g_wake.wait_for(lock, milliseconds(g_states.empty() ? 100 : 10), [] { return g_quit || !g_actions.empty(); });
            if (g_quit) break;
            actions.swap(g_actions);
        }
        try {
            if (Clock::now() - menu_at > milliseconds(300) || menu::revision() != menu_seen || !actions.empty()) {
                menu_at = Clock::now(), menu_seen = menu::revision();
                items = menu_items();
            }
            for (auto& [row, value] : actions) handle(items, row, value);
            sync_menu(items);

            std::vector<std::shared_ptr<State>> states, closing;
            {
                std::lock_guard lock(g_mutex);
                closing.swap(g_closing);
                for (auto& [id, s] : g_states) states.push_back(s);
            }
            for (auto& s : closing) close(*s);
            const bool frame = Clock::now() - frame_at > milliseconds(33);
            if (frame) frame_at = Clock::now();
            for (auto& s : states) {
                if (!s->L && !s->stop) boot(*s);
                if (s->L && s->dead.empty() && !s->stop) tick(*s, frame);
                if (s->dead.empty() && !s->stop) continue;
                // A script that failed or hung must not start again by itself.
                if (!s->dead.empty() && s->dead != "stopped") {
                    choose(s->hash, false);
                    std::lock_guard lock(g_mutex);
                    g_failed.insert(s->hash);
                }
                close(*s);
                std::lock_guard lock(g_mutex);
                if (auto it = g_states.find(s->id); it != g_states.end() && it->second == s) g_states.erase(it);
            }
            publish(items);
        } catch (const std::exception& e) {
            log::warn("Scripts", "{}", e.what());
            Sleep(500);
        }
    }
    std::vector<std::shared_ptr<State>> all;
    {
        std::lock_guard lock(g_mutex);
        all.swap(g_closing);
        for (auto& [id, s] : g_states) all.push_back(s);
        g_states.clear();
        g_actions.clear();
    }
    for (auto& s : all) close(*s);
    publish({});
    return 0;
}

}  // namespace

std::shared_ptr<const std::vector<Shape>> latest_shapes()
{
    static std::shared_ptr<const std::vector<Shape>> last = std::make_shared<const std::vector<Shape>>();
    static std::mutex own;
    std::lock_guard keep_last(own);
    if (std::unique_lock lock(g_mutex, std::try_to_lock); lock) last = g_shapes;
    return last;
}

std::shared_ptr<const json> latest_rows()
{
    static std::shared_ptr<const json> last = std::make_shared<const json>(json::array());
    static std::mutex own;
    std::lock_guard keep_last(own);
    if (std::unique_lock lock(g_mutex, std::try_to_lock); lock) last = g_rows;
    return last;
}

void set_screen(float width, float height) { g_width = width, g_height = height; }

void act(const std::string& row_id, const json& value)
{
    {
        std::lock_guard lock(g_mutex);
        if (g_thread && g_actions.size() < 100) g_actions.emplace_back(row_id, value);
    }
    g_wake.notify_all();
}

void on_notify(std::function<void(const std::string&)> show)
{
    std::lock_guard lock(g_mutex);
    g_notify = std::move(show);
}

void test_engines(std::vector<Engine*> list)
{
    std::lock_guard lock(g_mutex);
    g_test_engines = std::move(list);
}

void start()
{
    std::lock_guard lock(g_mutex);
    if (g_thread) return;
    g_quit = false;
    g_choices_loaded = false;
    g_on.clear(), g_off.clear(), g_failed.clear();
    // Room for Lua's deepest allowed nesting; a game's default thread stack can be small.
    g_thread = (HANDLE)_beginthreadex(nullptr, 8 * 1024 * 1024, run_scripts, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
}

void shutdown()
{
    HANDLE thread;
    {
        std::lock_guard lock(g_mutex);
        g_quit = true;
        for (auto& [id, s] : g_states) s->stop = true;
        thread = std::exchange(g_thread, nullptr);
    }
    g_wake.notify_all();
    if (!thread) return;
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
}

json check(const std::string& text)
{
    if (text.size() > kSource) return { { "ok", false }, { "error", "the script is longer than 200 KB" } };
    State s;
    s.deadline = Clock::now() + kLimit;
    std::unique_ptr<lua_State, void (*)(lua_State*)> L(new_state(s), lua_close);
    if (luaL_loadbufferx(L.get(), text.data(), text.size(), "=script", "t") == LUA_OK) return { { "ok", true } };
    const auto [why, line] = split_error(error_text(L.get()));
    json r = { { "ok", false }, { "error", why } };
    if (line > 0) r["line"] = line;
    return r;
}

json run(const std::string& text, const std::string& wanted_id)
{
    if (const json checked = check(text); !checked["ok"].get<bool>())
        throw std::runtime_error((checked.contains("line") ? "Line " + std::to_string(checked["line"].get<int>()) + ": " : "") + checked.value("error", ""));
    if (wanted_id.size() > 64) throw std::runtime_error("the script id is too long");
    const std::string hash = sha256(text);
    bool in_menu = false;
    for (const Item& item : menu_items()) in_menu = in_menu || item.id == wanted_id;
    auto s = std::make_shared<State>();
    {
        std::lock_guard lock(g_mutex);
        if (!g_thread) throw std::runtime_error("scripts are not running yet");
        s->id = wanted_id.empty() ? "run-" + std::to_string(++g_run_ids) : wanted_id;
        auto it = g_states.find(s->id);
        if (it == g_states.end() && g_states.size() >= kRunning) throw std::runtime_error("Too many scripts are running. Stop one first.");
        if (it != g_states.end()) it->second->stop = true, g_closing.push_back(it->second);
        s->source = text, s->hash = hash;
        g_states[s->id] = s;
        g_failed.erase(hash);
    }
    // Running one of the menu's own scripts is this player turning it on.
    if (in_menu) choose(hash, true);
    g_wake.notify_all();
    return { { "id", s->id } };
}

void stop(const std::string& id)
{
    std::string hash;
    {
        std::lock_guard lock(g_mutex);
        if (auto it = g_states.find(id); it != g_states.end()) it->second->stop = true, hash = it->second->hash;
    }
    for (const Item& item : menu_items())
        if (item.id == id) {
            choose(item.hash, false);
            if (!hash.empty() && hash != item.hash) choose(hash, false);
        }
    g_wake.notify_all();
}

json log_since(uint64_t since)
{
    std::lock_guard lock(g_mutex);
    json lines = json::array(), running = json::array();
    for (auto& row : g_log)
        if (row["seq"].get<uint64_t>() > since) lines.push_back(row);
    for (auto& [id, s] : g_states)
        if (!s->stop) running.push_back(id);
    return { { "lines", lines }, { "running", running }, { "next", g_seq } };
}

bool clean_item(const json& in, json& out)
{
    if (!in.contains("id") || !in["id"].is_string() || !in.contains("text") || !in["text"].is_string()) return false;
    const std::string id = in["id"].get<std::string>();
    if (id.empty() || id.size() > 64 || in["text"].get_ref<const std::string&>().size() > kSource) return false;
    out = { { "type", "script" }, { "id", id }, { "title", "Script" }, { "text", in["text"] } };
    if (in.contains("title") && in["title"].is_string()) out["title"] = util::cut(in["title"].get<std::string>(), 80);
    return true;
}

json in_layout(const json& layout)
{
    json out = json::array();
    for (auto& tab : layout.value("tabs", json::array()))
        for (auto& it : tab.value("items", json::array()))
            if (it.value("type", "") == "script") out.push_back({ { "title", it.value("title", "Script") }, { "text", it.value("text", "") } });
    return out;
}

void keep_on(json& layout)
{
    if (!layout.contains("tabs")) return;
    for (auto& tab : layout["tabs"]) {
        if (!tab.contains("items")) continue;
        json kept = json::array();
        for (auto& it : tab["items"]) {
            bool drop_it = false;
            if (it.value("type", "") == "script") {
                const std::string hash = sha256(it.value("text", ""));
                std::lock_guard lock(g_mutex);
                load_choices_locked();
                drop_it = !g_on.contains(hash);
            }
            if (!drop_it) kept.push_back(it);
        }
        tab["items"] = std::move(kept);
    }
}

}  // namespace loathe::script
