// Godot 4.1 and later, through Godot's own extension interface (godot_api.hpp): the
// scene tree, script and engine properties, methods, features and dumps, with no
// offsets to look up. Older games fall back to the memory reader in godot.cpp.
#include "engines/gdscript_code.hpp"
#include "loathe/paths.hpp"
#include "engines/common.hpp"
#include "godot_hint.hpp"
#include "engines/factories.hpp"
#include "engines/godot_api.hpp"
#include "loathe/world.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "core/main_thread.hpp"
#include "self/self.hpp"

#include <chrono>
#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

namespace loathe::engines {

namespace {

using godot::Var;

// PropertyUsageFlags
constexpr int64_t kGroups = 64 | 128 | 256, kCategory = 128, kScriptVar = 4096, kReadOnly = 1 << 28;

struct Prop { std::string name, cls; int type = 0; int64_t usage = 0, hint = 0; std::string hint_string; };

std::vector<Prop> props_from(const Var& list)
{
    std::vector<Prop> out;
    const Var name = Var::of(std::string("name")), type = Var::of(std::string("type")), usage = Var::of(std::string("usage")), cls = Var::of(std::string("class_name"));
    const Var hint = Var::of(std::string("hint")), hint_string = Var::of(std::string("hint_string"));
    int64_t n = list.call("size").i64();
    for (int64_t i = 0; i < n; i++) {
        Var d = list.at(i);
        out.push_back({ d.key(name).str(), d.key(cls).str(), (int)d.key(type).i64(), d.key(usage).i64(), d.key(hint).i64(), d.key(hint_string).str() });
    }
    return out;
}

bool simple(int t) { return t == godot::Bool || t == godot::Int || t == godot::Float; }
bool container(int t) { return t == godot::Object || t == godot::Dictionary || t >= godot::Array; }
bool editable(int t)
{
    using namespace godot;
    return simple(t) || t == String || t == StringName || t == NodePath || t == Vector2 || t == Vector2i || t == Vector3 || t == Vector3i
        || t == Vector4 || t == Vector4i || t == Quaternion || t == Color;
}
// Changing a copy of these does not change the original, so they have to be put back.
bool by_value(int t) { return !(t == godot::Object || t == godot::Dictionary || t == godot::Array); }

// "stats:health", "items:#2:count". A # marks a list index or a whole number key.
std::vector<std::string> split_path(const std::string& p) { return p.empty() ? std::vector<std::string>{} : util::split(p, ':'); }
bool index_of(const std::string& k, int64_t& i)
{
    if (k.size() < 2 || k[0] != '#') return false;
    try { i = std::stoll(k.substr(1)); return true; } catch (...) { return false; }
}
std::string join(const std::string& a, const std::string& b) { return a.empty() ? b : a + ":" + b; }

// The dictionary key a path step means: a number, a String or a StringName.
Var dict_key(const Var& d, const std::string& k)
{
    int64_t i = 0;
    if (index_of(k, i)) return Var::of(i);
    Var s = Var::of(k);
    if (d.call("has", { s }).truth()) return s;
    return Var::of(k, godot::StringName);
}

Var step(const Var& v, const std::string& k)
{
    int t = v.type();
    int64_t i = 0;
    if (t == godot::Object) return v ? v.call("get", { Var::of(k, godot::StringName) }) : Var();
    if (t == godot::Dictionary) return v.key(dict_key(v, k));
    if (t >= godot::Array) return index_of(k, i) ? v.at(i) : Var();
    return v.named(k);
}

bool put(Var& v, const std::string& k, const Var& value)
{
    int t = v.type();
    int64_t i = 0;
    if (t == godot::Object) {
        if (!v) return false;
        v.call("set", { Var::of(k, godot::StringName), value });
        return true;
    }
    if (t == godot::Dictionary) return v.set_key(dict_key(v, k), value);
    if (t >= godot::Array) return index_of(k, i) && v.set_at(i, value);
    return v.set_named(k, value);
}

// Writing a key a dictionary does not have adds one, and Object.set does nothing for a
// property that does not exist. Both would look like a successful write.
bool missing(const Var& v, const std::string& k)
{
    int t = v.type();
    if (t == godot::Dictionary) return !v.call("has", { dict_key(v, k) }).truth();
    if (t != godot::Object || !v) return false;
    for (auto& p : props_from(v.call("get_property_list")))
        if (p.name == k) return false;
    return true;
}

Var walk_path(Var v, const std::vector<std::string>& path)
{
    for (auto& k : path) v = step(v, k);
    return v;
}

// Writes the value at path, then puts every changed copy back into what holds it.
void write_path(Var& v, const std::vector<std::string>& path, size_t i, const json& value)
{
    Var child = step(v, path[i]);
    if (i + 1 < path.size()) {
        if (child.nil()) throw std::runtime_error(path[i] + " is empty right now.");
        write_path(child, path, i + 1, value);
        if (!by_value(child.type())) return;
    } else {
        if (child.nil() && missing(v, path[i])) throw std::runtime_error("There is no " + path[i] + " here now, so nothing was written.");
        if (!child.nil() && !editable(child.type())) throw std::runtime_error(std::string("A ") + godot::type_name(child.type()) + " value can not be edited here.");
        child = godot::from_json(value, child);
    }
    if (!put(v, path[i], child)) throw std::runtime_error("Godot refused the value. The list or dictionary may be read-only.");
}

class GodotScriptEngine : public Engine
{
public:
    GodotScriptEngine(godot::Version v, std::unique_ptr<Engine> memory) : m_version(v), m_memory(std::move(memory)) {}

    std::string id() const override { return "godot"; }
    std::string label() const override { return "Godot " + version(); }

    bool ready() const override
    {
        if (m_ready) return true;
        // The scene tree appears some time after the window. Ask at most once a second.
        ULONGLONG now = GetTickCount64(), last = m_asked;
        if (now - last < 1000 || !m_asked.compare_exchange_strong(last, now)) return false;
        bool ok = false;
        try {
            main_thread::run([&] { ok = (bool)tree(); }, 300);
        } catch (const std::exception&) {
        }
        if (ok && !m_ready.exchange(true)) log::info("Godot", "Scene tree found through Godot's extension interface ({})", version());
        return ok;
    }

    json info() const override { return { { "version", version() }, { "access", "extension interface" } }; }
    json info() override
    {
        json out = { { "version", version() }, { "versionFrom", "the engine" } };
        if (!ready()) return out;
        try {
            return on_main([&] {
                Var ps = Var::singleton("ProjectSettings");
                std::string name = ps.call("get_setting", { Var::of(std::string("application/config/name")) }).str();
                if (!name.empty() && name != "<null>") out["product"] = name;
                Var rs = Var::singleton("RenderingServer");
                // Added in 4.4.
                try {
                    std::string d = rs.call("get_current_rendering_driver_name").str();
                    if (d == "vulkan") out["graphics"] = "vulkan";
                    else if (d == "d3d12") out["graphics"] = "dx12";
                    else if (d.rfind("opengl", 0) == 0) out["graphics"] = "opengl";
                } catch (const std::exception&) {
                }
                return out;
            });
        } catch (const std::exception&) {
            return out;
        }
    }

    // The memory reader still serves features saved with a raw offset.
    void resolve_bindings() override
    {
        if (targets::section("godot").contains("SceneTree")) m_memory->resolve_bindings();
    }
    json layout_dump() override { return { { "version", version() }, { "access", "extension interface" } }; }

    json tree(const json& a) override
    {
        std::string parent = a.value("parent", "");
        return on_main([&] {
            json nodes = json::array();
            if (parent.empty()) {
                nodes.push_back(row(root()));
                return json{ { "nodes", nodes } };
            }
            Var n = resolve(parent);
            if (is_node(n)) {
                int64_t count = n.call("get_child_count").i64();
                for (int64_t i = 0; i < count && i < 5000; i++) nodes.push_back(row(n.call("get_child", { Var::of(i) })));
            }
            return json{ { "nodes", nodes } };
        });
    }

    json inspect(const json& a) override
    {
        std::string id = a.value("id", "");
        return on_main([&] {
            if (id.rfind("gs:", 0) == 0 || id.rfind("gc:", 0) == 0) return inspect_class(id);
            Var v = resolve(id);
            auto [base, path] = parse(id);
            if (v.type() == godot::Object) return inspect_object(v, base, path);
            return inspect_value(v, base, path);
        });
    }

    json set(const json& a) override
    {
        std::string id = a.value("id", ""), name = a.value("member", "");
        json value = a.value("value", json());
        return on_main([&]() -> json {
            auto [base, path] = parse(id);
            Var v = object(base);
            auto keys = split_path(join(path, name));
            if (keys.empty()) throw std::runtime_error("pick a value");
            write_path(v, keys, 0, value);
            return { { "value", godot::to_json(walk_path(v, keys)) } };
        });
    }

    json invoke(const json& a) override
    {
        std::string id = a.value("id", ""), name = a.value("member", "");
        json args = a.value("args", json::array());
        return on_main([&]() -> json {
            Var v = resolve(id);
            if (!v) throw std::runtime_error("This object is gone. Refresh the tree.");
            return { { "result", run(v, name, args) } };
        }, 8000);
    }

    json script_chain(const json& a) override
    {
        const std::string id = a.value("id", "");
        return on_main([&]() -> json {
            json out = json::array();
            std::string native;
            if (id.rfind("gs:", 0) == 0 || id.rfind("gc:", 0) == 0) {
                const json page = class_page(id);
                out.push_back(page.value("name", ""));
                for (auto& b : page["base"]) out.push_back(b);
                native = out.back().get<std::string>();
            } else {
                Var v = resolve(id);
                if (v.type() != godot::Object) return json::array({ godot::type_name(v.type()) });
                if (!v) return nullptr;
                for (Var s = script_of(v); s; s = s.call("get_base_script")) {
                    const std::string path = s.call("get_path").str();
                    out.push_back(script_name(s, path));
                    out.push_back(path);
                }
                native = v.call("get_class").str();
                out.push_back(native);
            }
            Var db = Var::singleton("ClassDB");
            for (std::string b = native; out.size() < 100;) {
                b = db.call("get_parent_class", { Var::of(b, godot::StringName) }).str();
                if (b.empty()) break;
                out.push_back(b);
            }
            return out;
        });
    }

    // Live nodes by script class name, engine class or node name (which covers autoloads).
    json script_find(const json& a) override
    {
        const std::string name = a.value("name", "");
        const size_t limit = a.value("limit", size_t{ 1 });
        return on_main([&]() -> json {
            json objects = json::array();
            each_node([&](const Var& n) {
                Var s = script_of(n);
                if ((s && script_name(s, s.call("get_path").str()) == name) || n.call("get_class").str() == name || n.call("get_name").str() == name)
                    objects.push_back({ { "id", to_id(n) }, { "name", n.call("get_name").str() } });
                return objects.size() < limit;
            });
            if (objects.empty()) return nullptr;
            return json{ { "type", "" }, { "objects", objects } };
        });
    }

    json live_types(const json&) override
    {
        return on_main([&] {
            std::map<std::string, size_t> counts;  // by script file
            size_t nodes = 0;
            each_node([&](const Var& n) {
                if (const std::string path = script_path(n); !path.empty()) counts[path]++;
                return ++nodes < 200000;
            });
            json types = json::array();
            for (auto& [path, s] : scripts())
                if (const auto found = counts.find(path); found != counts.end())
                    types.push_back({ { "module", path }, { "name", s.name }, { "count", found->second } });
            return json{ { "types", types }, { "partial", nodes >= 200000 }, { "note", "" } };
        }, 8000);
    }

    json classes(const json& a) override
    {
        std::string f = util::lower(a.value("filter", ""));
        return on_main([&] {
            json out = json::array();
            auto add = [&](const std::string& id, const std::string& name, const std::string& from) {
                if (f.empty() || util::lower(name).find(f) != std::string::npos) out.push_back({ { "id", id }, { "name", name }, { "ns", "" }, { "assembly", from } });
            };
            for (auto& [path, s] : scripts()) add("gs:" + path, s.name, path);
            std::set<std::string> native;
            each_node([&](const Var& n) { native.insert(n.call("get_class").str()); return true; });
            for (auto& c : native) add("gc:" + c, c, "");
            return json{ { "classes", out } };
        }, 8000);
    }

    json class_info(const json& a) override
    {
        std::string id = a.value("id", "");
        return on_main([&] { return class_page(id); }, 8000);
    }

    json search(const json& a) override
    {
        std::string q = util::lower(util::trim(a.value("query", "")));
        if (q.size() < 2) throw std::runtime_error("type at least 2 letters");
        return on_main([&] {
            json members = json::array(), classes = json::array(), nodes = json::array();
            auto has = [&](const std::string& s) { return util::lower(s).find(q) != std::string::npos; };
            for (auto& [path, s] : scripts()) {
                if (has(s.name)) classes.push_back({ { "group", "class" }, { "id", "gs:" + path }, { "title", s.name }, { "subtitle", path }, { "kind", "class" } });
                for (auto& p : script_vars(s))
                    if (has(p.name) && members.size() < 150)
                        members.push_back({ { "group", "member" }, { "id", "gs:" + path }, { "member", p.name }, { "title", s.name + "." + p.name },
                                            { "subtitle", godot::type_name(p.type) }, { "kind", "field" } });
                for (auto& m : methods(s.script.call("get_script_method_list")))
                    if (has(m["name"]) && members.size() < 150)
                        members.push_back({ { "group", "member" }, { "id", "gs:" + path }, { "member", m["name"] }, { "title", s.name + "." + m["name"].get<std::string>() },
                                            { "subtitle", "method" }, { "kind", "method" } });
            }
            each_node([&](const Var& n) {
                std::string name = n.call("get_name").str();
                if (has(name)) nodes.push_back({ { "group", "object" }, { "id", to_id(n) }, { "title", name }, { "subtitle", path_of(n) }, { "kind", n.call("get_class").str() } });
                return nodes.size() < 100;
            });
            std::stable_sort(members.begin(), members.end(), [](const json& x, const json& y) { return x["kind"] == "field" && y["kind"] != "field"; });
            json r = members;
            for (auto& c : classes) r.push_back(c);
            for (auto& n : nodes) r.push_back(n);
            return json{ { "results", r }, { "note", "Searched script variables and methods, script names, and the nodes in the scene." } };
        }, 8000);
    }

    // Getters report a state and on_ methods answer signals. Calling them does nothing useful.
    static bool callable(const std::string& name)
    {
        if (name.empty() || name[0] == '_' || name[0] == '@') return false;
        for (auto* prefix : { "get_", "is_", "has_", "can_", "on_" })
            if (name.rfind(prefix, 0) == 0) return false;
        return true;
    }

    json discover(const json&) override
    {
        return on_main([&] {
            std::vector<self::Candidate> list;
            auto all = scripts();
            int budget = 4096;
            for (auto& [path, s] : all) {
                const std::string cid = "gs:" + path;
                if (!s.first) {  // loaded, but no node uses it right now
                    const json idle = { { "usable", false }, { "reason", self::reason::no_object }, { "params", json::array() }, { "target", "" } };
                    for (auto& p : script_vars(s))
                        if (simple(p.type)) list.push_back({ s.name, cid, { { "name", clean(p.name) }, { "type", godot::type_name(p.type) } }, false, idle });
                    for (auto& m : methods(s.script.call("get_script_method_list")))
                        if (callable(m["name"])) list.push_back({ s.name, cid, m, true, idle });
                    continue;
                }
                const json ref = node_ref(s.first);
                const std::string target = s.first.call("get_name").str();
                std::function<void(const Var&, const std::string&, const std::string&, bool, int)> look = [&](const Var& v, const std::string& at, const std::string& name, bool read_only, int depth) {
                    if (--budget <= 0 || at.empty()) return;
                    int t = v.type();
                    if (simple(t)) {
                        json r = ref;
                        r["property"] = at;
                        r["type"] = godot::type_name(t);
                        std::string label = s.name + "." + at;
                        list.push_back({ s.name, cid, { { "name", name }, { "type", godot::type_name(t) } }, false,
                                         { { "label", label }, { "member", at }, { "ref", r }, { "value", godot::to_json(v) }, { "live", true },
                                           { "usable", !read_only }, { "reason", read_only ? self::reason::read_only : "" },
                                           { "params", json::array() }, { "target", target } } });
                    } else if (depth > 0 && container(t) && !(t == godot::Object && (!v || is_node(v)))) {
                        for (auto& [k, child] : children(v, 64, true)) look(child, join(at, k), k[0] == '#' ? name : k, read_only, depth - 1);
                    }
                };
                for (auto& p : script_vars(s)) look(step(s.first, p.name), clean(p.name), p.name, (p.usage & kReadOnly) != 0, 3);
                for (auto& m : methods(s.script.call("get_script_method_list"))) {
                    std::string name = m["name"];
                    if (!callable(name)) continue;
                    json params = json::array();
                    std::string why;
                    for (auto& entry : m["params"]) {  // "int64 amount"
                        const std::string text = entry, type = text.substr(0, text.find(' '));
                        const char* kind = type == "bool" ? "bool" : type == "int64" || type == "double" ? "number"
                            : type == "String" || type == "StringName" ? "string" : nullptr;
                        if (why.empty() && (!kind || params.size() >= 6)) why = self::reason::needs(type);
                        params.push_back({ { "name", text.substr(type.size() + 1) }, { "type", type }, { "kind", kind ? kind : "" } });
                    }
                    json r = ref;
                    r["method"] = name;
                    r["params"] = params.size();
                    const bool flag = params.size() == 1 && params[0]["kind"] == "bool";
                    list.push_back({ s.name, cid, m, true, { { "ref", r }, { "live", true }, { "argType", flag ? "bool" : "" },
                                     { "usable", why.empty() }, { "reason", why }, { "params", why.empty() ? params : json::array() }, { "target", target } },
                                     params.empty() ? 0 : -5 });
                }
            }
            // Keep more than are shown, so rows that are not usable still reach the list below.
            json r = self::discover_rank(list, (int)all.size(), 50);
            r["note"] = std::string("Found by name in the scripts of the running scene. Values are read from the live game.")
                + (budget <= 0 ? " Some scripts were not checked, so this list may be incomplete." : "");
            r["partial"] = false;  // these are not matches by name only
            return r;
        }, 8000);
    }

    json locate(const json& a) override
    {
        std::string id = a.value("id", "");
        if (id.rfind("gs:", 0) != 0) return nullptr;
        return on_main([&]() -> json {
            auto all = scripts();
            auto it = all.find(id.substr(3));
            if (it == all.end()) return nullptr;
            if (it->second.first) return { { "id", to_id(it->second.first) }, { "name", it->second.first.call("get_name").str() }, { "live", true } };
            return { { "id", id }, { "name", it->second.name }, { "live", false },
                     { "note", "No node in the scene uses " + it->second.name + " right now, so this shows the script. Load into the game and search again." } };
        });
    }

    // {"node":"/root/Main/Player","script":"res://player.gd","property":"stats:health","type":"int64"} or "method" with "params"
    json read_ref(const json& ref) override
    {
        if (ref.contains("offset")) return m_memory->read_ref(ref);
        if (!ready()) return nullptr;
        return on_main([&] { return read_now(ref); });
    }

    json read_refs(const json& refs) override
    {
        if (!ready()) return Engine::read_refs(refs);
        return on_main([&] {
            json out = json::array();
            for (auto& r : refs) out.push_back(r.contains("offset") ? m_memory->read_ref(r) : read_now(r));
            return out;
        });
    }

    bool write_ref(const json& ref, const json& v) override
    {
        if (ref.contains("offset")) return m_memory->write_ref(ref, v);
        if (!ready()) return false;
        return on_main([&]() -> json {
            Var n = find(ref);
            auto keys = split_path(ref.value("property", ""));
            if (!n || keys.empty()) return false;
            write_path(n, keys, 0, v);
            return true;
        }).get<bool>();
    }

    json call_ref(const json& ref, const json& args) override
    {
        if (!ready()) throw std::runtime_error("The game has not created its scene yet, so try again in a moment.");
        return on_main([&]() -> json {
            Var n = find(ref);
            if (!n) throw std::runtime_error(ref.value("node", "The node") + " is not in the scene right now.");
            json list = args.is_array() ? args : json::array();
            // Saved without arguments but the method takes one bool: a toggle passes it.
            if (list.empty() && jnum(ref, "params", 0) == 1) list.push_back(true);
            return run(n, ref.value("method", ""), list);
        }, 8000);
    }

    // ---- the world layer ------------------------------------------------------

    bool world_camera(world::Camera& c) override
    {
        if (!ready()) return false;
        return world_try(json(false), [&]() -> json { return read_camera(c); }).get<bool>();
    }

    json world_things(const json& groups) override
    {
        if (!ready()) return nullptr;
        return world_try(json(), [&]() -> json {
            const auto started = std::chrono::steady_clock::now();
            const auto spent = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(); };
            const auto want = groups.dump();
            if (want != m_world_want) {
                m_world_want = want;
                m_things.clear();
                start_list();
            } else if (m_walk.empty() && GetTickCount64() - m_world_listed >= 500) start_list();
            if (!m_walk.empty()) {
                continue_list(groups, spent);
                m_refreshing += spent();
                // The first list shows as it fills; later ones replace the old one when complete.
                if (m_things.empty() || m_walk.empty()) m_things = m_next;
                if (m_walk.empty()) {
                    m_world_listed = GetTickCount64();
                    m_refresh_ms = m_refreshing;
                }
            }
            world::Camera cam;
            const bool seen = read_camera(cam);
            std::vector<std::pair<double, json>> nearest;
            for (auto& t : m_things) {
                Var n = Var::instance(t.id);
                double pos[3];
                if (!n || !position(n, pos)) continue;
                double d = 0;
                if (seen && !cam.ortho) {
                    for (int i = 0; i < 3; i++) d += (pos[i] - cam.pos[i]) * (pos[i] - cam.pos[i]);
                    if (t.range > 0 && d > t.range * t.range) continue;
                }
                json o{ { "key", t.id }, { "group", t.group }, { "pos", { pos[0], pos[1], pos[2] } }, { "height", 0 }, { "name", t.name } };
                double v = 0;
                if (number_of(n, t.health, v)) o["health"] = v;
                if (number_of(n, t.health_max, v)) o["health_max"] = v;
                nearest.emplace_back(d, std::move(o));
            }
            if (nearest.size() > 200)
                std::partial_sort(nearest.begin(), nearest.begin() + 200, nearest.end(), [](auto& a, auto& b) { return a.first < b.first; });
            json things = json::array();
            for (size_t i = 0; i < nearest.size() && i < 200; i++) things.push_back(std::move(nearest[i].second));
            return { { "things", std::move(things) }, { "cost", { { "read", spent() }, { "refresh", m_refresh_ms } } } };
        });
    }

    json world_player() override
    {
        if (!ready()) return nullptr;
        return world_try(json(), [&]() -> json {
            const bool flat = !root().call("get_camera_3d");
            json r{ { "map", "" }, { "flat", flat }, { "units_per_meter", flat ? 100.0 : 1.0 }, { "up", { 0, flat ? -1 : 1, 0 } } };
            if (Var scene = tree().call("get_current_scene")) r["map"] = scene.call("get_scene_file_path").str();
            double pos[3];
            if (Var p = player(); p && position(p, pos)) r["pos"] = { pos[0], pos[1], pos[2] };
            return r;
        });
    }

    bool world_move(const double pos[3], std::string& why) override
    {
        const bool ok = ready() && world_try(json(false), [&]() -> json {
            Var p = player();
            if (!p) return false;
            const bool flat = p.call("is_class", { Var::of(std::string("Node2D")) }).truth();
            p.call("set_global_position", { vector(pos, flat ? godot::Vector2 : godot::Vector3) });
            return true;
        }).get<bool>();
        if (!ok) why = "Seer cannot find the player right now.";
        return ok;
    }

    bool world_look(const double point[3], double smooth, const json&, std::string& why) override
    {
        const bool ok = ready() && world_try(json(false), [&]() -> json {
            Var cam = root().call("get_camera_3d");
            if (!cam) return false;
            const Var at = cam.call("get_global_position"), rot = cam.call("get_global_rotation");
            const double x = point[0] - at.named("x").num(), y = point[1] - at.named("y").num(), z = point[2] - at.named("z").num();
            constexpr double turn = 2 * 3.14159265358979323846;
            const double pitch = rot.named("x").num(), yaw = rot.named("y").num();
            double by = std::atan2(-x, -z) - yaw;
            by -= turn * std::floor((by + turn / 2) / turn);
            const double to[3]{ pitch + (std::atan2(y, std::sqrt(x * x + z * z)) - pitch) / smooth, yaw + by / smooth, rot.named("z").num() };
            cam.call("set_global_rotation", { vector(to, godot::Vector3) });
            return true;
        }).get<bool>();
        if (!ok) why = "Aiming needs a 3D camera.";
        return ok;
    }

    int world_others() override
    {
        if (!ready()) return -1;
        return world_try(json(-1), [&]() -> json {
            Var t = tree();
            Var api = t ? t.call("get_multiplayer") : Var();
            if (!api) return -1;
            Var peer = api.call("get_multiplayer_peer");
            if (!peer || peer.call("is_class", { Var::of(std::string("OfflineMultiplayerPeer")) }).truth()) return 0;
            return api.call("get_peers").call("size").i64();
        }).get<int>();
    }

    json class_bases(const json& ref) override
    {
        if (!ready()) return json::array();
        const std::string path = ref.value("script", "");
        return world_try(json::array(), [&]() -> json {
            json out = json::array();
            const auto all = scripts();
            auto it = all.find(path);
            if (it == all.end()) return out;
            for (Var s = it->second.script.call("get_base_script"); s && out.size() < 32; s = s.call("get_base_script"))
                out.push_back(script_name(s, s.call("get_path").str()));
            out.push_back(it->second.script.call("get_instance_base_type").str());
            return out;
        });
    }

    json rows(const json& args) override
    {
        if (!ready()) return nullptr;
        const json source = args.value("source", json::object());
        const json ref = source.value("ref", json::object());
        const std::string kind = source.value("kind", "");
        return world_try(json(), [&]() -> json {
            json out = json::array();
            std::string note;
            if (kind == "enum") {
                const auto all = scripts();
                auto it = all.find(ref.value("script", ""));
                Var values = it == all.end() ? Var() : it->second.script.call("get_script_constant_map").key(Var::of(ref.value("property", "")));
                if (values.type() == godot::Dictionary) {
                    const Var keys = values.call("keys");
                    for (int64_t i = 0, n = keys.call("size").i64(); i < n && i < 5000; i++)
                        out.push_back({ { "name", keys.at(i).str() }, { "value", values.key(keys.at(i)).i64() } });
                } else note = "That list of choices is not in the scene right now.";
            } else if (kind == "objects") {
                const std::string script = ref.value("script", "");
                Var self = source.value("skip_player", false) ? player() : Var();
                const uint64_t skip = self ? (uint64_t)self.call("get_instance_id").i64() : 0;
                each_node([&](const Var& n) {
                    const auto id = (uint64_t)n.call("get_instance_id").i64();
                    if (id != skip && !script.empty() && script_path(n) == script) out.push_back({ { "name", n.call("get_name").str() }, { "value", { { "object", id } } } });
                    return out.size() < 5000;
                });
            } else if (kind == "game") {
                Var owner = find(ref);
                Var list = owner ? walk_path(owner, split_path(ref.value("property", ""))) : Var();
                if (list.type() == godot::Dictionary) {
                    const Var keys = list.call("keys");
                    for (int64_t i = 0, n = keys.call("size").i64(); i < n && i < 5000; i++) add_row(out, list.key(keys.at(i)), keys.at(i), source);
                } else if (list.type() >= godot::Array) {
                    for (int64_t i = 0, n = list.call("size").i64(); i < n && i < 5000; i++) add_row(out, list.at(i), Var(), source);
                } else note = "The list is not there right now. Some lists fill only after a save is loaded.";
            }
            return { { "rows", std::move(out) }, { "note", note } };
        });
    }

    json picture(const json& args) override
    {
        const json source = args.value("source", json::object());
        const json value = args.value("value", json());
        const std::string key = source.dump() + value.dump();
        if (source.value("icon", "").empty()) return { { "note", "No picture." } };
        if (!m_world_icons.count(key)) rows({ { "source", source } });
        const json none{ { "note", "This picture cannot be read." } };
        return !ready() ? none : world_try(none, [&]() -> json {
            auto it = m_world_icons.find(key);
            Var texture = it == m_world_icons.end() ? Var() : Var::instance(it->second);
            if (!texture || !texture.call("is_class", { Var::of(std::string("Texture2D")) }).truth()) return none;
            Var image = texture.call("get_image");
            if (!image) return none;
            if (image.call("is_compressed").truth()) image.call("decompress");
            const double w = image.call("get_width").num(), h = image.call("get_height").num();
            if (w <= 0 || h <= 0) return none;
            const double k = std::min(1.0, 128 / std::max(w, h));
            image.call("resize", { Var::of(std::max<int64_t>(1, int64_t(w * k))), Var::of(std::max<int64_t>(1, int64_t(h * k))) });
            const Var png = image.call("save_png_to_buffer");
            Var marshalls = Var::singleton("Marshalls");
            if (!marshalls || png.nil()) return none;
            return { { "png", marshalls.call("raw_to_base64", { png }).str() } };
        });
    }

private:
    struct WorldThing
    {
        uint64_t id = 0;
        int group = 0;
        double range = 0;
        std::string name;
        std::vector<std::string> health, health_max;
    };
    // Main thread only.
    std::vector<WorldThing> m_things, m_next;
    std::vector<uint64_t> m_walk;  // nodes still to visit
    uint64_t m_skip = 0;
    double m_refresh_ms = 0, m_refreshing = 0;
    std::string m_world_want;
    uint64_t m_world_listed = 0, m_player_searched = 0, m_player = 0;
    std::unordered_map<std::string, uint64_t> m_world_icons;  // source + value -> Texture2D

    // One busy or loading game drops this answer only.
    template <class F> static json world_try(const json& fallback, F&& f)
    {
        try {
            return on_main(f, 500);
        } catch (const std::exception&) {
            return fallback;
        }
    }

    static Var vector(const double v[3], int type)
    {
        Var out = Var::blank(type);
        out.set_named("x", Var::of(v[0]));
        out.set_named("y", Var::of(v[1]));
        if (type == godot::Vector3) out.set_named("z", Var::of(v[2]));
        return out;
    }

    static bool position(const Var& n, double out[3])
    {
        const Var p = n.call("get_global_position");
        if (p.type() != godot::Vector2 && p.type() != godot::Vector3) return false;
        out[0] = p.named("x").num();
        out[1] = p.named("y").num();
        out[2] = p.type() == godot::Vector3 ? p.named("z").num() : 0;
        return true;
    }

    static bool read_camera(world::Camera& c)
    {
        Var view = root();
        const Var size = view.call("get_visible_rect").named("size");
        const double w = size.named("x").num(), h = size.named("y").num();
        if (!(w > 0 && h > 0)) return false;
        auto put = [](double out[3], const Var& v, double sign = 1) {
            const double x = v.named("x").num(), y = v.named("y").num(), z = v.named("z").num(), n = std::sqrt(x * x + y * y + z * z) * sign;
            if (n == 0) return false;
            out[0] = x / n, out[1] = y / n, out[2] = z / n;
            return true;
        };
        if (Var cam = view.call("get_camera_3d")) {
            const Var at = cam.call("get_global_transform"), basis = at.named("basis"), origin = at.named("origin");
            if (!put(c.right, basis.named("x")) || !put(c.up, basis.named("y")) || !put(c.forward, basis.named("z"), -1)) return false;
            c.pos[0] = origin.named("x").num(), c.pos[1] = origin.named("y").num(), c.pos[2] = origin.named("z").num();
            const bool keep_width = cam.call("get_keep_aspect_mode").i64() == 0;
            c.ortho = cam.call("get_projection").i64() == 1;
            c.fov_y = cam.call("get_fov").num();
            constexpr double rad = 3.14159265358979323846 / 180;
            if (keep_width) c.fov_y = 2 * std::atan(std::tan(c.fov_y * rad / 2) * h / w) / rad;
            c.ortho_height = c.ortho ? cam.call("get_size").num() * (keep_width ? h / w : 1) : 0;
            return c.ok = true;
        }
        // 2D: the canvas transform maps the world to the screen.
        const Var t = view.call("get_canvas_transform");
        const Var x = t.named("x"), y = t.named("y"), o = t.named("origin");
        const double ax = x.named("x").num(), ay = x.named("y").num(), bx = y.named("x").num(), by = y.named("y").num();
        const double det = ax * by - bx * ay, scale = std::sqrt(bx * bx + by * by), across = std::sqrt(ax * ax + ay * ay);
        if (det == 0 || scale == 0 || across == 0) return false;
        const double dx = w / 2 - o.named("x").num(), dy = h / 2 - o.named("y").num();
        c.pos[0] = (by * dx - bx * dy) / det, c.pos[1] = (ax * dy - ay * dx) / det, c.pos[2] = -1;
        // The screen's right and up, written in world directions.
        const double length = std::sqrt(by * by + ay * ay), rise = std::sqrt(bx * bx + ax * ax), sign = det > 0 ? 1 : -1;
        c.right[0] = sign * by / length, c.right[1] = -sign * ay / length, c.right[2] = 0;
        c.up[0] = sign * bx / rise, c.up[1] = -sign * ax / rise, c.up[2] = 0;
        c.forward[0] = c.forward[1] = 0, c.forward[2] = 1;
        c.ortho = true;
        c.ortho_height = h / scale;
        return c.ok = true;
    }

    // The node in a "player" group, or the first whose script is named like a player.
    Var player()
    {
        if (m_player)
            if (Var p = Var::instance(m_player)) return p;
        m_player = 0;
        // The search walks the whole scene, so a game without a findable player is not searched often.
        if (m_player_searched && GetTickCount64() - m_player_searched < 10000) return Var();
        m_player_searched = GetTickCount64();
        Var t = tree();
        if (!t) return Var();
        for (const char* group : { "player", "Player", "players" })
            if (Var p = t.call("get_first_node_in_group", { Var::of(std::string(group), godot::StringName) }); p && placed(p)) {
                m_player = (uint64_t)p.call("get_instance_id").i64();
                return p;
            }
        Var hit;
        each_node([&](const Var& n) {
            const auto path = util::lower(script_path(n));
            const auto file = path.substr(path.find_last_of('/') + 1);
            if ((file.rfind("player.", 0) != 0 && file.rfind("player_controller.", 0) != 0 && file.rfind("playercontroller.", 0) != 0) || !placed(n)) return true;
            hit = n;
            return false;
        });
        if (hit) m_player = (uint64_t)hit.call("get_instance_id").i64();
        return hit;
    }

    static bool placed(const Var& n)
    {
        return n.call("is_class", { Var::of(std::string("Node3D")) }).truth() || n.call("is_class", { Var::of(std::string("Node2D")) }).truth();
    }

    void start_list()
    {
        m_next.clear();
        m_walk.clear();
        m_refreshing = 0;
        Var self = player();
        m_skip = self ? (uint64_t)self.call("get_instance_id").i64() : 0;
        if (Var t = tree()) m_walk.push_back((uint64_t)t.call("get_root").call("get_instance_id").i64());
    }

    // Walks the scene for at most 2 ms; the next read goes on from there.
    template <class Spent> void continue_list(const json& groups, const Spent& spent)
    {
        if (!groups.is_array()) m_walk.clear();
        while (!m_walk.empty() && spent() < 2) {
            Var n = Var::instance(m_walk.back());
            m_walk.pop_back();
            if (!n) continue;
            for (int64_t i = n.call("get_child_count").i64(); i-- > 0;)
                m_walk.push_back((uint64_t)n.call("get_child", { Var::of(i) }).call("get_instance_id").i64());
            const auto path = script_path(n);
            if (path.empty() || m_next.size() >= 1000) continue;
            for (size_t g = 0; g < groups.size() && g < 8; g++) {
                const json& group = groups[g];
                if (group.value("ref", json::object()).value("script", "") != path) continue;
                if (!placed(n) || !n.call("is_visible_in_tree").truth()) break;
                WorldThing t;
                t.id = (uint64_t)n.call("get_instance_id").i64();
                if (t.id == m_skip) break;
                t.group = (int)g;
                t.name = n.call("get_name").str();
                t.range = group.contains("range") && group["range"].is_number() ? group["range"].get<double>() : 0;
                for (auto [key, into] : { std::pair{ "health", &t.health }, std::pair{ "health_max", &t.health_max } })
                    if (group.contains(key) && group[key].is_object()) *into = split_path(group[key].value("property", ""));
                m_next.push_back(std::move(t));
                break;
            }
        }
    }

    static bool number_of(const Var& n, const std::vector<std::string>& path, double& out)
    {
        if (path.empty()) return false;
        const Var v = walk_path(n, path);
        if (v.type() != godot::Int && v.type() != godot::Float) return false;
        out = v.num();
        return std::isfinite(out);
    }

    void add_row(json& rows, const Var& element, const Var& key, const json& source)
    {
        auto member = [&](const char* which) {
            std::string path = source.value(which, "");
            std::replace(path.begin(), path.end(), '.', ':');
            return path.empty() ? Var() : walk_path(element, split_path(path));
        };
        auto simple = [](const Var& v) -> json {
            switch (v.type()) {
            case godot::Int: return v.i64();
            case godot::Float: return v.num();
            case godot::String:
            case godot::StringName: return v.str();
            case godot::Object: return v ? json{ { "object", (uint64_t)v.call("get_instance_id").i64() } } : json();
            default: return json();
            }
        };
        json value = source.value("value", "").empty() ? simple(key.nil() ? element : key) : simple(member("value"));
        if (value.is_null()) return;
        const Var label = member("name");
        std::string name = !label.nil() ? label.str() : !key.nil() ? key.str() : element.str();
        json row{ { "name", name }, { "value", value } };
        if (Var icon = member("icon"); icon.type() == godot::Object && icon) {
            if (m_world_icons.size() > 10000) m_world_icons.clear();
            m_world_icons[source.dump() + value.dump()] = (uint64_t)icon.call("get_instance_id").i64();
            row["icon"] = true;
        }
        rows.push_back(std::move(row));
    }

public:
    // The text is put together in gdscript_code.cpp; only collecting it needs the game.
    json code(const json& a) override
    {
        auto [args, files] = scripts_for(a);
        std::lock_guard lock(m_code_mutex);
        return m_code.code(args, files);
    }

    json trace_targets(const json&) override
    {
        throw std::runtime_error("Seer cannot watch calls in GDScript. It runs inside Godot, with no code of its own to watch.");
    }

    json used_by(const json& a) override
    {
        auto [args, files] = scripts_for(a);
        std::lock_guard lock(m_code_mutex);
        return m_code.used_by(args, files);
    }

    static std::pair<json, std::vector<GdFile>> scripts_for(json a)
    {
        return on_main([&] {
            const std::string id = a.value("id", "");
            if (id.rfind("gd:", 0) == 0)
                if (const std::string sp = script_path(Var::instance(std::strtoull(id.c_str() + 3, nullptr, 10))); !sp.empty())
                    a["id"] = "gs:" + sp;
            std::vector<GdFile> files;
            for (auto& [path, s] : scripts()) {
                GdFile f{ path, s.name, s.script.call("get_source_code").str() };
                for (auto& m : methods(s.script.call("get_script_method_list"))) f.functions.push_back(m["name"]);
                for (auto& p : script_vars(s)) f.variables.push_back(p.name);
                files.push_back(std::move(f));
            }
            return std::pair{ a, std::move(files) };
        }, 8000);
    }

    static bool unzstd(std::span<const uint8_t> packed, size_t size, std::vector<uint8_t>& out)
    {
        return on_main([&] {
            Var in = Var::blank(godot::PackedByteArray);
            in.call("resize", { Var::of((int64_t)((packed.size() + 7) / 8 * 8)) });
            for (size_t i = 0; i < packed.size(); i += 8) {
                int64_t v = 0;
                std::memcpy(&v, packed.data() + i, (std::min)(packed.size() - i, (size_t)8));
                in.call("encode_s64", { Var::of((int64_t)i), Var::of(v) });
            }
            in.call("resize", { Var::of((int64_t)packed.size()) });
            const Var plain = in.call("decompress", { Var::of((int64_t)size), Var::of((int64_t)2) });  // 2: zstd
            if (plain.call("size").i64() != (int64_t)size) return false;
            out.resize(size);
            size_t i = 0;
            for (; i + 8 <= size; i += 8) {
                const int64_t v = plain.call("decode_s64", { Var::of((int64_t)i) }).i64();
                std::memcpy(out.data() + i, &v, 8);
            }
            for (; i < size; i++) out[i] = (uint8_t)plain.call("decode_u8", { Var::of((int64_t)i) }).i64();
            return true;
        }, 8000);
    }

    static std::filesystem::path pack_file()
    {
        auto pck = paths::exe_path().replace_extension(L".pck");
        std::error_code ec;
        return std::filesystem::exists(pck, ec) ? pck : paths::exe_path();  // else it is inside the exe
    }

    std::string class_id(const json& type) override
    {
        const std::string module = type.value("module", ""), full = type.value("full", "");
        return on_main([&] {
            for (auto& [path, s] : scripts())
                if (module.empty() ? s.name == full : path == module) return json("gs:" + path);
            return json("");
        }, 8000);
    }

    // The game's own scripts as types. The engine's classes stay in classes.txt.
    bool types(const types::Sink& sink) override
    {
        std::vector<types::Type> found;
        on_main([&] {
            for (auto& [path, s] : scripts()) {
                try {
                    script_types(path, s, found);
                } catch (const std::exception& e) {
                    types::Type t;
                    t.module = path;
                    t.name = s.name;
                    t.notes.push_back(std::string("could not read this script: ") + e.what());
                    found.push_back(std::move(t));
                }
            }
            return json();
        }, 20000);
        for (auto& t : found) sink(t);
        return true;
    }
    json dump(const std::filesystem::path& dir) override
    {
        const auto out = dir / L"godot";
        json files = json::array();
        auto save = [&](const wchar_t* name, const char* shown, const std::string& text) {
            if (files::write_atomic(out / name, text)) files.push_back(std::string("godot/") + shown);
        };
        std::error_code ec;
        std::filesystem::create_directories(out, ec);
        std::string text;
        on_main([&] {
            for (auto& [path, s] : scripts()) text += script_text(path, s);
            return json();
        }, 20000);
        save(L"scripts.gd", "scripts.gd", "# Variables, constants and methods of the game's loaded scripts. Seer reads them from the running game.\n\n" + text);

        text.clear();
        on_main([&] {
            std::vector<std::pair<Var, int>> stack{ { root(), 0 } };
            while (!stack.empty() && text.size() < 32u << 20) {
                auto [n, depth] = stack.back();
                stack.pop_back();
                std::string sp = script_path(n);
                text += std::string(depth * 2, ' ') + n.call("get_name").str() + " (" + n.call("get_class").str() + (sp.empty() ? "" : ", " + sp) + ")\n";
                for (int64_t i = n.call("get_child_count").i64(); i-- > 0;) stack.push_back({ n.call("get_child", { Var::of(i) }), depth + 1 });
            }
            return json();
        }, 20000);
        save(L"scene_tree.txt", "scene_tree.txt", text);

        // About a thousand classes. In small groups, so the game does not stand still.
        std::vector<std::string> names;
        on_main([&] {
            Var list = Var::singleton("ClassDB").call("get_class_list");
            int64_t n = list.call("size").i64();
            for (int64_t i = 0; i < n; i++) names.push_back(list.at(i).str());
            return json();
        });
        std::sort(names.begin(), names.end());
        text.clear();
        for (size_t i = 0; i < names.size(); i += 20) {
            on_main([&] {
                Var db = Var::singleton("ClassDB");
                for (size_t k = i; k < std::min(names.size(), i + 20); k++) text += class_text(db, names[k]);
                return json();
            }, 8000);
        }
        save(L"classes.txt", "classes.txt", text);
        return { { "files", files }, { "notes", { "godot/scripts.gd lists the game's own scripts, scene_tree.txt the nodes in the scene, and classes.txt every class the engine knows." } } };
    }

private:
    struct Script { Var script, first; std::string name; };

    godot::Version m_version;
    std::unique_ptr<Engine> m_memory;
    std::mutex m_code_mutex;
    GdScripts m_code{ pack_file(), unzstd };
    mutable std::atomic<bool> m_ready{ false };
    mutable std::atomic<ULONGLONG> m_asked{ 0 };
    std::unordered_map<std::string, ULONGLONG> m_missing;  // main thread only: scripts recently found to have no node

    std::string version() const { return std::to_string(m_version.major) + "." + std::to_string(m_version.minor) + (m_version.patch ? "." + std::to_string(m_version.patch) : ""); }

    template <class F> static auto on_main(F&& f, int timeout_ms = 4000)
    {
        if (main_thread::here()) return f();
        decltype(f()) out;
        if (!main_thread::run([&] { out = f(); }, timeout_ms))
            throw std::runtime_error("The game's main thread did not answer in time. It may be loading or paused, so try again in a moment.");
        return out;
    }

    static Var tree()
    {
        Var engine = Var::singleton("Engine");
        if (!engine) return Var();
        Var t = engine.call("get_main_loop");
        return t && t.call("is_class", { Var::of(std::string("SceneTree")) }).truth() ? t : Var();
    }
    static Var root()
    {
        Var t = tree();
        if (!t) throw std::runtime_error("The game has not created its scene yet, so try again in a moment.");
        return t.call("get_root");
    }

    static bool is_node(const Var& v) { return v && v.call("is_class", { Var::of(std::string("Node")) }).truth(); }
    static std::string to_id(const Var& v) { return "gd:" + std::to_string((uint64_t)v.call("get_instance_id").i64()); }
    static std::string path_of(const Var& n) { return n.call("is_inside_tree").truth() ? n.call("get_path").str() : ""; }

    static Var script_of(const Var& v) { return v ? v.call("get_script") : Var(); }
    static std::string script_path(const Var& v)
    {
        Var s = script_of(v);
        return s ? s.call("get_path").str() : "";
    }
    static std::string script_name(const Var& s, const std::string& path)
    {
        // class_name, readable since 4.3.
        if (s.call("has_method", { Var::of(std::string("get_global_name"), godot::StringName) }).truth()) {
            std::string n = s.call("get_global_name").str();
            if (!n.empty()) return n;
        }
        std::string n = path.substr(path.find_last_of('/') + 1);
        return n.substr(0, n.rfind('.') == std::string::npos ? n.size() : n.rfind('.'));
    }

    // Visits the scene breadth first until f returns false.
    template <class F> static void each_node(F&& f)
    {
        std::vector<Var> level{ root() };
        size_t seen = 0;
        while (!level.empty()) {
            std::vector<Var> next;
            for (auto& n : level) {
                if (!n) continue;
                if (++seen > 20000 || !f(n)) return;
                int64_t c = n.call("get_child_count").i64();
                for (int64_t i = 0; i < c; i++) next.push_back(n.call("get_child", { Var::of(i) }));
            }
            level = std::move(next);
        }
    }

    // Scripts in use in the scene, plus named ones the game has loaded, by path.
    static std::map<std::string, Script> scripts()
    {
        std::map<std::string, Script> out;
        each_node([&](const Var& n) {
            Var s = script_of(n);
            if (!s) return true;
            std::string p = s.call("get_path").str();
            if (!out.count(p)) out.emplace(p, Script{ s, n, script_name(s, p) });
            return true;
        });
        Var list = Var::singleton("ProjectSettings").call("get_global_class_list"), loader = Var::singleton("ResourceLoader");
        int64_t n = list.call("size").i64();
        for (int64_t i = 0; i < n; i++) {
            Var path = list.at(i).key(Var::of(std::string("path")));
            std::string p = path.str();
            // Loading a script can run its code, so only take what the game has already loaded.
            if (out.count(p) || !loader.call("has_cached", { path }).truth()) continue;
            if (Var s = loader.call("load", { path })) out.emplace(p, Script{ s, Var(), script_name(s, p) });
        }
        return out;
    }

    static std::string clean(const std::string& key) { return key.empty() || key[0] == '#' || key.find(':') != std::string::npos ? "" : key; }

    // Script variables. Untyped ones take the type of what they hold now.
    static std::vector<Prop> script_vars(const Script& s)
    {
        std::vector<Prop> out;
        for (auto& p : props_from(s.script.call("get_script_property_list"))) {
            if (!(p.usage & kScriptVar)) continue;
            if (p.type == godot::Nil && s.first) p.type = step(s.first, p.name).type();
            out.push_back(p);
        }
        return out;
    }

    // What is inside an object, dictionary or list: path step and value. Steps that can not be written as a path come back empty.
    static std::vector<std::pair<std::string, Var>> children(const Var& v, int64_t limit, bool scripts_only = false)
    {
        std::vector<std::pair<std::string, Var>> out;
        if (v.type() == godot::Object) {
            for (auto& p : props_from(v.call("get_property_list")))
                if (!(p.usage & kGroups) && (!scripts_only || p.usage & kScriptVar) && !clean(p.name).empty() && (int64_t)out.size() < limit) out.push_back({ p.name, step(v, p.name) });
        } else if (v.type() == godot::Dictionary) {
            Var keys = v.call("keys");
            int64_t n = std::min(keys.call("size").i64(), limit);
            for (int64_t i = 0; i < n; i++) {
                Var k = keys.at(i);
                bool text = k.type() == godot::String || k.type() == godot::StringName;
                std::string step_name = k.type() == godot::Int ? "#" + std::to_string(k.i64()) : text ? clean(k.str()) : "";
                if (scripts_only && step_name.empty()) continue;
                out.push_back({ step_name.empty() ? k.str() : step_name, v.key(k) });
                if (step_name.empty()) out.back().first = "?" + k.str();
            }
        } else if (v.type() >= godot::Array) {
            int64_t n = std::min(v.call("size").i64(), limit);
            for (int64_t i = 0; i < n; i++) out.push_back({ "#" + std::to_string(i), v.at(i) });
        }
        return out;
    }

    // Ids: "gd:<instance id>", with "|<path>" for something inside it. "gs:<script path>" and "gc:<engine class>" are classes.
    static std::pair<uint64_t, std::string> parse(const std::string& id)
    {
        if (id.rfind("gd:", 0) != 0) throw std::runtime_error("pick a node");
        size_t bar = id.find('|');
        uint64_t n = 0;
        try { n = std::stoull(id.substr(3, bar == std::string::npos ? bar : bar - 3)); } catch (...) { throw std::runtime_error("pick a node"); }
        return { n, bar == std::string::npos ? "" : id.substr(bar + 1) };
    }
    static Var object(uint64_t id)
    {
        Var v = Var::instance(id);
        if (!v) throw std::runtime_error("This object is gone. Refresh the tree.");
        return v;
    }
    static Var resolve(const std::string& id)
    {
        auto [base, path] = parse(id);
        return walk_path(object(base), split_path(path));
    }

    static json row(const Var& n)
    {
        std::string script = script_path(n);
        return node(to_id(n), n.call("get_name").str(), n.call("get_class").str(), (int)n.call("get_child_count").i64(), script);
    }

    static json node_ref(const Var& n)
    {
        json r = { { "engine", "godot" }, { "node", path_of(n) } };
        if (std::string s = script_path(n); !s.empty()) r["script"] = s;
        return r;
    }

    // One value as an inspector row. ref_base is null when the owner has no lasting name.
    static json value_row(const std::string& name, const std::string& key, const Var& v, int type, const std::string& cls, bool writable,
                          uint64_t base, const std::string& path, const json& ref_base)
    {
        int t = v.nil() ? type : (int)v.type();
        std::string shown = t == godot::Object && !cls.empty() ? cls : godot::type_name(t);
        json value = godot::to_json(v);
        if (v.type() == godot::Array || v.type() == godot::Dictionary || v.type() >= godot::PackedByteArray)
            shown += "[" + std::to_string(v.call("size").i64()) + "]";
        json r = member(name, shown, value, "field", writable && !key.empty() && editable(t));
        if (key.empty()) return r;
        std::string at = join(path, key);
        if (v.type() == godot::Object ? (bool)v : container(v.type()))
            r["link"] = is_node(v) ? to_id(v) : "gd:" + std::to_string(base) + "|" + at;
        if (ref_base.is_object() && simple(t)) {
            r["ref"] = ref_base;
            r["ref"]["property"] = at;
            r["ref"]["type"] = godot::type_name(t);
        }
        return r;
    }

    static json inspect_object(const Var& v, uint64_t base, const std::string& path)
    {
        if (!v) throw std::runtime_error("This object is gone. Refresh the tree.");
        bool is_n = is_node(v);
        Var holder = object(base);
        json ref = is_node(holder) && holder.call("is_inside_tree").truth() ? node_ref(holder) : json();
        std::string sp = script_path(v), cls = v.call("get_class").str();
        json about = json::array();
        if (is_n) about.push_back(member("path", "String", path_of(v)));
        about.push_back(member("class", "String", cls));
        if (!sp.empty()) {
            json s = member("script", "String", sp);
            s["link"] = "gs:" + sp;
            about.push_back(s);
        }
        if (is_n)
            if (Var p = v.call("get_parent")) {
                json m = member("parent", "Node", p.call("get_name").str());
                m["link"] = to_id(p);
                about.push_back(m);
            }
        json sections = json::array({ section("Object", about) }), mine = json::array(), group = json::array();
        std::string title = cls;
        std::vector<std::pair<std::string, json>> engine;
        for (auto& p : props_from(v.call("get_property_list"))) {
            if (p.usage & kCategory) { engine.push_back({ p.name, json::array() }); continue; }
            if (p.usage & kGroups) continue;
            json r = value_row(p.name, clean(p.name), step(v, p.name), p.type, p.cls, !(p.usage & kReadOnly), base, path, ref);
            // PROPERTY_HINT_ENUM: the names of an exported enum. PROPERTY_HINT_FLAGS is a different hint.
            if (p.type == godot::Int && p.hint == 2)
                for (auto& [n, value] : enum_hint(p.hint_string)) r["choices"].push_back({ { "name", n }, { "value", value } });
            if (p.usage & kScriptVar) mine.push_back(r);
            else {
                if (engine.empty()) engine.push_back({ cls, json::array() });
                engine.back().second.push_back(r);
            }
        }
        if (!mine.empty()) sections.push_back(section("Script variables", mine));
        json own = json::array();
        std::set<std::string> names;
        auto method_rows = [&](const Var& list, json& out) {
            for (auto& m : methods(list)) {
                std::string n = m["name"];
                if (n.empty() || n[0] == '@' || !names.insert(n).second) continue;
                if (ref.is_object() && path.empty()) {
                    m["ref"] = ref;
                    m["ref"]["method"] = n;
                    m["ref"]["params"] = m["params"].size();
                }
                out.push_back(m);
            }
        };
        if (Var s = script_of(v)) method_rows(s.call("get_script_method_list"), own);
        if (!own.empty()) sections.push_back(section("Script methods", own));
        // The class closest to the object first: Godot lists the base classes the other way around.
        for (auto it = engine.rbegin(); it != engine.rend(); ++it)
            if (!it->second.empty()) sections.push_back(section(it->first, it->second));
        json native = json::array();
        method_rows(v.call("get_method_list"), native);
        sections.push_back(section("Engine methods", native));
        json out = { { "title", is_n ? v.call("get_name").str() : path.empty() ? cls : path.substr(path.find_last_of(':') + 1) },
                     { "type", sp.empty() ? cls : script_name(script_of(v), sp) }, { "sections", sections } };
        if (is_n) out["instance"] = path_of(v);
        return out;
    }

    static json inspect_value(const Var& v, uint64_t base, const std::string& path)
    {
        if (!container(v.type())) throw std::runtime_error("This value is empty right now.");
        Var holder = object(base);
        json ref = is_node(holder) && holder.call("is_inside_tree").truth() ? node_ref(holder) : json();
        json rows = json::array();
        bool locked = (v.type() == godot::Array || v.type() == godot::Dictionary) && v.call("is_read_only").truth();
        for (auto& [k, child] : children(v, 1000)) {
            bool usable = k[0] != '?';
            std::string shown = k[0] == '#' ? "[" + k.substr(1) + "]" : usable ? k : k.substr(1);
            rows.push_back(value_row(shown, usable ? k : "", child, child.type(), "", !locked, base, path, ref));
            rows.back()["key"] = usable ? k : "";
        }
        int64_t n = v.call("size").i64();
        return { { "title", path.substr(path.find_last_of(':') + 1) }, { "type", godot::type_name(v.type()) },
                 { "sections", json::array({ section(n > 1000 ? "First 1000 of " + std::to_string(n) : std::to_string(n) + (n == 1 ? " entry" : " entries"), rows) }) } };
    }

    // name(params) -> type, from get_method_list() dictionaries.
    static json methods(const Var& list)
    {
        json out = json::array();
        const Var name = Var::of(std::string("name")), args = Var::of(std::string("args")), type = Var::of(std::string("type")), ret = Var::of(std::string("return"));
        int64_t n = list.call("size").i64();
        for (int64_t i = 0; i < n; i++) {
            Var m = list.at(i), a = m.key(args);
            json params = json::array(), types = json::array();
            int64_t c = a.type() == godot::Array ? a.call("size").i64() : 0;
            bool can = true;
            for (int64_t k = 0; k < c; k++) {
                Var p = a.at(k);
                int t = (int)p.key(type).i64();
                std::string pn = p.key(name).str();  // 4.1 leaves it out
                params.push_back(std::string(godot::type_name(t)) + " " + (pn.empty() ? "arg" + std::to_string(k + 1) : pn));
                can = can && (t == godot::Nil || editable(t));
            }
            json r = member(m.key(name).str(), godot::type_name((int)m.key(ret).key(type).i64()), nullptr, "method", can);
            r["params"] = params;
            out.push_back(r);
        }
        return out;
    }

    static json run(const Var& v, const std::string& method, const json& args)
    {
        std::vector<Var> list;
        for (auto& a : args) list.push_back(godot::from_json(a, godot::Nil));
        // Godot checks the types before it runs anything and says what it wanted, so convert to that.
        for (size_t tries = 0;; tries++) {
            try {
                return godot::to_json(v.call(method, list));
            } catch (const godot::WrongArgument& e) {
                if (tries >= list.size() || e.index < 0 || (size_t)e.index >= list.size()) throw;
                list[e.index] = godot::from_json(args[e.index], e.expected);
            }
        }
    }

    static json class_page(const std::string& id)
    {
        json fields = json::array(), base = json::array();
        if (id.rfind("gs:", 0) == 0) {
            auto all = scripts();
            auto it = all.find(id.substr(3));
            if (it == all.end()) throw std::runtime_error("The game is not using this script right now.");
            for (auto& p : script_vars(it->second)) fields.push_back({ { "name", p.name }, { "type", godot::type_name(p.type) } });
            for (Var b = it->second.script.call("get_base_script"); b; b = b.call("get_base_script")) base.push_back(b.call("get_path").str());
            base.push_back(it->second.script.call("get_instance_base_type").str());
            return { { "name", it->second.name }, { "base", base }, { "fields", fields }, { "methods", methods(it->second.script.call("get_script_method_list")) } };
        }
        if (id.rfind("gc:", 0) != 0) throw std::runtime_error("pick a class");
        Var db = Var::singleton("ClassDB"), name = Var::of(id.substr(3), godot::StringName), own = Var::of(false);
        if (!db.call("class_exists", { name }).truth()) throw std::runtime_error("Godot has no class called " + id.substr(3) + ".");
        for (auto& p : props_from(db.call("class_get_property_list", { name, own })))
            if (!(p.usage & kGroups)) fields.push_back({ { "name", p.name }, { "type", godot::type_name(p.type) } });
        for (std::string b = db.call("get_parent_class", { name }).str(); !b.empty(); b = db.call("get_parent_class", { Var::of(b, godot::StringName) }).str()) base.push_back(b);
        return { { "name", id.substr(3) }, { "base", base }, { "fields", fields }, { "methods", methods(db.call("class_get_method_list", { name, own })) } };
    }

    static json inspect_class(const std::string& id)
    {
        json info = class_page(id), live = json::array(), vars = json::array();
        const std::string want = id.substr(3);
        const bool script = id[1] == 's';
        each_node([&](const Var& n) {
            if ((script ? script_path(n) : n.call("get_class").str()) == want) {
                json r = member(n.call("get_name").str(), "Node", path_of(n));
                r["link"] = to_id(n);
                live.push_back(r);
            }
            return live.size() < 200;
        });
        for (auto& f : info["fields"]) vars.push_back(member(f["name"], f["type"], nullptr));
        for (auto& m : info["methods"]) m["editable"] = false;  // a class has no object to call
        return { { "title", info["name"] }, { "type", "class" },
                 { "sections", json::array({ section("In the scene", live), section("Variables", vars), section("Methods", info["methods"]) }) } };
    }

    // The node a saved feature means. The path may change between scenes, so fall back to the first node with the same script.
    Var find(const json& ref)
    {
        std::string path = ref.value("node", ""), script = ref.value("script", "");
        if (const auto how = ref.value("instance", ""); how.rfind("object:", 0) == 0) {
            // One node picked from a list.
            Var n = Var::instance(std::strtoull(how.c_str() + 7, nullptr, 10));
            return n && (script.empty() || script_path(n) == script) ? n : Var();
        }
        Var r = root();
        if (!path.empty()) {
            Var n = r.call("get_node_or_null", { Var::of(path, godot::NodePath) });
            if (n && (script.empty() || script_path(n) == script)) return n;
        }
        if (script.empty()) return Var();
        // Features are read 20 times a second. Do not search the whole scene that often for something that is not there.
        auto& last = m_missing[script];
        if (last && GetTickCount64() - last < 1000) return Var();
        Var hit;
        each_node([&](const Var& n) {
            if (script_path(n) != script) return true;
            hit = n;
            return false;
        });
        last = hit ? 0 : GetTickCount64();
        return hit;
    }

    json read_now(const json& ref)
    {
        try {
            Var n = find(ref);
            return n ? godot::to_json(walk_path(n, split_path(ref.value("property", "")))) : json();
        } catch (const std::exception&) {
            return nullptr;
        }
    }

    static std::string signature(const json& m)
    {
        std::string s = m["name"].get<std::string>() + "(";
        for (auto& p : m["params"]) {
            std::string t = p, name = t.substr(t.find(' ') + 1);
            s += (s.back() == '(' ? "" : ", ") + name + ": " + t.substr(0, t.find(' '));
        }
        return s + ") -> " + m.value("type", "Variant");
    }

    static std::string script_text(const std::string& path, const Script& s)
    {
        std::string out = "# " + path + "\nclass_name " + s.name + " extends ";
        Var base = s.script.call("get_base_script");
        out += (base ? script_name(base, base.call("get_path").str()) : s.script.call("get_instance_base_type").str()) + "\n";
        Var consts = s.script.call("get_script_constant_map");
        for (auto& [k, v] : children(consts, 1000)) out += "const " + (k[0] == '?' ? k.substr(1) : k) + " = " + util::trim(v.str()) + "\n";
        for (auto& p : script_vars(s)) out += "var " + p.name + ": " + (p.cls.empty() ? godot::type_name(p.type) : p.cls) + "\n";
        for (auto& m : methods(s.script.call("get_script_method_list")))
            if (m["name"].get<std::string>().rfind('@', 0) != 0) out += "func " + signature(m) + "\n";
        return out + "\n";
    }

    // One script, and an enum type for each variable exported with an enum hint.
    static void script_types(const std::string& path, const Script& s, std::vector<types::Type>& out)
    {
        types::Type t;
        t.module = path;
        t.name = s.name;
        Var base = s.script.call("get_base_script");
        t.base = base ? script_name(base, base.call("get_path").str()) : s.script.call("get_instance_base_type").str();
        Var consts = s.script.call("get_script_constant_map");
        for (auto& [k, v] : children(consts, 1000))
            t.fields.push_back({ .type = godot::type_name(v.type()), .name = k[0] == '?' ? k.substr(1) : k, .is_const = true,
                                 .value = v.type() == godot::String ? json(v.str()).dump(-1, ' ', false, json::error_handler_t::replace) : util::trim(v.str()) });
        for (auto& p : script_vars(s)) {
            types::Field f{ .type = p.cls.empty() ? godot::type_name(p.type) : p.cls, .name = p.name };
            // PROPERTY_HINT_ENUM on an int: the names of an exported enum.
            if (auto values = p.type == godot::Int && p.hint == 2 ? enum_hint(p.hint_string) : decltype(enum_hint("")){}; !values.empty()) {
                types::Type e;
                e.kind = "enum";
                e.module = path;
                e.name = s.name + "." + p.name;
                e.underlying = "int64";
                for (auto& [name, value] : values) e.values.push_back({ name, value });
                f.extra = { { "enum", e.name } };
                out.push_back(std::move(e));
            }
            t.fields.push_back(std::move(f));
        }
        for (auto& m : methods(s.script.call("get_script_method_list"))) {
            if (m["name"].get<std::string>().rfind('@', 0) == 0) continue;
            types::Method method{ .ret = m.value("type", "Variant"), .name = m["name"].get<std::string>() };
            for (auto& p : m["params"]) {
                const std::string text = p;  // "type name"
                const auto space = text.find(' ');
                method.params.push_back({ text.substr(0, space), text.substr(space + 1) });
            }
            t.methods.push_back(std::move(method));
        }
        out.push_back(std::move(t));
    }

    static std::string class_text(const Var& db, const std::string& name)
    {
        const Var n = Var::of(name, godot::StringName), own = Var::of(true);
        std::string out = "class " + name;
        if (std::string b = db.call("get_parent_class", { n }).str(); !b.empty()) out += " : " + b;
        out += "\n";
        for (auto& p : props_from(db.call("class_get_property_list", { n, own })))
            if (!(p.usage & kGroups)) out += "  " + p.name + ": " + (p.cls.empty() ? godot::type_name(p.type) : p.cls) + "\n";
        for (auto& m : methods(db.call("class_get_method_list", { n, own }))) out += "  " + signature(m) + "\n";
        return out + "\n";
    }
};

}

std::unique_ptr<Engine> make_godot_script(std::unique_ptr<Engine> memory)
{
    auto exe = scan::module();
    auto img = exe ? Image::open(*exe) : nullptr;
    godot::Version v;
    if (!img || !godot::find_api(*img, v)) {
        log::info("Godot", "No extension interface in this exe (Godot 3 or 4.0), so Seer reads memory and needs a SceneTree anchor.");
        return memory;
    }
    log::info("Godot", "Extension interface found, Godot {}.{}.{}", v.major, v.minor, v.patch);
    return std::make_unique<GodotScriptEngine>(v, std::move(memory));
}

}
