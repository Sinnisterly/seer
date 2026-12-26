#include "engines/unreal_sparse.hpp"
#include "core/main_thread.hpp"
#include "engines/collection_path.hpp"
// Unreal explorer for UE3, UE4 and UE5. Finds GObjects and GNames (anchors from the
// "unreal" section of mod_offsets.json first, a data scan second), then walks
// objects, classes and reflected properties. Every offset can be overridden in
// "unreal.offsets" because studios change engine structs.
#include "core/types.hpp"
#include "engines/common.hpp"
#include "engines/field_scan.hpp"
#include "self/self.hpp"
#include "engines/unreal_layout.hpp"
#include "engines/unreal_anchors.hpp"
#include "engines/unreal_sdk.hpp"
#include "engines/factories.hpp"
#include "loathe/world.hpp"
#include "loathe/game.hpp"
#include "loathe/guard.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/files.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <charconv>
#include <list>
#include <mutex>
#include <stdexcept>
#include <filesystem>
#include <format>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include "self/self.hpp"
#include "engines/unreal_code.hpp"

namespace loathe::engines {

namespace {

struct Prop
{
    std::string name, type;
    uintptr_t addr = 0;  // the property object
    int32_t offset = 0, size = 0, dim = 1, owner_size = 0;
    uint8_t byte_offset = 0, byte_mask = 0xFF;  // BoolProperty bitfields
    uint64_t flags = 0;  // EPropertyFlags, only filled in for function parameters
};

    // Exact names: a game's own package may contain words like Online or Editor.
    const std::unordered_set<std::string> engine_packages{
        "/Script/CoreUObject", "/Script/Engine", "/Script/UMG", "/Script/Slate", "/Script/SlateCore", "/Script/InputCore",
        "/Script/AIModule", "/Script/NavigationSystem", "/Script/GameplayTags", "/Script/GameplayTasks", "/Script/MovieScene",
        "/Script/MovieSceneTracks", "/Script/MovieSceneCapture", "/Script/LevelSequence", "/Script/CinematicCamera",
        "/Script/Niagara", "/Script/Paper2D", "/Script/Landscape", "/Script/Foliage", "/Script/MediaAssets", "/Script/AudioMixer",
        "/Script/AnimGraphRuntime", "/Script/ClothingSystemRuntime", "/Script/ProceduralMeshComponent", "/Script/CableComponent",
        "/Script/HeadMountedDisplay", "/Script/MoviePlayer", "/Script/EngineSettings", "/Script/PacketHandler",
        "/Script/OnlineSubsystem", "/Script/OnlineSubsystemUtils", "/Script/OnlineSubsystemSteam", "/Script/UnrealEd",
        // UE3
        "Core", "Engine", "GameFramework", "GFxUI", "IpDrv", "UnrealEd", "WinDrv", "OnlineSubsystemSteamworks" };

class UnrealEngine : public Engine
{
public:
    static std::string initial_layout()
    {
        const auto* game = current_game();
        auto kind = game ? util::lower(game->engine) : "";
        if (kind == "ue3") return "ue3";
        if (kind != "ue4") return "ue5";
        auto ver = self::unreal_build_version();
        if (ver.starts_with("4.")) {
            int minor = -1;
            auto parsed = std::from_chars(ver.data() + 2, ver.data() + ver.size(), minor);
            if (parsed.ec == std::errc{} && minor >= 0) {
                if (minor < 20) return "ue4.13";
                if (minor < 23) return "ue4.20";
                if (minor < 25) return "ue4.23";
            }
        }
        return "ue4.25";
    }

    UnrealEngine() : m_l(layout_for(initial_layout())) {}

    std::string id() const override { return "unreal"; }
    std::string label() const override { std::lock_guard lock(m_mutex); return "Unreal (" + m_l.name + ")"; }
    bool ready() const override { std::lock_guard lock(m_mutex); return m_objects && m_names; }
    json info() const override
    {
        std::lock_guard lock(m_mutex);
        return { { "layout", m_l.name }, { "propertiesValidated", validated_properties }, { "GObjects", util::hex(m_objects) }, { "GNames", util::hex(m_names) }, { "objects", count() } };
    }

    // ---- setup --------------------------------------------------------------

    void resolve_bindings() override
    {
        std::lock_guard lock(m_mutex);
        json sec = targets::section("unreal");
        std::string lay = util::lower(sec.value("layout", ""));
        if (lay.empty()) lay = initial_layout();
        m_l = layout_for(lay);
        json offsets = sec.value("offsets", json::object());
        // ProcessEvent is only used to make calls. It says nothing about the layout, so
        // setting it must not turn detection off, and a detected layout must not reset it.
        m_process_event = jnum(offsets, "UObject.ProcessEvent", -1);
        if (offsets.is_object()) offsets.erase("UObject.ProcessEvent");
        // Only dumps read these, so setting one does not turn detection off either.
        m_dump_offsets = json::object();
        if (offsets.is_object())
            for (auto* key : { "UFunction.Func", "UFunction.NumParms", "UFunction.ParmsSize", "UFunction.ReturnValueOffset",
                               "UClass.ClassDefaultObject", "UClass.ClassCastFlags", "UStruct.MinAlignment" })
                if (offsets.contains(key)) m_dump_offsets[key] = offsets[key], offsets.erase(key);
        m_world = sec.value("GWorld", json());
        apply_overrides(m_l, offsets);
        const bool detect = sec.value("layout", "").empty() && offsets.empty();
        // Respect supplied layouts and bindings. Only try alternatives for
        // automatically selected tables, never for explicit offsets.
        const bool automatic = detect && !sec.contains("GObjects") && !sec.contains("GNames");
        find_tables(sec, lay, detect);
        if (automatic && !(m_objects && m_names)) {
            // The engine kind can be wrong: try Unreal 3 for 4 and 5, and the other way round.
            const Layout first = m_l;
            const bool fit = m_fit;
            const auto objects = m_objects, names = m_names;
            const auto via = m_via;
            const std::string other = lay == "ue3" ? "ue5" : "ue3";
            m_l = layout_for(other);
            find_tables(sec, other, detect);
            if (m_objects && m_names) log::info("Unreal", "The tables are not laid out like {}, but like {}", lay, m_l.name);
            else {
                m_l = first, m_fit = fit, m_objects = objects, m_names = names, m_via = via;
                m_name_cache.clear();
            }
        }
        m_children.clear();
        m_ref_cache.clear();
        m_index_time = {};
        if (automatic && m_l.name != "ue3" && ready()) {
            int named = 0;
            for (int i = 0; i < 16; ++i) {
                auto o = object_at_from(m_objects, i);
                if (o && !name_of(o).empty() && !name_of(class_of(o)).empty()) ++named;
            }
            Layout moved = m_l;  // a studio may have moved the class or name fields
            if (named < 3 && !measure(moved, all_objects(), [&](int32_t i) { return name_text(i); }).empty()) {
                log::warn("Unreal", "Rejected {} because sampled objects lacked names or classes", m_l.name);
                m_names = 0;
                m_name_cache.clear();
            }
        }
        report_table("GObjects", m_objects);
        report_table("GNames", m_names);
        if (m_objects && count() < 0) {
            targets::Target t;
            t.name = "GObjects";
            t.section = "unreal";
            t.status = targets::Status::Broken;
            t.reason = "the address does not hold a readable object table";
            targets::report(t);
            m_objects = 0;
        }
        validated_properties = false;
        adaptive_properties = detect;
        if (ready()) validated_properties = select_properties(adaptive_properties);
        if (ready()) log::info("Unreal", "{} objects, layout {}", count(), m_l.name);

        // Property bindings: {"Player.Health": {"class":"MyCharacter","property":"Health"}}
        if (sec.contains("bindings") && sec["bindings"].is_object())
            for (auto& [name, b] : sec["bindings"].items()) bind_property(name, b);
    }

    json layout_dump() override
    {
        std::lock_guard lock(m_mutex);
        json out = { { "layout", m_l.name }, { "GObjects", util::hex(m_objects) }, { "GNames", util::hex(m_names) } };
        json sec = targets::section("unreal");
        if (ready() && sec.contains("bindings")) {
            json classes = json::object();
            for (auto& [name, b] : sec["bindings"].items()) {
                std::string cname = b.value("class", "");
                if (cname.empty() || classes.contains(cname)) continue;
                if (uintptr_t c = find_class(cname)) {
                    json props = json::array();
                    for (auto& p : props_of(c)) props.push_back({ { "name", p.name }, { "type", p.type }, { "offset", util::hex(p.offset) } });
                    classes[cname] = props;
                }
            }
            out["classes"] = classes;
        }
        return out;
    }

    // ---- explorer -----------------------------------------------------------

    json tree(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        build_index();
        std::string parent = a.value("parent", "");
        std::string filter = util::lower(a.value("filter", ""));
        uintptr_t key = parent.empty() ? 0 : obj_from_id(parent);
        json nodes = json::array();
        auto it = m_children.find(key);
        if (it == m_children.end()) return { { "nodes", nodes } };
        std::vector<std::pair<std::string, uintptr_t>> rows;
        for (uintptr_t o : it->second) {
            std::string n = name_of(o);
            if (!filter.empty() && util::lower(n).find(filter) == std::string::npos) continue;
            rows.emplace_back(std::move(n), o);
        }
        std::sort(rows.begin(), rows.end());
        size_t cap = 5000;
        for (auto& [n, o] : rows) {
            if (nodes.size() >= cap) break;
            auto kids = m_children.find(o);
            int count = kids == m_children.end() ? 0 : (int)kids->second.size();
            nodes.push_back(node(obj_id(o), n, name_of(class_of(o)), count, util::hex(o)));
        }
        json out = { { "nodes", nodes } };
        if (rows.size() > cap) out["truncated"] = rows.size();
        return out;
    }

    json inspect(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        uintptr_t o = obj_from_id(a.value("id", ""));
        if (!o) throw std::runtime_error("pick an object");
        if (!registered_object(o)) throw std::runtime_error("this object is gone");
        uintptr_t c = class_of(o);
        if (partial_lists()) build_index();
        const auto kind = name_of(c);
        if (is_class(o) || kind.ends_with("Struct") || kind.ends_with("Enum")) return type_page(o);
        json info = json::array();
        info.push_back(member("path", "string", path_of(o)));
        info.push_back(member("class", "string", name_of(c)));
        info.push_back(member("outer", "object", outer_of(o) ? json(obj_id(outer_of(o))) : json()));
        info.push_back(member("index", "int32", val_at<int32_t>(o + m_l.index, -1)));
        json props = json::array();
        for (auto& p : props_of(c)) {
            json r = member(p.name, p.type, read_prop(o, p), "field", settable(p));
            // Unreal does not say here which enums are bit masks, so those are listed too.
            if (const auto e = p.size == 1 && p.dim == 1 ? enum_of(p) : 0) {
                if (auto c = enum_choices(e); !c.empty() && c.size() <= 64) r["choices"] = std::move(c);
            }
            r["offset"] = util::hex(p.offset);
            r["address"] = util::hex(o + p.offset);
            props.push_back(r);
        }
        json funcs = json::array();
        for (auto& f : funcs_of(c)) {
            json row = member(name_of(f), "void", nullptr, "method", call_index() >= 0);
            describe(f, row, "type");
            funcs.push_back(std::move(row));
        }
        return { { "title", name_of(o) }, { "type", name_of(c) }, { "address", util::hex(o) },
                 { "sections", json::array({ section("Object", info), section("Properties", props), section("Functions", funcs) }) } };
    }

    // A class, struct or enum: what it holds, and the live objects made from it.
    json type_page(uintptr_t o)
    {
        json out = { { "title", name_of(o) }, { "type", "class" }, { "address", util::hex(o) } };
        json live = json::array(), props = json::array(), funcs = json::array();
        if (name_of(class_of(o)).ends_with("Enum")) {
            for (auto& [n, v] : enum_values(o)) props.push_back(member(n.substr(n.rfind(':') + 1), "value", v));  // EKind::Name
            out["sections"] = json::array({ section("Values", props) });
            return out;
        }
        if (is_class(o))
            for (auto x : live_of(o, 100)) {
                json r = member(name_of(x), name_of(class_of(x)), name_of(x), "link");
                r["link"] = obj_id(x);
                live.push_back(std::move(r));
            }
        for (auto& p : props_of(o)) {
            json r = member(p.name, p.type, nullptr);
            r["offset"] = util::hex(p.offset);
            props.push_back(std::move(r));
        }
        for (auto f : funcs_of(o)) {
            json r = member(name_of(f), "void", nullptr, "method");
            describe(f, r, "type");
            funcs.push_back(std::move(r));
        }
        out["sections"] = json::array();
        if (is_class(o)) out["sections"].push_back(section("Live objects", live));
        out["sections"].push_back(section("Properties", props));
        if (is_class(o)) out["sections"].push_back(section("Functions", funcs));
        return out;
    }

    // Objects of a class or one built on it, the local player's first.
    std::vector<uintptr_t> live_of(uintptr_t cls, size_t limit)
    {
        std::vector<uintptr_t> out;
        std::unordered_map<uintptr_t, bool> fits;
        auto add = [&](uintptr_t o) {
            const auto c = class_of(o);
            const auto [it, first] = fits.try_emplace(c, false);
            if (first) {
                Walk bases;
                for (auto s = c; !it->second && bases.visit(s); s = super_of(s)) it->second = s == cls;
            }
            if (it->second && alive(o) && !name_of(o).starts_with("Default__") && !is_template(o) && std::find(out.begin(), out.end(), o) == out.end()) out.push_back(o);
            return out.size() < limit;
        };
        for (auto o : local_objects())
            if (!add(o)) return out;
        for (auto o : all_objects())
            if (!add(o)) break;
        return out;
    }

    // The live object a class member belongs to, so the Explorer can open it.
    json locate(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        const uintptr_t c = obj_from_id(a.value("id", ""));
        if (!registered_object(c)) return nullptr;
        const std::string name = name_of(c), wanted = a.value("member", "");
        const json type = { { "id", obj_id(c) }, { "name", name }, { "live", true } };
        if (wanted.empty() || !is_class(c)) return type;
        const auto live = live_of(c, 1);
        if (!live.empty()) return { { "id", obj_id(live[0]) }, { "name", name_of(live[0]) }, { "live", true } };
        // A static function runs on the class's default object.
        for (auto f : funcs_of(c))
            if (name_of(f) == wanted && (function_flags(f) & 0x2000))
                if (const auto o = find_object(name, "", true)) return { { "id", obj_id(o) }, { "name", name }, { "live", true } };
        return { { "id", obj_id(c) }, { "name", name }, { "live", false },
                 { "note", "There is no live " + name + " right now, so this shows the class. Load into the game world and search again." } };
    }

    json set(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        uintptr_t o = obj_from_id(a.value("id", ""));
        if (o && !registered_object(o)) throw std::runtime_error("this object is gone");
        auto p = find_prop(class_of(o), a.value("member", ""));
        if (!o || !p) throw std::runtime_error("no such property");
        if (!write_prop(o, *p, a.value("value", json()))) throw std::runtime_error(p->type + " can not be edited here");
        return { { "value", read_prop(o, *p) } };
    }

    // ProcessEvent only runs safely on the game thread. m_mutex is taken there and
    // released before the call, so the game thread is never waited on while it is held.
    json invoke(const json& a) override
    {
        const auto id = a.value("id", "");
        return { { "result", call([&] { return obj_from_id(id); }, a.value("member", ""), a.value("args", json::array())) } };
    }

    // {"class":"PlayerController","function":"SetPause","object":"optional name"}
    json call_ref(const json& ref, const json& args) override
    {
        return call([&] { return ref_object(ref, true); }, ref.value("function", ""), args, true);
    }

    json call(const std::function<uintptr_t()>& find, const std::string& name, const json& args, bool from_ref = false)
    {
        json result = "called";
        auto call = [&] {
            std::unique_lock lock(m_mutex);
            need_ready();
            const int64_t index = call_index();
            if (index < 0) throw std::runtime_error("Seer could not find ProcessEvent in this game. Set unreal.offsets.UObject.ProcessEvent (vtable index) in mod_offsets.json.");
            const bool ue3 = m_l.name == "ue3";
            // Without the flags the parameters are unknown, and a UE3 call would be a guess.
            if (ue3 && m_l.property_flags < 0)
                throw std::runtime_error("Seer could not read how this game stores function parameters, so it can not call functions here.");
            uintptr_t o = find();
            if (!registered_object(o)) throw std::runtime_error("this object is gone");
            uintptr_t f = 0;
            // The index is slow to build on the game thread, so only when it is needed and missing.
            for (int pass = 0; pass < 2 && !f; pass++) {
                if (pass && (!partial_lists() || !m_children.empty())) break;
                if (pass) build_index();
                for (auto fn : funcs_of(class_of(o)))
                    if (name_of(fn) == name) f = fn;
            }
            if (!f) throw std::runtime_error("no such function");
            // A saved feature with no live object falls back to the class default object. Running an
            // instance function there changes the class's defaults, or crashes with no world.
            if (from_ref && name_of(o).starts_with("Default__") && !(function_flags(f) & 0x2000))
                throw std::runtime_error("There is no live " + name_of(class_of(o)) + " right now, so " + name + " can not be called.");
            int32_t size = val_at<int32_t>(f + m_l.props_size, 0);
            if (size < 0 || size > 4096) throw std::runtime_error("this function's parameters look wrong");
            std::vector<uint8_t> params(size + 16, 0);
            std::list<std::wstring> texts;  // the function reads these, so they live until it returns
            const auto inputs = params_of(f);
            if (!args.empty() && inputs.empty() && (!validated_properties || m_l.property_flags < 0))
                throw std::runtime_error("Seer does not know how this game stores parameters");
            size_t given = 0;
            std::optional<Prop> returned;
            for (auto& p : inputs) {
                if (p.offset < 0 || p.size <= 0 || p.dim <= 0 || int64_t(p.offset) + int64_t(p.size) * p.dim > size)
                    throw std::runtime_error("this function's parameters look wrong");
                if (p.flags & 0x400) { returned = p; continue; }
                if (given < args.size() && !args[given].is_null() && args[given] != "")
                    set_param(uintptr_t(params.data()), p, args[given], texts);
                given++;
            }
            if (args.size() > given)
                throw std::runtime_error(std::format("{} takes {} values", name, given));
            uintptr_t vt = ptr_at(o);
            uintptr_t pe = ptr_at(vt + index * P);
            if (!pe) throw std::runtime_error("ProcessEvent not found at that vtable index");
            lock.unlock();
            auto r = guarded([&] {
#ifdef _WIN64
                // UE3 also takes a Result pointer.
                if (ue3) reinterpret_cast<void(*)(uintptr_t, uintptr_t, void*, void*)>(pe)(o, f, params.data(), nullptr);
                else reinterpret_cast<void(*)(uintptr_t, uintptr_t, void*)>(pe)(o, f, params.data());
#else
                // ProcessEvent is thiscall: the object in ECX, the rest on the stack for it to clean.
                // __fastcall does the same when EDX is a spare. UE3 also takes a Result pointer.
                if (ue3) reinterpret_cast<void(__fastcall*)(uintptr_t, void*, uintptr_t, void*, void*)>(pe)(o, nullptr, f, params.data(), nullptr);
                else reinterpret_cast<void(__fastcall*)(uintptr_t, void*, uintptr_t, void*)>(pe)(o, nullptr, f, params.data());
#endif
            });
            if (!r.ok) throw std::runtime_error("the call crashed: " + exception_name(r.code));
            lock.lock();
            if (returned) result = get_param(uintptr_t(params.data()), *returned);
        };
        if (!main_thread::run(call, 8000))
            throw std::runtime_error("The game's main thread did not answer in time. It may be loading or paused, so try again in a moment.");
        return result;
    }

    json script_chain(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        uintptr_t o = obj_from_id(a.value("id", ""));
        if (!o || !registered_object(o)) return nullptr;
        json out = json::array();
        // A class object answers for the class it describes as well as for what it is.
        for (uintptr_t from : { is_class(o) ? o : 0, class_of(o) }) {
            Walk bases;
            for (uintptr_t c = from; bases.visit(c); c = super_of(c)) out.push_back(name_of(c));
        }
        return out;
    }

    json script_find(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        const std::string name = a.value("name", "");
        const size_t limit = a.value("limit", size_t{ 1 });
        std::map<uintptr_t, bool> matches;
        auto match = [&](uintptr_t c) {
            auto [it, fresh] = matches.try_emplace(c, false);
            Walk bases;
            for (uintptr_t s = c; fresh && !it->second && bases.visit(s); s = super_of(s)) it->second = name_of(s) == name;
            return it->second;
        };
        json objects = json::array();
        std::set<uintptr_t> seen;
        uintptr_t type = 0;
        auto add = [&](uintptr_t o) {
            if (objects.size() >= limit || !match(class_of(o)) || name_of(o).starts_with("Default__") || is_template(o) || !seen.insert(o).second) return;
            type = type ? type : class_of(o);
            objects.push_back({ { "id", obj_id(o) }, { "name", name_of(o) } });
        };
        for (auto o : local_objects()) add(o);  // the player's own first
        for (auto o : all_objects()) {
            if (objects.size() >= limit) break;
            add(o);
        }
        if (objects.empty())
            for (auto o : all_objects())
                if (o && is_class(o) && name_of(o) == name) { type = o; break; }
        if (!type) return nullptr;
        return { { "type", obj_id(type) }, { "objects", objects } };
    }

    json live_types(const json&) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        std::unordered_map<uintptr_t, size_t> counts;
        for (uintptr_t o : all_objects()) {
            // A class's own default object is there even when the game never uses the class.
            const uintptr_t c = class_of(o);
            if (c && !name_of(o).starts_with("Default__") && !is_template(o)) counts[c]++;
        }
        json types = json::array();
        for (auto& [c, count] : counts) types.push_back({ { "path", path_of(c) }, { "name", name_of(c) }, { "count", count } });
        return { { "types", types }, { "partial", false }, { "note", "" } };
    }

    json classes(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        std::string f = util::lower(a.value("filter", ""));
        json out = json::array();
        for (uintptr_t o : all_objects()) {
            if (!is_class(o)) continue;
            std::string n = name_of(o);
            if (!f.empty() && util::lower(n).find(f) == std::string::npos) continue;
            out.push_back({ { "id", obj_id(o) }, { "name", n }, { "ns", name_of(outer_of(o)) }, { "assembly", "" } });
            if (out.size() >= 500) break;
        }
        return { { "classes", out } };
    }

    json class_info(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        retry_properties();
        uintptr_t c = obj_from_id(a.value("id", ""));
        if (!c) throw std::runtime_error("pick a class");
        json fields = json::array(), methods = json::array();
        for (auto& p : props_of(c)) fields.push_back({ { "name", p.name }, { "type", p.type }, { "offset", util::hex(p.offset) }, { "static", false } });
        for (auto f : funcs_of(c)) {
            json row = { { "name", name_of(f) }, { "returns", "" }, { "params", json::array() }, { "static", (function_flags(f) & 0x2000) != 0 } };
            describe(f, row, "returns");
            methods.push_back(std::move(row));
        }
        json supers = json::array();
        Walk bases;
        // Supplement short lists from the same ownership index as the tree,
        // without inventing offsets.
        bool indexed = partial_lists();
        std::unordered_set<std::string> known_fields, known_methods;
        if (indexed) {
            build_index();
            for (auto& field : fields) known_fields.insert(field.at("name").get<std::string>());
            for (auto& method : methods) known_methods.insert(method.at("name").get<std::string>());
        }
        for (uintptr_t s = c; bases.visit(s); s = super_of(s)) {
            if (s != c) supers.push_back(name_of(s));
            if (!indexed) continue;
            auto it = m_children.find(s);
            if (it == m_children.end()) continue;
            for (auto child : it->second) {
                if (outer_of(child) != s) continue;
                auto kind = name_of(class_of(child));
                auto name = name_of(child);
                if (name.empty()) continue;
                if (kind.ends_with("Property") && known_fields.insert(name).second)
                    fields.push_back({ { "name", name }, { "type", kind }, { "static", false } });
                if (kind == "Function" && known_methods.insert(name).second)
                    methods.push_back({ { "name", name }, { "returns", "" }, { "params", json::array() }, { "static", false } });
            }
        }
        return { { "name", name_of(c) }, { "base", supers }, { "fields", fields }, { "methods", methods } };
    }

    // ---- dumper ---------------------------------------------------------------
    // Dumper-7 style output: one header per package with every class and struct,
    // their own properties with offsets and sizes, and functions as comments.
    // The SDK and the other type formats come from the type list: self/unreal_writers.
    json dump(const std::filesystem::path& dir) override
    {
        const auto facts = dump_facts().dump(2);  // takes its own turns, so before these
        Turns turns(*this);
        if (!ready()) return { { "files", json::array() }, { "notes", { "Unreal is not ready: GObjects or GNames were not found, so there is nothing to dump" } } };
        std::string objects, enums;
        size_t count = 0;
        for (uintptr_t o : all_objects()) {
            turns.breathe();
            if (!alive(o)) continue;
            const auto kind = name_of(class_of(o));
            objects += std::format("{} {} {}\n", util::hex(o), kind, path_of(o));
            ++count;
            if (kind != "Enum" && kind != "UserDefinedEnum") continue;
            enums += path_of(o) + "\n";
            for (auto& [n, v] : enum_values(o)) enums += std::format("    {} = {}\n", n, v);
        }
        const auto layout = m_l.name;
        turns.give();  // writing the files needs no lock
        json files = json::array();
        const std::pair<const char*, const std::string&> written[] = { { "objects.txt", objects }, { "enums.txt", enums }, { "facts.json", facts } };
        std::error_code ec;
        std::filesystem::create_directories(dir / L"unreal", ec);  // the writers may not have made it
        for (const auto& [name, text] : written) {
            if (!files::write_atomic(dir / L"unreal" / name, text)) throw std::runtime_error(std::string("Could not write Unreal dump file ") + name);
            files.push_back(std::string("unreal/") + name);
        }
        return { { "files", files }, { "notes", { std::format("{} objects ({} layout)", count, layout) } } };
    }

    std::vector<Prop> own_props(uintptr_t cls)
    {
        // Walk just this declaration. Subtracting base counts loses fields
        // when the combined traversal reaches its limit.
        auto all = props_of(cls, true);
        std::stable_sort(all.begin(), all.end(), [](const Prop& a, const Prop& b) {
            return a.offset < b.offset;
        });
        return all;
    }

    // ---- used by ------------------------------------------------------------

    std::string class_id(const json& type) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return "";
        const std::string path = type.value("path", "");
        if (path.empty()) {  // only a name, as the Inspector shows it
            const std::string full = type.value("full", "");
            uintptr_t engine = 0;  // a game's own class wins over an engine class of the same name
            for (uintptr_t o : all_objects()) {
                if (name_of(o) != full || (!is_class(o) && !name_of(class_of(o)).ends_with("Struct"))) continue;
                uintptr_t package = o;
                for (int i = 0; i < 16 && outer_of(package); i++) package = outer_of(package);
                if (!engine_packages.contains(name_of(package))) return obj_id(o);
                if (!engine) engine = o;
            }
            return engine ? obj_id(engine) : "";
        }
        build_index();  // the path names each object inside the one before it
        uintptr_t at = 0;
        for (size_t from = 0; from < path.size();) {
            const auto dot = std::min(path.find('.', from), path.size());
            const auto part = path.substr(from, dot - from);
            uintptr_t next = 0;
            if (auto it = m_children.find(at); it != m_children.end())
                for (uintptr_t o : it->second)
                    if (alive(o) && name_of(o) == part) {
                        next = o;
                        break;
                    }
            if (!next) return "";
            at = next, from = dot + 1;
        }
        return at ? obj_id(at) : "";
    }

    enum class Kind { Other, Function, Property, Struct };

    // What used_by keeps from one walk over the game's objects.
    struct Index
    {
        std::unordered_map<uintptr_t, Kind> kinds;  // class -> what its objects are
        struct Function
        {
            uintptr_t at = 0, thunk = 0, real = 0;  // thunk: the native entry. real: the C++ function behind it
            std::vector<uint8_t> script;            // Blueprint code
            std::vector<uintptr_t> calls;           // what the thunk calls
        };
        std::vector<uintptr_t> objects, found;  // found: the functions
        std::vector<Function> functions;
        std::unordered_map<uintptr_t, std::pair<uintptr_t, std::string>> properties;  // property -> its class or struct, and name
        std::unordered_map<uintptr_t, size_t> places;  // function -> place in functions
        std::unordered_map<uintptr_t, uintptr_t> native;  // thunk or real code -> function
        std::unordered_map<uintptr_t, std::shared_ptr<Image>> images;
        std::chrono::steady_clock::time_point built{};
        uintptr_t table = 0, names = 0;
        int64_t func = -1, flags = -1;
        size_t walked = 0, read = 0;
        int scripts = 0, unreadable = 0;
        bool measured = false, ready = false;
    };

    std::shared_ptr<Image> image_of(uintptr_t code)
    {
        for (auto& [base, known] : m_uses->images)  // listing the modules for every function takes minutes
            if (known && known->in_code(code)) return known;
        const auto m = module_at(code);
        if (!m) return nullptr;
        auto& img = m_uses->images[m->base];
        if (!img) img = Image::open(*m);
        return img;
    }

    Kind object_kind(uintptr_t o)
    {
        const auto cls = class_of(o);
        const auto [at, first] = m_uses->kinds.try_emplace(cls, Kind::Other);
        if (first) {
            const auto name = name_of(cls);
            if (name.ends_with("Function")) at->second = Kind::Function;
            else if (name.ends_with("Property")) at->second = Kind::Property;
            else if (name.ends_with("Struct") || is_class(o)) at->second = Kind::Struct;
        }
        return at->second;
    }

    // One slice of the walk. True once every function has been read.
    bool advance_uses()
    {
        const auto now = std::chrono::steady_clock::now();
        // shortcut: an index older than 2 minutes is read again, so code a new level loaded shows up.
        if (!m_uses || m_uses->table != m_objects || m_uses->names != m_names || (m_uses->ready && now - m_uses->built > std::chrono::minutes(2))) {
            build_index();
            m_uses = std::make_unique<Index>();
            m_uses->table = m_objects, m_uses->names = m_names, m_uses->objects = all_objects();
        }
        auto& u = *m_uses;
        if (u.ready) return true;
        const auto end = now + std::chrono::milliseconds(100);
        for (; u.walked < u.objects.size(); u.walked++) {
            if (std::chrono::steady_clock::now() >= end) return false;
            const auto o = u.objects[u.walked];
            if (!alive(o)) continue;
            const auto kind = object_kind(o);
            if (kind == Kind::Function) {
                if (!name_of(o).starts_with("Default__")) u.found.push_back(o);
            } else if (kind == Kind::Property) {  // these are objects themselves up to Unreal 4.24
                if (object_kind(outer_of(o)) == Kind::Struct) u.properties.try_emplace(o, outer_of(o), name_of(o));
            } else if (kind == Kind::Struct && m_l.props == Props::FField)
                for (const auto& p : props_of(o, true)) u.properties.try_emplace(p.addr, o, p.name);
        }
        if (!u.measured) {
            std::vector<uintptr_t> some(u.found.begin(), u.found.begin() + std::min<size_t>(u.found.size(), 2000));
            std::erase_if(some, [&](uintptr_t o) { return !alive(o); });
            Layout x = m_l;
            apply_overrides(x, m_dump_offsets);
            if (x.func < 0) x.func = find_func(x, some);
            if (x.func >= 0 && x.func_flags < 0) x.func_flags = find_func_flags(x, some);
            else if (x.func >= 0 && !fits_flags(x, some, x.func_flags)) x.func = -1;
            u.func = x.func, u.flags = x.func_flags, u.measured = true;
        }
        for (; u.read < u.found.size(); u.read++) {
            if (std::chrono::steady_clock::now() >= end) return false;
            const auto f = u.found[u.read];
            if (!alive(f)) continue;
            Index::Function fn{ f };
            const bool native = u.flags >= 0 && (val_at<uint32_t>(f + u.flags) & 0x400);
            // TArray<uint8> Script (data, count, room), right after PropertiesSize and MinAlignment.
            const uintptr_t at = f + m_l.props_size + 8;
            const auto num = val_at<int32_t>(at + 8, -1), room = val_at<int32_t>(at + 12, -1);
            if (!native && num != 0) {
                u.scripts++;
                if (num > 0 && num <= room && room <= 1 << 24) {
                    fn.script.resize(num);
                    // Every compiled Blueprint function ends with EX_EndOfScript.
                    if (!mem::read(ptr_at(at), fn.script.data(), num) || fn.script.back() != 0x53) fn.script.clear();
                }
                if (fn.script.empty()) u.unreadable++;
            }
            if (native && u.func >= 0) {
                fn.thunk = ptr_at(f + u.func);
                if (auto img = image_of(fn.thunk)) fn.calls = calls_from(*img, fn.thunk);
            }
            u.places.emplace(f, u.functions.size());
            u.functions.push_back(std::move(fn));
        }
        // The real function is the one thing a thunk calls that no other thunk does.
        std::unordered_map<uintptr_t, int> sharing, users;
        for (const auto& fn : u.functions)
            if (fn.thunk && ++sharing[fn.thunk] == 1)
                for (auto c : fn.calls) users[c]++;
        for (auto& fn : u.functions) {
            if (!fn.thunk || sharing[fn.thunk] != 1) continue;
            u.native[fn.thunk] = fn.at;
            int own = 0;
            for (auto c : fn.calls)
                if (users[c] == 1) own++, fn.real = c;
            if (own != 1) fn.real = 0;
            if (fn.real) u.native[fn.real] = fn.at;
        }
        u.built = std::chrono::steady_clock::now();
        return u.ready = true;
    }

    // Whether the pointer at p is what a Blueprint assignment writes to: EX_Let with its
    // property, EX_LetBool or EX_LetObj, then a variable opcode and the pointer.
    static bool assigned(const std::vector<uint8_t>& s, size_t p)
    {
        if (p < 2 || (s[p - 1] > 0x02 && s[p - 1] != 0x48)) return false;
        return s[p - 2] == 0x14 || s[p - 2] == 0x5F || (p >= 10 && s[p - 10] == 0x0F);
    }

    // What the code view shows for a function: its script listing, or assembly when it is C++.
    json code(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        retry_properties();
        const std::string member = a.value("member", "");
        uintptr_t c = obj_from_id(a.value("id", ""));
        if (!registered_object(c)) return code::note(member, "That class is not loaded right now.");
        if (!is_class(c)) c = class_of(c);
        const std::string title = name_of(c) + (member.empty() ? "" : "." + member);
        const auto functions = funcs_of(c);
        if (member.empty()) {
            code::Listing out;
            for (auto f : functions) {
                out.link(name_of(f) + "()", { { "id", obj_id(c) }, { "member", name_of(f) } });
                out.add("\n");
            }
            return code::reply("signature", title, std::move(out), "Pick a function to see its code.");
        }
        uintptr_t f = 0;
        for (auto x : functions)
            if (name_of(x) == member) { f = x; break; }
        if (!f) return code::note(title, "Only functions have code, and this class has no function called " + member + ".");

        const bool ue3 = m_l.name == "ue3";
        std::vector<uint8_t> script;
        uintptr_t native = 0;
        std::unordered_map<uintptr_t, uintptr_t> natives;  // code address -> function
        std::unordered_map<uintptr_t, std::pair<uintptr_t, std::string>> properties;
        if (!ue3) {
            if (sizeof(void*) != 8 || !validated_properties)
                return code::note(title, "Seer cannot read this game's Blueprint code. It only knows how 64-bit Unreal Engine 4 and 5 games store it.");
            if (!advance_uses()) return { { "ready", false }, { "note", "Reading the game's functions..." } };
            const auto& u = *m_uses;
            if (const auto it = u.places.find(f); it != u.places.end()) {
                const auto& fn = u.functions[it->second];
                script = fn.script;
                native = fn.real ? fn.real : fn.thunk;
            }
            natives = u.native;
            properties = u.properties;
        } else {
            // TArray<uint8> Script sits shortly after PropertiesSize, and always ends with EX_EndOfScript.
            for (int64_t at = m_l.props_size + 4; script.empty() && at <= m_l.props_size + 0x30; at += 4) {
                const uintptr_t array = f + at;
                const auto num = val_at<int32_t>(array + sizeof(void*), -1), room = val_at<int32_t>(array + sizeof(void*) + 4, -1);
                if (num <= 0 || num > room || room > 1 << 22) continue;
                std::vector<uint8_t> bytes(num);
                if (mem::read(ptr_at(array), bytes.data(), bytes.size()) && bytes.back() == 0x53) script = std::move(bytes);
            }
            if (script.empty() && m_l.func >= 0) native = ptr_at(f + m_l.func);
        }
        for (const auto& p : props_of(f, true)) properties.try_emplace(p.addr, f, p.name);

        auto function_name = [&](uintptr_t x) {
            return code::Named{ name_of(outer_of(x)) + "." + name_of(x), { { "id", obj_id(outer_of(x)) }, { "member", name_of(x) } } };
        };
        code::Listing out;
        if (!script.empty()) {
            ScriptFormat format{ ue3, m_l.name.starts_with("ue5"), (int)sizeof(void*) };
            ScriptNames names;
            names.object = [&](uint64_t p) -> std::optional<code::Named> {
                const auto o = (uintptr_t)p;
                if (!alive(o)) return std::nullopt;
                if (name_of(class_of(o)).ends_with("Function")) return function_name(o);
                return code::Named{ name_of(o), is_class(o) ? json{ { "id", obj_id(o) } } : json() };
            };
            names.property = [&](uint64_t p) -> std::optional<code::Named> {
                const auto at = (uintptr_t)p;
                if (const auto it = properties.find(at); it != properties.end()) {
                    const auto& [owner, name] = it->second;
                    return code::Named{ name, owner == f ? json() : json{ { "id", obj_id(owner) }, { "member", name } } };
                }
                // A local of another function, such as the event graph's.
                const std::string name = m_l.props == Props::FField ? fname(at + m_l.ff_name) : alive(at) ? name_of(at) : "";
                if (name.empty()) return std::nullopt;
                return code::Named{ name, nullptr };
            };
            names.name = [&](int32_t index, int32_t number) -> std::optional<std::string> {
                std::string text = name_text(index);
                if (text.empty()) return std::nullopt;
                if (number > 0) text += "_" + std::to_string(number - 1);
                return text;
            };
            const std::string why = script_listing(out, script, format, names);
            return code::reply(ue3 ? "unrealscript" : "blueprint", title, std::move(out), why);
        }
        if (!native && !ue3 && val_at<int32_t>(f + m_l.props_size + 16, -1) == 0)
            return code::note(title, "This function is empty here. The game calls it as an event, and other classes can give it code.");
        if (!native) return code::note(title, "Seer could not read the code of this function.");
        code::assembly(out, native, [&](uintptr_t to) -> std::optional<code::Named> {
            const auto it = natives.find(to);
            if (it == natives.end() || !alive(it->second)) return std::nullopt;
            return function_name(it->second);
        });
        return code::reply("asm", title, std::move(out), "This function is written in C++, so this is its assembly.");
    }

    // Where UFunction::Func is, checked against the game's own functions. -1 when that fails.
    int64_t func_at()
    {
        if (m_func_at >= 0) return m_func_at;
        std::vector<uintptr_t> some;
        std::unordered_map<uintptr_t, bool> functions;  // class -> whether its objects are functions
        for (auto o : all_objects()) {
            const auto [at, first] = functions.try_emplace(class_of(o), false);
            if (first) at->second = name_of(at->first).ends_with("Function");
            if (at->second && !name_of(o).starts_with("Default__")) some.push_back(o);
            if (some.size() >= 2000) break;
        }
        Layout x = m_l;
        apply_overrides(x, m_dump_offsets);
        if (x.func < 0 && x.name != "ue3") x.func = find_func(x, some);  // never guessed in Unreal 3
        if (x.func >= 0 && x.func_flags < 0) x.func_flags = find_func_flags(x, some);
        if (x.func < 0 || (x.name != "ue3" && !fits_flags(x, some, x.func_flags))) return -1;
        return m_func_at = x.func;
    }
    int64_t m_func_at = -1;

    // A function is watched by swapping UFunction::Func, so no code changes.
    json trace_targets(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        retry_properties();
        const int64_t func = func_at();
        if (func < 0) throw std::runtime_error("Seer could not find where this game keeps its functions.");
        json out = json::array();
        const auto limit = static_cast<size_t>(a.value("limit", 200));
        auto class_at = [&](const std::string& id) {
            uintptr_t c = obj_from_id(id);
            if (!registered_object(c)) return uintptr_t(0);
            return is_class(c) ? c : class_of(c);
        };
        auto add = [&](uintptr_t c, uintptr_t f) {
            if (out.size() >= limit) return;
            const std::string name = name_of(f);
            json params = json::array(), offsets = json::array();
            int size = 0;
            for (const auto& p : params_of(f)) {
                size = std::max<int>(size, p.offset + p.size * p.dim);
                if (p.flags & 0x400) continue;  // the result
                const std::string kind = p.type == "BoolProperty" ? "bool" : p.type == "IntProperty" ? "int" :
                    p.type == "FloatProperty" ? "float" : p.type == "DoubleProperty" ? "double" :
                    p.type == "ObjectProperty" || p.type == "ClassProperty" ? "object" : "value";
                params.push_back(kind);
                offsets.push_back(p.offset + (kind == "bool" ? p.byte_offset : 0));
            }
            json row = { { "key", obj_id(f) }, { "title", name_of(outer_of(f)) + "." + name }, { "id", obj_id(c) },
                         { "type", name_of(c) }, { "member", name }, { "address", util::hex(f + func) }, { "pointer", true },
                         { "params", std::move(params) }, { "offsets", std::move(offsets) } };
            // Argument values are only read from the script frame of 64-bit Unreal 4 and 5.
            if (sizeof(void*) == 8 && m_l.name != "ue3") row["node"] = util::hex(f), row["parms_size"] = std::min(size, 64);
            out.push_back(std::move(row));
        };
        if (a.contains("functions")) {
            for (const auto& wanted : a["functions"]) {
                const uintptr_t c = class_at(wanted.value("id", ""));
                if (!c) continue;
                for (auto f : funcs_of(c))
                    if (name_of(f) == wanted.value("member", "")) { add(c, f); break; }
            }
        } else {
            const uintptr_t c = class_at(a.value("id", ""));
            if (!c) throw std::runtime_error("That class is not loaded right now.");
            for (auto f : funcs_of(c)) add(c, f);
        }
        return out;
    }

    std::string object_name(uintptr_t o) override
    {
        std::lock_guard lock(m_mutex);
        return ready() && alive(o) ? name_of(o) : "";
    }

    json used_by(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        retry_properties();
        const std::string member = a.value("member", "");
        const bool from = a.value("dir", "") == "from";
        const uintptr_t c = obj_from_id(a.value("id", ""));
        if (!registered_object(c)) throw std::runtime_error("pick a class");
        auto cannot = [](const char* why) {
            return json{ { "ready", true }, { "rows", json::array() }, { "more", 0 }, { "code", false }, { "note", why } };
        };
        if (m_l.name == "ue3" || sizeof(void*) != 8)
            return cannot("Seer cannot read this game's Blueprint code. It only knows how 64-bit Unreal Engine 4 and 5 games store it.");
        if (!validated_properties) return cannot("Seer could not read how this game lays out its properties.");
        if (!advance_uses()) return { { "ready", false }, { "done", m_uses->walked + m_uses->read }, { "total", m_uses->objects.size() + m_uses->found.size() } };
        auto& u = *m_uses;

        uintptr_t target = member.empty() ? c : 0;
        bool function = false;
        if (!member.empty()) {
            for (auto f : funcs_of(c))
                if (name_of(f) == member) { target = f, function = true; break; }
            if (!target)
                if (auto p = find_prop(c, member)) target = p->addr;
            if (!target) throw std::runtime_error("that class has no " + member);
        }
        const bool scripts = u.scripts - u.unreadable > 0 && u.scripts - u.unreadable >= u.unreadable;

        json rows = json::array();
        std::unordered_set<std::string> seen;
        size_t more = 0;
        auto add = [&](json row) {
            if (!seen.insert(row.dump(-1, ' ', false, json::error_handler_t::replace)).second) return;
            if (rows.size() < 300) rows.push_back(std::move(row));
            else more++;
        };
        auto member_row = [&](const char* how, uintptr_t owner, const std::string& name) {
            if (!alive(owner)) return;
            const auto cls = name_of(owner);
            add({ { "how", how }, { "id", obj_id(owner) }, { "member", name }, { "title", cls + "." + name }, { "type", cls } });
        };
        auto function_row = [&](const char* how, uintptr_t f) {
            if (alive(f)) member_row(how, outer_of(f), name_of(f));
        };
        const Index::Function* own = nullptr;
        if (function)
            if (auto it = u.places.find(target); it != u.places.end()) own = &u.functions[it->second];
        const bool is_native = own && own->thunk;
        std::string note;

        if (from) {
            if (!function) return cannot("Only a function uses other things, so there is nothing to list here.");
            if (own && !own->script.empty()) {
                const auto& s = own->script;
                std::map<uintptr_t, bool> used;  // property -> written
                for (size_t i = 0; i + 8 <= s.size(); i++) {
                    uintptr_t v;
                    memcpy(&v, s.data() + i, 8);
                    if (u.places.contains(v)) function_row("calls", v);
                    else if (u.properties.contains(v)) used[v] |= assigned(s, i);
                }
                for (auto& [p, written] : used)
                    member_row(written ? "writes" : "uses", u.properties[p].first, u.properties[p].second);
                note = "Seer read this function's Blueprint code. Calls made by name, as overridable events are, cannot be seen.";
            } else if (own && own->real) {
                if (auto img = image_of(own->real))
                    for (auto callee : calls_from(*img, own->real))
                        if (auto it = u.native.find(callee); it != u.native.end()) function_row("calls", it->second);
                note = "Seer looked at this function's C++ code. Only calls to functions the game lists show, and the properties it uses cannot be seen.";
            } else
                return cannot("Seer could not read the code of this function.");
        } else {
            if (!scripts && !(own && own->real))
                return cannot(u.scripts ? "Seer could not read this game's Blueprint code." : "Seer found no Blueprint code it could read.");
            const char* how = function ? "calls" : "uses";
            for (const auto& fn : u.functions) {
                const auto& s = fn.script;
                bool hit = false, written = false;
                auto at = s.begin();
                const auto bytes = reinterpret_cast<const uint8_t*>(&target);
                while ((at = std::search(at, s.end(), bytes, bytes + 8)) != s.end()) {
                    hit = true;
                    written |= !function && !member.empty() && assigned(s, at - s.begin());
                    ++at;
                }
                if (hit) function_row(written ? "writes" : how, fn.at);
            }
            if (own && own->real)
                if (auto img = image_of(own->real))
                    for (auto f : img->callers(own->real, 300)) {
                        if (f == own->thunk) continue;
                        if (auto it = u.native.find(f); it != u.native.end()) function_row("calls", it->second);
                        else add({ { "how", "calls" }, { "title", place(f) } });
                    }
            note = std::format("Seer looked through {} Blueprint functions.", u.scripts - u.unreadable);
            if (!function) note += " C++ code that uses this cannot be seen.";
            else {
                note += " Calls made by name, as overridable events are, cannot be seen.";
                if (is_native && !own->real) note += " Seer could not tell which C++ code is behind this function, so callers written in C++ are left out.";
            }
        }
        if (u.unreadable) note += std::format(" Blueprint functions that could not be read: {}.", u.unreadable);
        return { { "ready", true }, { "rows", rows }, { "more", more }, { "code", true }, { "note", note } };
    }

    // ---- type list ----------------------------------------------------------

    // A dump takes minutes in a big game, while the dashboard, saved features and maybe
    // the game's own thread need the same lock. A dump holds it in short turns.
    class Turns
    {
    public:
        explicit Turns(UnrealEngine& e) : m_engine(e), m_lock(e.m_mutex), m_objects(e.m_objects), m_names(e.m_names) {}
        void give() { m_lock.unlock(); }
        void take()
        {
            const bool rest = std::chrono::steady_clock::now() - m_since >= std::chrono::milliseconds(40);
            // The mutex is not fair: without a pause the dump would take it straight back.
            if (rest) Sleep(2);
            m_lock.lock();
            if (rest) m_since = std::chrono::steady_clock::now();
            if (!m_engine.ready() || m_engine.m_objects != m_objects || m_engine.m_names != m_names)
                throw std::runtime_error("Unreal changed while the dump ran. Dump again.");
        }
        // Between two steps. Objects read before this may be gone afterwards: check alive().
        void breathe()
        {
            if (std::chrono::steady_clock::now() - m_since < std::chrono::milliseconds(40)) return;
            give();
            take();
        }

    private:
        UnrealEngine& m_engine;
        std::unique_lock<std::recursive_mutex> m_lock;
        const uintptr_t m_objects, m_names;
        std::chrono::steady_clock::time_point m_since = std::chrono::steady_clock::now();
    };

    // registered_object without counting the table: cheap enough for every object.
    bool alive(uintptr_t o) const { return o && object_at_from(m_objects, val_at<int32_t>(o + m_l.index, -1)) == o; }

    bool types(const types::Sink& sink) override
    {
        Turns turns(*this);
        if (!ready()) return false;
        retry_properties();
        build_index();
        const auto inventory = all_objects();
        const std::unordered_set<uintptr_t> live(inventory.begin(), inventory.end());
        std::vector<std::string> missing;
        const Layout x = dump_layout(turns, inventory, missing);
        const bool flagged = validated_properties && m_l.property_flags >= 0;
        const auto modules = scan::modules();

        TypeNames names;
        std::vector<std::pair<uintptr_t, std::string>> order;  // with the engine's name, to see it is still there
        std::unordered_set<std::string> taken{ "FString", "FText", "FName", "FScriptDelegate", "FMulticastScriptDelegate", "FMulticastSparseDelegate" };
        for (auto o : inventory) {
            turns.breathe();
            if (!alive(o)) continue;
            const auto kind = name_of(class_of(o));
            const bool record = kind == "ScriptStruct" || kind == "UserDefinedStruct";
            const bool enumeration = kind == "Enum" || kind == "UserDefinedEnum";
            if (!record && !enumeration && !is_class(o)) continue;
            const auto raw = name_of(o);
            if (raw.empty() || raw.starts_with("Default__")) continue;
            auto id = identifier(raw);
            if (enumeration) {
                const bool prefixed = id.size() > 1 && id[0] == 'E' && ((id[1] >= 'A' && id[1] <= 'Z') || id[1] == '_');
                if (!prefixed) id = "E" + id;
            } else id = (record ? "F" : derives(o, "Actor") ? "A" : "U") + id;
            names[o] = unreal_sdk::unique(taken, id);
            order.emplace_back(o, raw);
        }
        Resolver r{ names, property_payload(inventory, live), {} };
        // Enums last: their width comes from the fields that hold them.
        std::stable_partition(order.begin(), order.end(), [&](const auto& o) { return !names[o.first].starts_with('E'); });
        turns.give();

        for (const auto& [o, raw] : order) {
            turns.take();
            if (!alive(o) || name_of(o) != raw) {
                turns.give();
                continue;
            }
            types::Type t;
            const auto& id = names[o];
            t.name = id;
            t.path = path_of(o);
            uintptr_t package = o;
            for (int i = 0; i < 16 && outer_of(package); i++) package = outer_of(package);
            t.module = name_of(package);
            if (auto at = t.module.rfind('/'); at != std::string::npos) t.module = t.module.substr(at + 1);
            if (raw != id) t.extra["name"] = raw;
            try {
                if (id.starts_with('E')) describe_enum(o, r, t);
                else describe_record(o, x, r, flagged, modules, t);
            } catch (const std::exception& e) {
                t.notes.push_back(std::string("Could not be read completely: ") + e.what());
            }
            turns.give();
            sink(t);
        }
        return true;
    }

    json dump_facts() override
    {
        Turns turns(*this);
        if (!ready()) return { { "missing", { "Unreal is not ready: GObjects or GNames were not found." } } };
        retry_properties();
        build_index();
        const auto inventory = all_objects();
        std::vector<std::string> missing;
        Layout x = dump_layout(turns, inventory, missing);
        json out = { { "pointer_size", P } };
        if (const auto version = self::unreal_build_version(); !version.empty()) out["engine_version"] = version;
        else missing.push_back("The engine version is not in the game's files.");

        const auto exe = scan::module();
        const auto image = exe ? Image::open(*exe) : nullptr;
        auto rva = [&](const char* key, uintptr_t at) {
            if (image && image->contains(at)) out[key] = image->rva(at);
            else missing.push_back(std::string(key) + " is not inside the game's program file.");
        };
        if (exe) out["module"] = exe->name, out["image_base"] = exe->base;
        rva("GObjects", m_objects);
        std::unordered_set<uintptr_t> worlds;
        for (auto o : inventory) {
            turns.breathe();
            if (alive(o) && name_of(class_of(o)) == "World" && !name_of(o).starts_with("Default__")) worlds.insert(o);
        }
        const bool chunked_names = m_l.names == Names::Chunked;
        const uintptr_t names_at = m_names;
        const json anchor = m_world;

        // Searching the program's data and code needs nothing of the engine's, and takes the longest.
        turns.give();
        std::string why = "the program file could not be read.";
        if (!chunked_names) rva("GNames", names_at);
        else if (const auto slot = image ? pointer_slot(*image, { names_at }, why) : 0) rva("GNames", slot);
        else missing.push_back("GNames was not found: " + why);
        if (const auto slot = image ? find_world(*image, anchor, worlds, why) : 0) rva("GWorld", slot);
        else missing.push_back("GWorld was not found: " + why);
        turns.take();

        const auto index = call_index();
        const uintptr_t event = index < 0 || inventory.empty() ? 0 : ptr_at(ptr_at(inventory[0]) + index * P);
        if (event && image && image->contains(event)) out["ProcessEvent"] = { { "index", index }, { "rva", image->rva(event) } };
        else missing.push_back("ProcessEvent was not found.");

        const bool ffield = m_l.props == Props::FField, pool = m_l.names == Names::Pool, chunked = m_l.objects == Objects::Chunked;
        json layout = { { "layout", m_l.name }, { "names", pool ? "pool" : m_l.names == Names::Chunked ? "chunked" : "array" },
                        { "objects", chunked ? "chunked" : m_l.objects == Objects::Flat ? "flat" : "array" }, { "properties", ffield ? "FField" : "UProperty" } };
        if (m_l.names == Names::Chunked) layout["GNamesIsPointer"] = true;
        // A container keeps its element where an object property keeps its class, unless measured.
        for (auto* at : { &x.array_inner, &x.map_key, &x.set_element })
            if (*at < 0) *at = x.obj_class;
        for (const auto& k : layout_keys(x)) {
            const std::string_view key = k.key;
            if ((*k.v < 0 && key != "FName.Number") || key == "UObject.ProcessEvent") continue;
            if (!ffield && (key.starts_with("FField") || key == "UStruct.ChildProperties")) continue;
            if (!pool && key.starts_with("FNamePool")) continue;
            if (pool && key == "FNameEntry.Name") continue;
            if (m_l.names != Names::Chunked && key == "TNameEntryArray.ChunkSize") continue;
            if (!chunked && (key == "FUObjectArray.Objects" || key == "FUObjectArray.Max" || key == "FUObjectArray.Num" || key == "FUObjectArray.ChunkSize")) continue;
            if (!validated_properties && key.find("Property.") != std::string_view::npos) continue;
            layout[k.key] = *k.v;
        }
        out["layout"] = std::move(layout);
        out["missing"] = missing;
        return out;
    }

    using TypeNames = std::unordered_map<uintptr_t, std::string>;
    struct Resolver
    {
        const TypeNames& names;
        int64_t payload;
        std::unordered_map<uintptr_t, int32_t> enum_sizes;  // from the fields that hold them
    };

    static std::string identifier(const std::string& raw)
    {
        auto id = unreal_sdk::identifier(raw);
        return id[0] >= '0' && id[0] <= '9' ? "_" + id : id;
    }

    bool derives(uintptr_t c, const char* base)
    {
        Walk bases;
        for (uintptr_t s = c; bases.visit(s); s = super_of(s))
            if (name_of(s) == base) return true;
        return false;
    }

    std::string kind_of(uintptr_t p) { return m_l.props == Props::UProperty ? name_of(class_of(p)) : field_kind(p); }

    // The C++ type of a property, with the parts a writer needs by name in extra.
    std::string type_text(uintptr_t p, const std::string& kind, Resolver& r, json& extra, int depth = 0)
    {
        static const std::map<std::string, std::string> plain{
            { "IntProperty", "int32" }, { "Int8Property", "int8" }, { "Int16Property", "int16" }, { "Int64Property", "int64" },
            { "UInt16Property", "uint16" }, { "UInt32Property", "uint32" }, { "UInt64Property", "uint64" }, { "FloatProperty", "float" },
            { "DoubleProperty", "double" }, { "BoolProperty", "bool" }, { "NameProperty", "FName" }, { "StrProperty", "FString" },
            { "TextProperty", "FText" }, { "DelegateProperty", "FScriptDelegate" }, { "MulticastDelegateProperty", "FMulticastScriptDelegate" },
            { "MulticastInlineDelegateProperty", "FMulticastScriptDelegate" }, { "MulticastSparseDelegateProperty", "FMulticastSparseDelegate" },
            { "FieldPathProperty", "TFieldPath<FProperty>" } };
        static const std::map<std::string, std::string> wrappers{
            { "WeakObjectProperty", "TWeakObjectPtr" }, { "LazyObjectProperty", "TLazyObjectPtr" }, { "SoftObjectProperty", "TSoftObjectPtr" },
            { "AssetObjectProperty", "TSoftObjectPtr" }, { "InterfaceProperty", "TScriptInterface" },
            { "ClassProperty", "TSubclassOf" }, { "SoftClassProperty", "TSoftClassPtr" }, { "AssetClassProperty", "TSoftClassPtr" } };
        extra["property"] = kind;
        if (auto it = plain.find(kind); it != plain.end()) return it->second;

        // The type a pointer inside the property leads to, if it is of the right sort.
        auto target = [&](int64_t at, const char* key, std::string_view prefixes) -> std::string {
            const auto it = r.names.find(ptr_at(p + at));
            if (it == r.names.end() || prefixes.find(it->second[0]) == std::string_view::npos) return "";
            extra[key] = it->second;
            return it->second;
        };
        auto held_enum = [&](int64_t at) {
            auto e = target(at, "enum", "E");
            if (!e.empty()) r.enum_sizes.try_emplace(ptr_at(p + at), val_at<int32_t>(p + m_l.elem_size));
            return e;
        };
        auto part = [&](const char* key, int64_t at) -> std::string {
            const uintptr_t q = ptr_at(p + at);
            if (!q || q == p || depth >= 6) return "Unresolved";
            if (m_l.props == Props::UProperty && (!registered_object(q) || outer_of(q) != p)) return "Unresolved";
            const auto k = kind_of(q);
            if (!k.ends_with("Property")) return "Unresolved";
            json inner;
            auto text = type_text(q, k, r, inner, depth + 1);
            inner["size"] = val_at<int32_t>(q + m_l.elem_size);
            extra[key] = std::move(inner);
            return text;
        };
        auto known = [](const std::string& s) { return s.empty() ? std::string("Unresolved") : s; };

        if (kind == "ByteProperty") {
            const auto e = held_enum(r.payload);
            return e.empty() ? "uint8" : "TEnumAsByte<" + e + ">";
        }
        if (kind == "EnumProperty") {
            part("inner", r.payload);  // the number that holds it
            return known(held_enum(r.payload + P));
        }
        if (kind == "StructProperty") return known(target(r.payload, "struct", "F"));
        if (kind == "ObjectProperty" || kind == "ComponentProperty") {
            const auto c = target(r.payload, "class", "UA");
            return c.empty() ? "Unresolved" : c + "*";
        }
        if (auto it = wrappers.find(kind); it != wrappers.end()) {
            const bool meta = it->second == "TSubclassOf" || it->second == "TSoftClassPtr";  // the second class pointer
            auto c = target(r.payload + (meta ? P : 0), "class", "UA");
            if (c.empty()) return kind == "ClassProperty" ? "UClass*" : it->second + "<Unresolved>";
            if (kind == "InterfaceProperty") c[0] = 'I';
            return it->second + "<" + c + ">";
        }
        const int64_t first = element_at(p, r.payload);
        if (kind == "ArrayProperty") return "TArray<" + part("inner", first) + ">";
        if (kind == "SetProperty") return "TSet<" + part("inner", first) + ">";
        if (kind == "OptionalProperty") return "TOptional<" + part("inner", first) + ">";
        if (kind == "MapProperty") {
            const auto key = part("key", first);
            return "TMap<" + key + ", " + part("value", first + P) + ">";
        }
        return kind;
    }

    // The bit of a bool that shares its byte, or 0 for a plain one.
    uint32_t bool_mask(const Prop& p) const
    {
        return p.type == "BoolProperty" && m_l.bool_bytes >= 0 && p.byte_mask != 0xFF && p.byte_offset < p.size ? p.byte_mask : 0;
    }

    void describe_enum(uintptr_t e, const Resolver& r, types::Type& t)
    {
        t.kind = "enum";
        const auto values = enum_values(e);
        if (values.empty()) t.notes.push_back("The values could not be read.");
        int64_t low = 0, high = 0;
        for (auto& [full, v] : values) {
            const auto at = full.rfind("::");
            t.values.push_back({ at == std::string::npos ? full : full.substr(at + 2), v });
            low = std::min(low, v), high = std::max(high, v);
        }
        const auto used = r.enum_sizes.find(e);
        int bytes = used != r.enum_sizes.end() ? used->second : low < INT32_MIN || high > INT32_MAX ? 8 : low < 0 || high > 255 ? 4 : 1;
        if (bytes != 2 && bytes != 4 && bytes != 8) bytes = 1;
        t.size = t.align = bytes;
        t.underlying = std::format("{}int{}", low < 0 ? "" : "u", bytes * 8);
    }

    void describe_record(uintptr_t o, const Layout& x, Resolver& r, bool flagged, const std::vector<scan::Module>& modules, types::Type& t)
    {
        t.kind = is_class(o) ? "class" : "struct";
        if (auto it = r.names.find(super_of(o)); it != r.names.end()) t.base = it->second;
        if (const auto size = val_at<int32_t>(o + m_l.props_size, -1); size >= 0 && size <= 16 * 1024 * 1024) t.size = size;
        if (x.min_align >= 0)
            if (const auto align = val_at<uint32_t>(o + x.min_align); align <= 256 && std::has_single_bit(align)) t.align = align;

        std::unordered_set<std::string> used;
        for (const auto& p : props_of(o, true)) {  // declaration order, which .usmap keeps
            types::Field f;
            f.type = type_text(p.addr, p.type, r, f.extra);
            f.name = unreal_sdk::unique(used, identifier(p.name));
            if (f.name != p.name) f.extra["name"] = p.name;
            f.offset = p.offset, f.size = p.size, f.count = p.dim;
            f.mask = bool_mask(p);
            if (f.mask && p.byte_offset) f.extra["byte"] = p.byte_offset;
            if (flagged) f.extra["flags"] = val_at<uint64_t>(p.addr + m_l.property_flags);
            t.fields.push_back(std::move(f));
        }

        used.clear();
        for (auto fn : funcs_of(o, true)) {
            types::Method m;
            const auto raw = name_of(fn);
            m.name = unreal_sdk::unique(used, identifier(raw));
            if (m.name != raw) m.extra["name"] = raw;
            if (x.func_flags >= 0) {
                const auto flags = val_at<uint32_t>(fn + x.func_flags);
                m.extra["flags"] = flags;
                m.flags = flag_words(flags);
                m.is_static = flags & 0x2000;
                m.access = flags & 0x20000 ? "public" : flags & 0x80000 ? "protected" : flags & 0x40000 ? "private" : "";
                const uintptr_t code = x.func >= 0 && (flags & 0x400) ? ptr_at(fn + x.func) : 0;
                for (const auto& module : modules)
                    if (code >= module.base && code - module.base < module.size && (t.native.empty() || t.native == module.name))
                        t.native = module.name, m.rva = code - module.base;
            }
            if (const auto size = val_at<int32_t>(fn + m_l.props_size, -1); size >= 0 && size <= 0xFFFF)
                m.extra["params_size"] = x.parms_size >= 0 ? val_at<uint16_t>(fn + x.parms_size) : size;
            if (flagged) {
                m.ret = "void";
                std::unordered_set<std::string> params;
                for (const auto& p : params_of(fn)) {
                    types::Param a;
                    a.type = type_text(p.addr, p.type, r, a.extra);
                    a.name = unreal_sdk::unique(params, identifier(p.name));
                    if (a.name != p.name) a.extra["name"] = p.name;
                    a.offset = p.offset, a.size = int64_t(p.size) * p.dim;
                    if (p.dim > 1) a.extra["count"] = p.dim;
                    if (const auto mask = bool_mask(p)) a.extra["mask"] = mask, a.extra["byte"] = p.byte_offset;
                    a.returns = p.flags & 0x400;
                    a.out = !a.returns && (p.flags & 0x100) && !(p.flags & 0x2);  // a const reference is not written
                    a.extra["flags"] = p.flags;
                    if (a.returns) m.ret = a.type;
                    m.params.push_back(std::move(a));
                }
            }
            t.methods.push_back(std::move(m));
        }
        if (!flagged && !t.methods.empty()) t.notes.push_back("Parameters are left out: Seer could not read how this game marks them.");
    }

    std::vector<std::string> flag_words(uint32_t flags) const
    {
        struct Word { uint32_t bit; const char* name; };
        static const Word modern[] = {
            { 0x400, "Native" }, { 0x1, "Final" }, { 0x2000, "Static" }, { 0x200, "Exec" }, { 0x800, "Event" },
            { 0x4000000, "BlueprintCallable" }, { 0x8000000, "BlueprintEvent" }, { 0x10000000, "BlueprintPure" },
            { 0x4, "BlueprintAuthorityOnly" }, { 0x8, "BlueprintCosmetic" }, { 0x40000000, "Const" }, { 0x400000, "HasOutParms" },
            { 0x800000, "HasDefaults" }, { 0x40, "Net" }, { 0x80, "NetReliable" }, { 0x4000, "NetMulticast" }, { 0x200000, "NetServer" },
            { 0x1000000, "NetClient" }, { 0x20000, "Public" }, { 0x40000, "Private" }, { 0x80000, "Protected" } };
        static const Word ue3[] = {
            { 0x400, "Native" }, { 0x1, "Final" }, { 0x2000, "Static" }, { 0x200, "Exec" }, { 0x800, "Event" }, { 0x8000, "Const" },
            { 0x400000, "HasOutParms" }, { 0x40, "Net" }, { 0x80, "NetReliable" }, { 0x200000, "NetServer" }, { 0x1000000, "NetClient" },
            { 0x20000, "Public" }, { 0x40000, "Private" }, { 0x80000, "Protected" } };
        std::vector<std::string> out;
        auto add = [&](const auto& words) {
            for (const auto& w : words)
                if (flags & w.bit) out.push_back(w.name);
        };
        if (m_l.name == "ue3") add(ue3);
        else add(modern);
        return out;
    }

    // The offsets only dumps need, measured on a copy so the Explorer keeps its layout.
    // Each is checked against many objects. What does not fit stays -1 and gets a sentence.
    Layout dump_layout(Turns& turns, const std::vector<uintptr_t>& inventory, std::vector<std::string>& missing)
    {
        Layout x = m_l;
        std::vector<uintptr_t> functions, classes;
        std::map<std::string, uintptr_t> core;  // the engine's own classes and structs by name
        for (auto o : inventory) {
            turns.breathe();
            if (!alive(o)) continue;
            const auto kind = name_of(class_of(o));
            if (kind != "Function" && kind != "Class" && kind != "ScriptStruct") continue;
            const auto name = name_of(o);
            if (name.starts_with("Default__")) continue;  // Default__Function has no code or flags
            if (kind == "Function") {
                functions.push_back(o);
                continue;
            }
            if (kind == "Class") classes.push_back(o);
            const auto package = name_of(outer_of(o));
            if (package.ends_with("/CoreUObject") || (name == "Actor" && package.ends_with("/Engine"))) core.emplace(name, o);
        }
        if (functions.size() > 2000) functions.resize(2000);
        // A turn between two steps, then only what is still there.
        auto step = [&] {
            turns.breathe();
            std::erase_if(functions, [&](uintptr_t o) { return !alive(o); });
            std::erase_if(classes, [&](uintptr_t o) { return !alive(o); });
            std::erase_if(core, [&](const auto& o) { return !alive(o.second); });
        };

        if (x.name != "ue3") {  // never guessed there: mod_offsets.json can still set them
            step();
            if (x.func < 0) x.func = find_func(x, functions);
            step();
            if (x.func >= 0 && x.func_flags < 0) x.func_flags = find_func_flags(x, functions);
            else if (x.func >= 0 && !fits_flags(x, functions, x.func_flags)) x.func = -1;
            step();
            measure_frames(turns, x, functions);
            step();
            measure_classes(x, classes, core);
        }
        apply_overrides(x, m_dump_offsets);
        if (x.func_flags < 0) missing.push_back("Function flags were not found, so functions have no flags or native addresses.");
        else if (x.func < 0) missing.push_back("Native function addresses were not found.");
        if (x.num_parms < 0 || x.parms_size < 0 || x.return_offset < 0) missing.push_back("Some UFunction parameter counts could not be verified.");
        if (!validated_properties || x.property_flags < 0) missing.push_back("Property flags were not found, so parameters are left out.");
        if (x.enum_names < 0) missing.push_back("Enum values could not be read.");
        if (x.default_object < 0) missing.push_back("The class default object offset could not be verified.");
        if (x.cast_flags < 0) missing.push_back("Class cast flags could not be verified.");
        if (x.min_align < 0) missing.push_back("Struct alignment could not be verified.");
        return x;
    }

    // NumParms, ParmsSize and ReturnValueOffset, compared with each function's own parameters.
    void measure_frames(Turns& turns, Layout& x, const std::vector<uintptr_t>& functions)
    {
        if (!validated_properties || x.func_flags < 0 || x.property_flags < 0) return;
        struct Frame { uintptr_t f; int num, size, returns; };
        std::vector<Frame> frames;
        std::set<int> counts;
        for (auto f : functions) {
            turns.breathe();
            if (!alive(f)) continue;
            Frame frame{ f, 0, 0, 0xFFFF };
            for (const auto& p : params_of(f)) {
                frame.num++;
                frame.size = std::max(frame.size, p.offset + p.size * p.dim);
                if (p.flags & 0x400) frame.returns = p.offset;
            }
            counts.insert(frame.num);
            frames.push_back(frame);
            if (frames.size() == 256) break;
        }
        if (frames.size() < 8 || counts.size() < 3) return;
        // A real game can have a few functions that were never linked, so one place may miss
        // one in a hundred. ReturnValueOffset is 0xFFFF for most, so the returning ones count too.
        const size_t returning = std::count_if(frames.begin(), frames.end(), [](const Frame& f) { return f.returns != 0xFFFF; });
        auto only = [&](const char* what, auto&& matches) {
            int64_t found = -1, nearest = -1;
            size_t least = frames.size();
            for (int64_t at = x.func_flags + 4; at <= x.func_flags + 0x20; at++) {
                size_t bad = 0, lost = 0;
                for (const auto& f : frames)
                    if (!matches(f, f.f + at)) bad++, lost += f.returns != 0xFFFF;
                if (bad < least) least = bad, nearest = at;
                if (bad > 1 + frames.size() / 100 || lost * 10 > returning) continue;
                if (found >= 0) return int64_t(-1);
                found = at;
            }
            if (least) log::info("Unreal", "UFunction.{}: offset 0x{:X} fits {} of {} functions{}", what, nearest, frames.size() - least,
                                 frames.size(), found < 0 ? ", so it is left out" : "");
            return found;
        };
        x.num_parms = only("NumParms", [](const Frame& f, uintptr_t at) { return val_at<uint8_t>(at, 0xEE) == f.num; });
        x.parms_size = only("ParmsSize", [](const Frame& f, uintptr_t at) { return val_at<uint16_t>(at, 0xEEEE) == f.size; });
        x.return_offset = only("ReturnValueOffset", [](const Frame& f, uintptr_t at) { return val_at<uint16_t>(at, 0xEEEE) == f.returns; });
    }

    void measure_classes(Layout& x, const std::vector<uintptr_t>& classes, const std::map<std::string, uintptr_t>& core)
    {
        auto get = [&](const char* name) { auto it = core.find(name); return it == core.end() ? uintptr_t(0) : it->second; };

        // Every class's default object is of that class and named after it.
        std::vector<std::pair<uintptr_t, std::string>> some;
        for (auto c : classes) {
            some.emplace_back(c, "Default__" + name_of(c));
            if (some.size() == 128) break;
        }
        for (int64_t at = x.props_size + P; at <= 0x300 && x.default_object < 0; at += P) {
            size_t good = 0, bad = 0;
            for (const auto& [c, expected] : some) {
                const uintptr_t d = ptr_at(c + at);
                if (!d) continue;
                if (class_of(d) == c && name_of(d) == expected) good++;
                else if (++bad) break;
            }
            if (good >= 2 && !bad) x.default_object = at;
        }

        // EClassCastFlags of classes every game has. The bits have not moved since UE4.
        const std::pair<uintptr_t, uint64_t> casts[] = {
            { get("Class"), 0x29 }, { get("ScriptStruct"), 0x19 }, { get("Function"), 0x80009 },
            { get("Package"), 0x400000000 }, { get("Actor"), 0x1000000000 } };
        const uintptr_t object = get("Object");
        if (object && std::all_of(std::begin(casts), std::end(casts), [](auto& c) { return c.first != 0; }))
            for (int64_t at = x.props_size + P; at <= 0x200 && x.cast_flags < 0; at += 8)
                if (val_at<uint64_t>(object + at, ~0ull) == 0 &&
                    std::all_of(std::begin(casts), std::end(casts), [&](auto& c) { return (val_at<uint64_t>(c.first + at) & c.second) == c.second; }))
                    x.cast_flags = at;

        // MinAlignment follows PropertiesSize. FGuid is four ints and AActor holds pointers.
        // UObject itself has no properties, which older engines record as 1.
        const uintptr_t guid = get("Guid");
        const int64_t at = x.props_size + 4;
        const uintptr_t actor = get("Actor");
        if (guid && actor && val_at<int32_t>(guid + at) == 4 && val_at<int32_t>(actor + at) == int32_t(P) &&
            std::all_of(some.begin(), some.end(), [&](auto& c) {
                const auto v = val_at<uint32_t>(c.first + at);
                return v <= 256 && std::has_single_bit(v);
            }))
            x.min_align = at;
    }

    // The writable slot of the program file that holds one of these pointers and that the
    // code uses, when the code makes that clear. 0 and a reason when it does not.
    uintptr_t pointer_slot(const Image& image, const std::unordered_set<uintptr_t>& values, std::string& why)
    {
        std::vector<uintptr_t> slots, page(0x1000 / P);
        for (const auto& range : image.data())
            for (uintptr_t a = range.begin; a < range.end && slots.size() <= 64;) {
                const uintptr_t next = std::min<uintptr_t>((a | 0xFFF) + 1, range.end);
                if (mem::read(a, page.data(), next - a))
                    for (size_t i = 0; i < (next - a) / P; i++)
                        if (values.contains(page[i])) slots.push_back(a + i * P);
                a = next;
            }
        if (slots.empty()) { why = "no pointer to it is in the program's data."; return 0; }
        if (slots.size() > 64) { why = "too many pointers could be it."; return 0; }
        uintptr_t best = 0;
        size_t most = 0, second = 0;
        for (auto slot : slots) {
            const auto refs = image.code_refs(slot, 256).size();
            if (refs > most) second = most, most = refs, best = slot;
            else second = std::max(second, refs);
        }
        if (!most) { why = "the game's code uses none of the pointers to it."; return 0; }
        if (second && most < second * 4) { why = "several pointers could be it and the code does not tell them apart."; return 0; }
        return best;
    }

    uintptr_t find_world(const Image& image, const json& anchor, const std::unordered_set<uintptr_t>& worlds, std::string& why)
    {
        if (anchor.is_object()) {
            const auto t = targets::resolve_def("unreal", "GWorld", anchor);
            if (t.address) return t.address;
            why = "its anchor in mod_offsets.json does not match.";
            return 0;
        }
        if (worlds.empty()) { why = "no World is loaded."; return 0; }
        return pointer_slot(image, worlds, why);
    }

    // ---- user features ------------------------------------------------------
    // ref: {"engine":"unreal","class":"MyCharacter","property":"Health","object":"optional name"}

    json discover(const json&) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return self::discover_rank({}, 0);
        retry_properties();
        auto result = discover_classes();
        if (!validated_properties) return result;
        json items = json::array();
        for (const auto& [cls, name, viewport] : player_roots()) {
            // Follow the engine's player list so a menu camera or an NPC cannot win a class search.
            const std::string prefix = viewport ? "GameInstance.LocalPlayers[0].PlayerController." : "GamePlayers[0].Actor.";
            for (auto leaf : { "PlayerCameraManager.CameraCache.POV.FOV", "DesiredFOV", "CustomTimeDilation",
                               "Pawn.Health", "Pawn.MaxHealth", "Pawn.HealthMax", "Pawn.Stamina", "Pawn.Mana",
                               "Pawn.CharacterMovement.MaxWalkSpeed", "Pawn.CharacterMovement.JumpZVelocity",
                               "Pawn.GroundSpeed", "Pawn.JumpZ", "PlayerState.Score" }) {
                auto path = prefix + leaf;
                json ref = {{"class",name},{"property",path}};
                auto [owner, prop] = resolve_ref(ref);
                if (!owner || !prop || !editable(*prop) || !read_prop(owner, *prop).is_number()) continue;
                items.push_back({{"category","localPlayer"},{"owner",name},{"member",path},{"label",leaf},
                                 {"kind","field"},{"type",prop->type},{"action",false},{"score",100},
                                 {"usable",true},{"reason",""},{"params",json::array()},{"target",name_of(owner)},
                                 {"classId",obj_id(cls)},{"live",true},{"ref",ref}});
            }
            // Search reflected player-owned fields too. Use the same resolver as saved features.
            // UE4 games often keep money and the party on the game instance.
            std::vector<std::pair<std::string, int>> pending{{prefix.substr(0, prefix.size() - 1), 0}};
            if (viewport) pending.emplace_back("GameInstance", 0);
            std::unordered_set<uintptr_t> visited;
            std::unordered_set<std::string> paths;
            for (const auto& row : items) paths.insert(row.value("member", ""));
            int budget = 1500;
            for (size_t i = 0; i < pending.size() && budget > 0 && items.size() < 48; ++i) {
                auto [branch, level] = pending[i];
                auto [parent, edge] = resolve_ref({{"class",name},{"property",branch}});
                if (!parent || !edge || edge->type != "ObjectProperty" || edge->size != P) continue;
                auto target = ptr_at(parent + edge->offset);
                if (!registered_object(target) || !visited.insert(target).second) continue;
                // Plain values, and the values in stat structs.
                std::vector<std::pair<std::string, Prop>> members;
                for (const auto& child : props_of(class_of(target))) {
                    if (--budget <= 0) break;
                    const bool holds_state = matches(child.name, {"pawn","playerstate","character","movement","stat","attribute",
                        "inventory","weapon","health","combat","ability","param","status","wallet"});
                    if (child.type == "ObjectProperty" && level < 4 && pending.size() < 32 && holds_state)
                        pending.emplace_back(branch + "." + child.name, level + 1);
                    else if (child.type == "StructProperty" && holds_state)
                        for (const auto& member : props_of(ptr_at(child.addr + m_l.obj_class), true))
                            members.emplace_back(branch + "." + child.name + "." + member.name, member);
                    else members.emplace_back(branch + "." + child.name, child);
                }
                for (const auto& [path, member] : members) {
                    if (items.size() >= 48) break;
                    if (!is_stat(member.name) || !paths.insert(path).second) continue;
                    json ref = {{"class",name},{"property",path}};
                    auto [owner, field] = resolve_ref(ref);
                    if (owner != target || !field || field->addr != member.addr || !editable(*field) || !read_prop(owner, *field).is_number()) continue;
                    items.push_back({{"category","localPlayer"},{"owner",name},{"member",path},{"label",member.name},
                                     {"kind","field"},{"type",field->type},{"action",false},{"score",90},
                                     {"usable",true},{"reason",""},{"params",json::array()},{"target",name_of(owner)},
                                     {"classId",obj_id(cls)},{"live",true},{"ref",ref}});
                }
            }
        }
        if (!items.empty()) {
            auto& categories = result["categories"];
            json group = {{"id","localPlayer"},{"label","Local player"},{"hint","Live values from the first local player."},{"items",items}};
            categories.insert(categories.begin(), group);
            result["note"] = "Local player values were checked in the running game. Other suggestions are based on names.";
        }
        return result;
    }

    struct Root
    {
        uintptr_t cls;
        std::string name;
        bool viewport;
    };

    // The engine and viewport objects the player list hangs from, one per class.
    std::vector<Root> player_roots()
    {
        std::vector<Root> out;
        std::unordered_set<std::string> seen;
        for (auto o : all_objects()) {
            auto cls = class_of(o);
            auto name = name_of(cls);
            if (!name.ends_with("ViewportClient") && !name.ends_with("Engine")) continue;
            const bool viewport = engine_class(cls, "GameViewportClient");
            if (!viewport && !engine_class(cls, "GameEngine")) continue;
            if (name_of(o).starts_with("Default__") || is_template(o) || !registered_object(o) || !seen.insert(name).second) continue;
            out.push_back({ cls, name, viewport });
            if (out.size() >= 4) break;
        }
        return out;
    }

    // The first local player's own objects. They win when several objects share a class.
    std::vector<uintptr_t> local_objects()
    {
        std::vector<uintptr_t> out;
        if (!validated_properties || finding_local) return out;
        finding_local = true;  // resolve_ref looks up the root through find_object
        for (const auto& root : player_roots()) {
            const std::string controller = root.viewport ? "GameInstance.LocalPlayers[0].PlayerController" : "GamePlayers[0].Actor";
            for (auto* branch : { "", ".Pawn", ".PlayerState", ".Pawn.CharacterMovement", ".PlayerCameraManager", ".CheatManager" }) {
                auto [parent, edge] = resolve_ref({ { "class", root.name }, { "property", controller + branch } });
                if (!parent || !edge || edge->type != "ObjectProperty" || edge->size != P) continue;
                if (auto o = ptr_at(parent + edge->offset); registered_object(o)) out.push_back(o);
            }
        }
        finding_local = false;
        return out;
    }

    // Discover's candidates: what the game's own classes declare, Blueprints included.
    // One pass over the object table, then one over each game class's members, so the
    // cost grows with objects plus members. Nothing is called.
    json discover_classes()
    {
        if (partial_lists()) build_index();
        std::vector<uintptr_t> classes, instance_classes;
        // The object find_object returns for each class name, so a row's ref leads back to it.
        std::unordered_map<std::string, uintptr_t> first;
        std::unordered_set<uintptr_t> counted;
        std::unordered_map<uintptr_t, uintptr_t> defaults;  // static functions can run on these
        for (auto o : all_objects()) {
            if (is_class(o)) {
                classes.push_back(o);
                continue;
            }
            const auto cls = class_of(o);
            if (cls && name_of(o).starts_with("Default__")) defaults.emplace(cls, o);
            if (!cls || counted.contains(cls) || name_of(o).starts_with("Default__") || is_template(o)) continue;
            counted.insert(cls);
            if (first.emplace(name_of(cls), o).second) instance_classes.push_back(cls);
        }
        // For each class, a live object of it or of a subclass. A player's wins.
        std::unordered_map<uintptr_t, uintptr_t> live;
        std::unordered_set<uintptr_t> players;
        for (auto o : local_objects()) {
            const auto cls = class_of(o);
            first[name_of(cls)] = o;
            Walk bases;
            for (auto s = cls; bases.visit(s); s = super_of(s))
                if (players.insert(s).second) live[s] = o;
        }
        for (auto cls : instance_classes) {
            const auto name = name_of(cls);
            const auto lower = util::lower(name);
            const bool player = lower.find("player") != std::string::npos || lower.find("hero") != std::string::npos;
            Walk bases;
            for (auto s = cls; bases.visit(s); s = super_of(s)) {
                if (player && players.insert(s).second) live[s] = first[name];
                else live.emplace(s, first[name]);
            }
        }

        // The engine members games really keep their state in.
        static const std::unordered_map<std::string, std::unordered_set<std::string>> engine_members{
            { "CharacterMovementComponent", { "MaxWalkSpeed", "MaxAcceleration", "JumpZVelocity", "GravityScale", "MaxFlySpeed", "MaxSwimSpeed", "bCheatFlying" } },
            { "Character", { "JumpMaxCount", "JumpMaxHoldTime" } },
            { "Pawn", { "Health", "HealthMax", "GroundSpeed", "AirSpeed", "JumpZ", "MaxJumpHeight" } },
            { "WorldInfo", { "TimeDilation" } },
            { "CheatManager", { "God", "Fly", "Ghost", "Walk", "Slomo" } } };
        static const std::unordered_set<std::string> not_state{ "UserWidget", "Widget", "AnimInstance", "AnimNotify", "AnimNotifyState",
            "SoundBase", "BlueprintFunctionLibrary", "DataAsset", "GFxMoviePlayer", "AnimNode", "SoundNode" };

        std::vector<self::Candidate> list;
        int scanned = 0;
        for (auto c : classes) {
            uintptr_t package = c;
            for (int i = 0; i < 16 && outer_of(package); i++) package = outer_of(package);
            const auto name = name_of(c);
            const std::unordered_set<std::string>* only = nullptr;
            if (engine_packages.contains(name_of(package))) {
                auto it = engine_members.find(name);
                if (it == engine_members.end()) continue;
                only = &it->second;
            }
            bool skip = false, cheats = false, pawn = false;
            Walk bases;
            for (auto s = c; bases.visit(s); s = super_of(s)) {
                const auto base = name_of(s);
                skip = skip || not_state.contains(base);
                cheats = cheats || base == "CheatManager";
                pawn = pawn || base == "Pawn";
            }
            if (skip) continue;
            scanned++;
            const auto found = live.find(c);
            const uintptr_t object = found == live.end() ? 0 : found->second;
            // A live object ranks higher. Camera, interface and effect classes rank lower.
            const auto lower = util::lower(name);
            // The listed engine members are the ones games really read, so they come first.
            // So do pawns, where games keep health and movement.
            int bonus = (object ? 30 : 0) + (only ? 40 : 0) + (pawn ? 20 : 0), looks = 0;
            for (auto* w : { "camera", "anim", "hud", "umg", "widget", "effect", "voice", "sound", "matinee", "debug" })
                if (lower.find(w) != std::string::npos) looks = -30;
            const auto id = obj_id(c);
            for (auto& p : props_of(c, true)) {
                if (only && !only->contains(p.name)) continue;
                if (p.type != "BoolProperty" && (prim(p.type).empty() || prim(p.type) == "ptr")) continue;
                const char* why = !editable(p) ? self::reason::read_only : !object ? self::reason::no_object : "";
                json how = { { "usable", !*why }, { "reason", why }, { "params", json::array() }, { "target", object ? name_of(object) : "" } };
                if (!*why) how["instance"] = obj_id(object);
                list.push_back({ name, id, { { "name", p.name }, { "type", p.type }, { "offset", util::hex(p.offset) } }, false, how, bonus + looks });
            }
            for (auto f : funcs_of(c, true)) {
                const auto function = name_of(f);
                if ((only && !only->contains(function)) || engine_callback(function)) continue;
                const bool is_static = function_flags(f) & 0x2000;
                const auto fallback = defaults.find(c);
                const uintptr_t target = object || !is_static || fallback == defaults.end() ? object : fallback->second;
                json member = { { "name", function } }, params = json::array();
                std::string why = call_index() < 0 ? self::reason::no_call : "", arg;
                if (validated_properties && m_l.property_flags >= 0) {
                    for (auto& p : params_of(f)) {
                        if (p.flags & 0x400) { member["type"] = param_type(p); continue; }
                        json input = input_of(p);
                        if (input.is_null() && why.empty()) why = self::reason::needs(param_type(p));
                        if (!input.is_null()) params.push_back(std::move(input));
                    }
                    if (params.size() > 6 && why.empty()) why = self::reason::needs("more than six values");
                    if (params.size() == 1 && params[0]["kind"] == "bool") arg = "bool";
                } else if (why.empty()) why = self::reason::needs("unknown parameters");
                if (why.empty() && !target) why = self::reason::no_object;
                member["params"] = params;
                json how = { { "usable", why.empty() }, { "reason", why }, { "params", params }, { "argType", arg },
                             { "target", is_static ? "static" : object ? name_of(object) : "" } };
                if (why.empty()) how["instance"] = obj_id(target);
                list.push_back({ name, id, member, true, how, bonus - (params.empty() ? 0 : 5), cheats });
            }
        }
        json result = self::discover_rank(list, scanned);
        result["note"] = "Found by name in the game's own classes. Rows with a value or a button have a live object right now.";

        // Refs only for the rows that made the list.
        for (auto& category : result["categories"])
            for (auto& row : category["items"]) {
                if (!row.contains("instance")) continue;
                const uintptr_t object = obj_from_id(row.value("instance", ""));
                row.erase("instance");
                const auto cls = name_of(class_of(object)), member = row.value("member", "");
                const bool method = row.value("action", false);
                // A default object is only for static calls, never for reading values later.
                if (!name_of(object).starts_with("Default__")) m_ref_cache[cls + "|"] = object;
                json ref = { { "class", cls }, { method ? "function" : "property", member } };
                if (!method) {
                    auto [owner, prop] = resolve_ref(ref);
                    const auto value = owner == object && prop && editable(*prop) ? read_prop(owner, *prop) : json();
                    if (!value.is_number() && !value.is_boolean()) {
                        row["usable"] = false, row["reason"] = self::reason::read_only;
                        continue;
                    }
                    row["value"] = value;
                }
                row["ref"] = ref;
                row["live"] = true;
            }
        return result;
    }

    // The UEnum behind an enum or byte property, or 0.
    uintptr_t enum_of(const Prop& p)
    {
        if (p.type != "EnumProperty" && p.type != "ByteProperty") return 0;
        // EnumProperty keeps its UEnum after the underlying property, ByteProperty in that place.
        const auto e = ptr_at(p.addr + m_l.obj_class + (p.type == "EnumProperty" ? P : 0));
        return e && registered_object(e) && name_of(class_of(e)).ends_with("Enum") ? e : 0;
    }

    json enum_choices(uintptr_t e)
    {
        json choices = json::array();
        for (auto& [full, value] : enum_values(e)) {
            const auto at = full.rfind("::");
            const auto name = at == std::string::npos ? full : full.substr(at + 2);
            if (!name.ends_with("MAX")) choices.push_back({ { "name", name }, { "value", value } });
        }
        return choices;
    }

    // How the dashboard asks for one parameter, or null when Seer cannot supply it.
    json input_of(const Prop& p)
    {
        if (p.dim != 1) return nullptr;
        json out = { { "name", p.name }, { "type", param_type(p) } };
        const auto t = prim(p.type);
        if (p.type == "BoolProperty" && (m_l.name != "ue3" || m_l.bool_bytes >= 0)) out["kind"] = "bool";
        else if (p.type == "StrProperty" || p.type == "NameProperty") out["kind"] = "string";
        else if (!t.empty() && t != "ptr" && p.type != "WeakObjectProperty") {
            out["kind"] = "number";
            if (p.type != "EnumProperty" && p.type != "ByteProperty") return out;
            const auto e = enum_of(p);
            if (!e) return out;
            json choices = enum_choices(e);
            if (!choices.empty()) out["kind"] = "enum", out["choices"] = choices, out["type"] = name_of(e);
        } else return nullptr;
        return out;
    }

    static bool matches(const std::string& name, std::initializer_list<const char*> words)
    {
        const auto lower = util::lower(name);
        return std::any_of(words.begin(), words.end(), [&](const char* w) { return lower.find(w) != std::string::npos; });
    }

    // Whole words, so a field called HP or MP counts and "Ship" does not.
    static bool is_stat(const std::string& name)
    {
        static const std::unordered_set<std::string> stats{ "health", "hp", "currenthp", "maxhp", "stamina", "mana", "mp", "energy",
            "speed", "jump", "ammo", "damage", "gold", "money", "coin", "coins", "armor", "shield", "score", "fov", "exp", "xp" };
        const auto words = self::words_of(name);
        return std::any_of(words.begin(), words.end(), [](auto& w) { return stats.contains(w); });
    }

    // Blueprint and engine plumbing. Calling these from outside does nothing useful or breaks state.
    static bool engine_callback(const std::string& n)
    {
        for (auto* prefix : { "ExecuteUbergraph", "K2_", "BndEvt", "InpActEvt_", "InpAxisEvt_", "OnRep_", "Receive", "UserConstructionScript" })
            if (n.starts_with(prefix)) return true;
        return n.ends_with("__DelegateSignature");
    }

    json ref_owner(const json& ref) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return "";
        auto [o, p] = resolve_ref(ref);
        return o && p ? obj_id(o) : std::string{};
    }

    json read_ref(const json& ref) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return nullptr;
        json element;
        auto [o, p] = resolve_ref(ref, &element);
        return o && p ? read_prop(o, *p) : element;
    }

    bool write_ref(const json& ref, const json& v) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return false;
        auto [o, p] = resolve_ref(ref);
        return o && p && write_prop(o, *p, v);
    }

    // ---- the world layer (UE4 and UE5) ----------------------------------------
    // Plain guarded reads of reflected members. Every offset comes from the game's own reflection.

    bool world_camera(world::Camera& c) override
    {
        bool ok = false;
        world_on_game([&] { ok = read_camera(c); });
        return ok;
    }

    json world_things(const json& groups) override
    {
        // The menu and the builder's preview may ask at once, with different groups.
        std::lock_guard one(m_world_call);
        {
            // The object table is long, so the list is made off the game's thread.
            std::lock_guard lock(m_mutex);
            if (!world_ready()) return nullptr;
            const auto want = groups.dump();
            const auto now = GetTickCount64();
            if (want != m_world_want || now - m_world_listed >= 500) {
                m_world_want = want;
                m_world_listed = now;
                list_things(groups);
            }
        }
        json out = json::array();
        double read_ms = 0;
        world_on_game([&] {
            const auto started = std::chrono::steady_clock::now();
            world::Camera cam;
            const bool seen = read_camera(cam);
            std::vector<std::pair<double, json>> nearest;
            for (auto& t : m_things) {
                if (!same(t.object, t.was)) continue;
                double pos[3];
                if (!actor_pos(t.object, pos)) continue;
                double d = 0;
                if (seen) {
                    for (int i = 0; i < 3; i++) d += (pos[i] - cam.pos[i]) * (pos[i] - cam.pos[i]);
                    const double range = t.range * 100;
                    if (range > 0 && d > range * range) continue;
                }
                json o{ { "key", t.object }, { "group", t.group }, { "pos", { pos[0], pos[1], pos[2] } }, { "height", t.height }, { "name", t.name } };
                double v = 0;
                if (read_health(t.health, v)) o["health"] = v;
                if (read_health(t.health_max, v)) o["health_max"] = v;
                nearest.emplace_back(d, std::move(o));
            }
            if (nearest.size() > 200)
                std::partial_sort(nearest.begin(), nearest.begin() + 200, nearest.end(), [](auto& a, auto& b) { return a.first < b.first; });
            for (size_t i = 0; i < nearest.size() && i < 200; i++) out.push_back(std::move(nearest[i].second));
            read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        });
        // The list is made off the game's thread, so a refresh costs the game nothing.
        return { { "things", std::move(out) }, { "cost", { { "read", read_ms }, { "refresh", 0 } } } };
    }

    json world_player() override
    {
        {
            std::lock_guard lock(m_mutex);
            if (!world_ready()) return nullptr;
        }
        json r{ { "map", "" }, { "units_per_meter", 100.0 }, { "up", { 0, 0, 1 } } };
        world_on_game([&] {
            const uintptr_t pc = controller();
            if (!pc) {
                r["note"] = "Seer cannot find the player yet. Load into a level first.";
                return;
            }
            r["map"] = name_of(outer_of(outer_of(pc)));
            double pos[3];
            if (const uintptr_t pawn = object_member(pc, "Pawn"); pawn && actor_pos(pawn, pos)) r["pos"] = { pos[0], pos[1], pos[2] };
        });
        return r;
    }

    bool world_move(const double pos[3], std::string& why) override
    {
        uintptr_t pawn = 0;
        double rot[3]{};
        world_on_game([&] {
            const uintptr_t pc = controller();
            pawn = pc ? object_member(pc, "Pawn") : 0;
            if (pc) read_three(pc, "ControlRotation", { "Pitch", "Yaw", "Roll" }, rot);
        });
        if (!pawn) {
            why = "Seer cannot find the player right now.";
            return false;
        }
        try {
            call([pawn] { return pawn; }, "K2_TeleportTo", json::array({ { pos[0], pos[1], pos[2] }, { 0.0, rot[1], 0.0 } }));
        } catch (const std::exception& e) {
            why = e.what();
            return false;
        }
        return true;
    }

    bool world_look(const double point[3], double smooth, const json&, std::string& why) override
    {
        bool ok = false;
        world_on_game([&] {
            world::Camera cam;
            const uintptr_t pc = controller();
            if (!pc || !read_camera(cam)) return;
            const auto rot = field(class_of(pc), "ControlRotation");
            if (!rot || rot->type != "StructProperty") return;
            const uintptr_t type = ptr_at(rot->addr + m_l.obj_class);
            const auto pitch = field(type, "Pitch"), yaw = field(type, "Yaw");
            if (!pitch || !yaw) return;
            const uintptr_t at = pc + rot->offset;
            double now_pitch = 0, now_yaw = 0;
            if (!number_at(at, *pitch, now_pitch) || !number_at(at, *yaw, now_yaw)) return;
            const double x = point[0] - cam.pos[0], y = point[1] - cam.pos[1], z = point[2] - cam.pos[2];
            constexpr double deg = 180 / 3.14159265358979323846;
            const auto turn = [](double a) { return a - 360 * std::floor((a + 180) / 360); };
            const double to_yaw = std::atan2(y, x) * deg, to_pitch = std::atan2(z, std::sqrt(x * x + y * y)) * deg;
            ok = write_typed(at + yaw->offset, prim(yaw->type), now_yaw + turn(to_yaw - now_yaw) / smooth) &&
                 write_typed(at + pitch->offset, prim(pitch->type), now_pitch + turn(to_pitch - now_pitch) / smooth);
        });
        if (!ok) why = "Seer cannot turn the camera in this game right now.";
        return ok;
    }

    int world_others() override
    {
        {
            std::lock_guard lock(m_mutex);
            if (!world_ready()) return -1;
        }
        int others = -1;
        world_on_game([&] {
            const uintptr_t pc = controller();
            if (!pc) return;
            const uintptr_t world = outer_of(outer_of(pc)), driver = object_member(world, "NetDriver"), state = object_member(world, "GameState");
            const bool joined = driver && object_member(driver, "ServerConnection");  // playing on someone else's server
            const auto list = state ? field(class_of(state), "PlayerArray") : std::nullopt;
            if (list && list->type == "ArrayProperty") {
                const uintptr_t data = ptr_at(state + list->offset), own = object_member(pc, "PlayerState");
                const int32_t num = val_at<int32_t>(state + list->offset + P, 0);
                others = 0;
                for (int32_t i = 0; data && i < num && i < 1024; i++) {
                    const uintptr_t player = ptr_at(data + uintptr_t(i) * P);
                    if (!player || player == own || !alive(player)) continue;
                    bool bot = false;
                    for (const char* flag : { "bIsABot", "bIsBot" })
                        if (const auto b = field(class_of(player), flag); b && b->type == "BoolProperty")
                            bot = bot || (val_at<uint8_t>(player + b->offset + b->byte_offset, 0) & b->byte_mask) != 0;
                    if (!bot) others++;
                }
            }
            if (joined) others = std::max(others, 1);
        });
        return others;
    }

    json class_bases(const json& ref) override
    {
        std::lock_guard lock(m_mutex);
        json out = json::array();
        if (!ready()) return out;
        Walk bases;
        for (uintptr_t c = super_of(find_class(ref.value("class", ""))); c && bases.visit(c) && out.size() < 64; c = super_of(c))
            out.push_back(name_of(c));
        return out;
    }

    json rows(const json& args) override
    {
        const json source = args.value("source", json::object());
        const std::string kind = source.value("kind", ""), ref_class = source.contains("ref") && source["ref"].is_object() ? source["ref"].value("class", "") : "";
        std::lock_guard lock(m_mutex);
        if (!world_ready()) return nullptr;
        const json ref = source.value("ref", json::object());
        json out = json::array();
        std::string note;
        if (kind == "enum") {
            uintptr_t e = 0;
            if (!ref.value("property", "").empty()) {
                auto [o, p] = resolve_ref(ref);
                if (o && p) e = enum_of(*p);
            }
            if (!e)
                for (uintptr_t o : all_objects())
                    if (name_of(o) == ref_class && name_of(class_of(o)).ends_with("Enum")) { e = o; break; }
            if (e)
                for (auto& c : enum_choices(e)) out.push_back(c);
            else note = "That list of choices was not found.";
        } else if (kind == "objects") {
            const uintptr_t pc = controller(), pawn = pc && source.value("skip_player", false) ? object_member(pc, "Pawn") : 0;
            std::unordered_map<uintptr_t, bool> wanted;
            for (uintptr_t o : all_objects()) {
                if (out.size() >= 5000) break;
                const uintptr_t cls = class_of(o);
                auto [it, fresh] = wanted.try_emplace(cls, false);
                if (fresh) it->second = engine_class(cls, ref_class);
                if (!it->second || o == pawn || is_template(o)) continue;
                const auto name = name_of(o);
                if (name.starts_with("Default__")) continue;
                pick(o);
                out.push_back({ { "name", name }, { "value", { { "object", o } } } });
            }
        } else if (kind == "game") {
            auto [o, p] = resolve_ref(ref);
            if (!o || !p || p->type != "ArrayProperty" || !in_bounds(*p)) note = "Seer can read lists stored as arrays. This one is not there or is another kind.";
            else {
                const uintptr_t inner = ptr_at(p->addr + m_l.obj_class);
                Prop element;
                element.addr = inner;
                element.type = inner ? kind_of(inner) : "";
                element.size = inner ? val_at<int32_t>(inner + m_l.elem_size, 0) : 0;
                const uintptr_t data = ptr_at(o + p->offset);
                const int32_t num = val_at<int32_t>(o + p->offset + P, 0);
                for (int32_t i = 0; data && element.size > 0 && i < num && i < 5000; i++)
                    add_row(out, data + uintptr_t(i) * element.size, element, source, i);
            }
        }
        return { { "rows", std::move(out) }, { "note", note } };
    }

    json picture(const json&) override { return { { "note", "Seer cannot read item pictures in Unreal games." } }; }

private:
    // Objects remembered between calls: the address may be used again, so the class and name must still match.
    struct Ident
    {
        uintptr_t cls = 0;
        uint64_t name = 0;
    };
    struct Health
    {
        uintptr_t owner = 0;
        Ident was;
        std::optional<Prop> prop;
    };
    struct WorldThing
    {
        uintptr_t object = 0;
        Ident was;
        int group = 0;
        double height = 0, range = 0;
        std::string name;
        Health health, health_max;
    };
    std::unordered_map<uintptr_t, Ident> m_picked;  // the objects handed out as {object:key}

    Ident ident(uintptr_t o) const { return { class_of(o), val_at<uint64_t>(o + m_l.oname, 0) }; }
    bool same(uintptr_t o, const Ident& was) const
    {
        if (!o || !alive(o)) return false;
        const Ident now = ident(o);
        return now.cls == was.cls && now.name == was.name;
    }
    void pick(uintptr_t o)
    {
        if (m_picked.size() > 20000) m_picked.clear();
        m_picked[o] = ident(o);
    }
    // A key Seer handed out for a row, as the object it still is, or 0.
    uintptr_t picked(uintptr_t key) const
    {
        const auto it = m_picked.find(key);
        return it != m_picked.end() && same(key, it->second) ? key : 0;
    }
    // ---- find a value in the game's objects ----------------------------------

    struct ScanObject { uintptr_t o; Ident was; };
    FieldScan m_scan;
    std::vector<ScanObject> m_scan_objects;
    std::vector<Prop> m_scan_fields;                             // by member of m_scan
    std::unordered_map<uintptr_t, std::vector<int>> m_scan_classes;  // members of each class
    // How many objects have a class, and a class and name. Counted once per search: the page asks every second.
    std::unordered_map<uintptr_t, size_t> m_scan_count;
    std::unordered_map<std::string, size_t> m_scan_names;

    json field_status()
    {
        json s = m_scan.status();
        s["objects"] = m_scan_objects.size();
        return s;
    }

    json fields(const std::string& op, const json& a) override
    {
        if (op == "status" || op == "next" || op == "begin" || op == "reset") {
            std::lock_guard lock(m_mutex);
            if (op == "next") m_scan.next(a);
            if (op == "begin") field_begin(a);
            if (op == "reset") field_reset();
            return field_status();
        }
        // Reading happens on the game's thread, where nothing can be destroyed halfway through.
        json out;
        const auto job = [&] {
            std::lock_guard lock(m_mutex);
            need_ready();
            // One check covers all the fields of an object: its entries sit together.
            int last = -1;
            bool alive_now = false;
            const auto read = [&](int object, int member) -> json {
                const ScanObject& x = m_scan_objects[object];
                if (object != last) last = object, alive_now = same(x.o, x.was);
                return alive_now ? read_prop(x.o, m_scan_fields[member]) : json();
            };
            if (op == "step") {
                const bool done = m_scan.step([&](size_t i) { return field_visit(i); }, read);
                out = field_status();
                out["done"] = done;
                if (done) m_scan_count.clear(), m_scan_names.clear();
            } else if (op == "results") {
                out = m_scan.results(a, read, [&](int object, int member) { return field_describe(object, member); });
            } else if (op == "set") {
                const auto [object, member] = m_scan.at(a, read);
                out = { { "id", obj_id(m_scan_objects[object].o) }, { "member", m_scan.member(member).name } };
            }
        };
        if (main_thread::here()) job();
        else {
            std::exception_ptr failed;
            if (!main_thread::run([&] { try { job(); } catch (...) { failed = std::current_exception(); } }, 4000))
                throw std::runtime_error("The game's main thread did not answer in time. It may be loading or paused, so try again in a moment.");
            if (failed) std::rethrow_exception(failed);
        }
        return out;
    }

    void field_reset()
    {
        m_scan_objects.clear();
        m_scan_fields.clear();
        m_scan_classes.clear();
        m_scan_count.clear();
        m_scan_names.clear();
        m_scan.reset();
    }

    // The local player's own objects first, then actors and components, then the game's other objects. The engine's textures, sounds
    // and the like are left out: they would fill the list and hold nothing a player would look for.
    void field_begin(const json& a)
    {
        need_ready();
        retry_properties();
        if (!validated_properties) throw std::runtime_error("Seer cannot read this game's properties. Search everywhere in memory instead.");
        const std::string type = a.value("type", "");
        const uintptr_t only = type.empty() ? 0 : obj_from_id(type);
        if (!type.empty() && (!registered_object(only) || !is_class(only))) throw std::runtime_error("pick a class");
        std::unordered_map<uintptr_t, int> ranks;  // 0: skip, 1: an actor or component, 2: another game object
        std::vector<uintptr_t> first, rest;
        std::unordered_set<uintptr_t> seen;
        // In a big game the cap is reached, and the player's values must be inside it.
        auto everything = local_objects();
        for (uintptr_t o : all_objects()) everything.push_back(o);
        for (uintptr_t o : everything) {
            const uintptr_t c = class_of(o);
            auto [it, fresh] = ranks.try_emplace(c, 0);
            if (fresh) {
                Walk bases;
                for (uintptr_t s = c; bases.visit(s) && it->second != 1; s = super_of(s)) {
                    if (only) {
                        if (s == only) it->second = 1;
                        continue;
                    }
                    uintptr_t package = s;
                    for (int i = 0; i < 16 && outer_of(package); i++) package = outer_of(package);
                    const auto name = name_of(s);
                    if (name == "Actor" || name == "ActorComponent") it->second = 1;
                    else if (!it->second && !engine_packages.contains(name_of(package))) it->second = 2;
                }
            }
            if (!it->second || is_class(o) || name_of(o).starts_with("Default__") || is_template(o) || !seen.insert(o).second) continue;
            (it->second == 1 ? first : rest).push_back(o);
        }
        first.insert(first.end(), rest.begin(), rest.end());
        field_reset();
        m_scan.begin(a, first.size());
        for (size_t i = 0; i < first.size() && i < FieldScan::kMaxObjects; i++) m_scan_objects.push_back({ first[i], ident(first[i]) });
    }

    std::vector<std::pair<int, int>> field_visit(size_t i)
    {
        std::vector<std::pair<int, int>> out;
        const ScanObject& x = m_scan_objects[i];
        if (!same(x.o, x.was)) return out;
        auto [it, fresh] = m_scan_classes.try_emplace(x.was.cls);
        if (fresh) {
            const std::string cls = name_of(x.was.cls);
            std::unordered_set<std::string> names;  // a name means the property declared closest to the class
            for (const Prop& p : props_of(x.was.cls)) {
                const std::string kind = p.type == "BoolProperty" ? "bool" : p.type == "WeakObjectProperty" || prim(p.type) == "ptr" ? "" : prim(p.type);
                if (kind.empty() || p.dim != 1 || !names.insert(p.name).second) continue;
                const int id = m_scan.add_member(cls, p.name, kind);
                if (id < 0) continue;
                m_scan_fields.push_back(p);
                it->second.push_back(id);
            }
        }
        for (int m : it->second) out.push_back({ static_cast<int>(i), m });
        return out;
    }

    // The ref names the class when that finds this object, then the object's name, then this run's object.
    json field_describe(int object, int member)
    {
        const uintptr_t o = m_scan_objects[object].o;
        const auto& m = m_scan.member(member);
        const std::string name = name_of(o);
        const uintptr_t cls = m_scan_objects[object].was.cls;
        if (m_scan_count.empty())
            for (const auto& x : m_scan_objects)
                if (same(x.o, x.was)) ++m_scan_count[x.was.cls], ++m_scan_names[std::to_string(x.was.cls) + "|" + name_of(x.o)];
        json ref = { { "engine", "unreal" }, { "class", m.cls }, { "property", m.name }, { "type", m_scan_fields[member].type } };
        json row = { { "object", name }, { "id", obj_id(o) } };
        // find_object is what a feature will use, so its answer decides.
        if (m_scan_count[cls] != 1 || find_object(m.cls, "") != o) {
            if (m_scan_names[std::to_string(cls) + "|" + name] == 1 && find_object(m.cls, name) == o) ref["object"] = name;
            else {
                pick(o);
                ref["instance"] = "object:" + std::to_string(o);
                row["picked"] = true;
            }
        }
        row["ref"] = ref;
        return row;
    }

    std::vector<WorldThing> m_things;
    std::mutex m_world_call;
    std::string m_world_want;
    uint64_t m_world_listed = 0, m_controller_found = 0;
    uintptr_t m_controller = 0;
    std::unordered_map<std::string, std::optional<Prop>> m_world_fields;

    bool world_ready() { return ready() && m_l.name != "ue3" && validated_properties; }

    template <class F> void world_on_game(F&& f)
    {
        {
            // Finding the player controller can walk every object, so it happens off the game's thread.
            std::lock_guard lock(m_mutex);
            if (world_ready()) controller(true);
        }
        auto job = [&] {
            std::lock_guard lock(m_mutex);
            if (world_ready()) f();
        };
        if (main_thread::here()) job();
        else main_thread::run(job, 500);
    }

    // A member by name, cached. Struct members are found in the struct's own type.
    std::optional<Prop> field(uintptr_t type, const std::string& name)
    {
        if (!type) return std::nullopt;
        const auto key = std::to_string(type) + "." + name;
        if (auto it = m_world_fields.find(key); it != m_world_fields.end()) return it->second;
        if (m_world_fields.size() > 4096) m_world_fields.clear();
        std::optional<Prop> found;
        Walk bases;
        for (uintptr_t s = type; !found && bases.visit(s); s = super_of(s))
            for (auto& p : props_of(s, true))
                if (p.name == name) { found = p; break; }
        return m_world_fields[key] = found;
    }

    uintptr_t object_member(uintptr_t o, const char* name)
    {
        const auto p = o ? field(class_of(o), name) : std::nullopt;
        if (!p || p->type != "ObjectProperty") return 0;
        const uintptr_t v = ptr_at(o + p->offset);
        return v && alive(v) ? v : 0;
    }

    bool number_at(uintptr_t base, const Prop& p, double& out)
    {
        const auto t = prim(p.type);
        if (t.empty() || t == "ptr") return false;
        const json v = read_typed(base + p.offset, t);
        if (!v.is_number()) return false;
        out = v.get<double>();
        return std::isfinite(out);
    }

    // Three numbers of a struct member, such as a vector or rotator, in the member's own type.
    bool read_three(uintptr_t o, const char* member, std::array<const char*, 3> names, double out[3])
    {
        const auto p = field(class_of(o), member);
        return p && read_struct(o + p->offset, *p, names, out);
    }

    bool read_struct(uintptr_t at, const Prop& p, std::array<const char*, 3> names, double out[3])
    {
        if (p.type != "StructProperty") return false;
        const uintptr_t type = ptr_at(p.addr + m_l.obj_class);
        for (int i = 0; i < 3; i++) {
            const auto m = field(type, names[i]);
            if (!m || !number_at(at, *m, out[i])) return false;
        }
        return true;
    }

    // find: look for it again when the last answer is a second old.
    uintptr_t controller(bool find = false)
    {
        const auto now = GetTickCount64();
        if (!find || (m_controller && alive(m_controller) && now - m_controller_found < 1000)) return m_controller && alive(m_controller) ? m_controller : 0;
        m_controller = 0;
        m_controller_found = now;
        for (const auto& root : player_roots()) {
            if (!root.viewport) continue;
            auto [parent, edge] = resolve_ref({ { "class", root.name }, { "property", "GameInstance.LocalPlayers[0].PlayerController" } });
            if (!parent || !edge || edge->type != "ObjectProperty") continue;
            if (const uintptr_t pc = ptr_at(parent + edge->offset); registered_object(pc)) return m_controller = pc;
        }
        return 0;
    }

    static double window_aspect()
    {
        struct Best { long long area = 0; double aspect = 16.0 / 9; } best;
        EnumWindows([](HWND h, LPARAM p) -> BOOL {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            RECT r{};
            if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || !GetClientRect(h, &r) || r.bottom <= 0) return TRUE;
            auto* b = reinterpret_cast<Best*>(p);
            if (const long long area = (long long)r.right * r.bottom; area > b->area) *b = { area, (double)r.right / r.bottom };
            return TRUE;
        }, reinterpret_cast<LPARAM>(&best));
        return best.aspect;
    }

    bool read_camera(world::Camera& c)
    {
        const uintptr_t pc = controller(), manager = pc ? object_member(pc, "PlayerCameraManager") : 0;
        if (!manager) return false;
        auto cache = field(class_of(manager), "CameraCachePrivate");
        if (!cache) cache = field(class_of(manager), "CameraCache");
        if (!cache || cache->type != "StructProperty") return false;
        const auto pov = field(ptr_at(cache->addr + m_l.obj_class), "POV");
        if (!pov || pov->type != "StructProperty") return false;
        const uintptr_t at = manager + cache->offset + pov->offset, view = ptr_at(pov->addr + m_l.obj_class);
        const auto location = field(view, "Location"), rotation = field(view, "Rotation"), fov = field(view, "FOV");
        double r[3], wide = 0;
        if (!location || !rotation || !fov || !read_struct(at + location->offset, *location, { "X", "Y", "Z" }, c.pos) ||
            !read_struct(at + rotation->offset, *rotation, { "Pitch", "Yaw", "Roll" }, r) || !number_at(at, *fov, wide))
            return false;
        constexpr double rad = 3.14159265358979323846 / 180;
        const double sp = std::sin(r[0] * rad), cp = std::cos(r[0] * rad), sy = std::sin(r[1] * rad), cy = std::cos(r[1] * rad),
                     sr = std::sin(r[2] * rad), cr = std::cos(r[2] * rad);
        const double forward[3]{ cp * cy, cp * sy, sp };
        const double right[3]{ sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp };
        const double up[3]{ -(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp };
        for (int i = 0; i < 3; i++) c.forward[i] = forward[i], c.right[i] = right[i], c.up[i] = up[i];
        const double aspect = window_aspect();
        c.fov_y = 2 * std::atan(std::tan(wide * rad / 2) / aspect) / rad;
        double ortho = 0, width = 0;
        if (const auto mode = field(view, "ProjectionMode"); mode && val_at<uint8_t>(at + mode->offset, 0) == 1) ortho = 1;
        if (const auto w = field(view, "OrthoWidth"); w && ortho && number_at(at, *w, width)) c.ortho = true, c.ortho_height = width / aspect;
        return c.ok = true;
    }

    // Where an actor is: its root component. shortcut: one level of attachment, enough for riders and held things.
    bool actor_pos(uintptr_t actor, double out[3])
    {
        uintptr_t part = object_member(actor, "RootComponent");
        if (!part || !read_three(part, "RelativeLocation", { "X", "Y", "Z" }, out)) return false;
        double base[3];
        if (const uintptr_t parent = object_member(part, "AttachParent"); parent && read_three(parent, "RelativeLocation", { "X", "Y", "Z" }, base))
            for (int i = 0; i < 3; i++) out[i] += base[i];
        return true;
    }

    void list_things(const json& groups)
    {
        m_things.clear();
        if (!groups.is_array()) return;
        std::unordered_map<uintptr_t, int> group_of;
        const uintptr_t pc = controller(), pawn = pc ? object_member(pc, "Pawn") : 0;
        for (uintptr_t o : all_objects()) {
            if (m_things.size() >= 1000) break;
            const uintptr_t cls = class_of(o);
            auto [it, fresh] = group_of.try_emplace(cls, -1);
            if (fresh)
                for (size_t g = 0; g < groups.size() && g < 8 && it->second < 0; g++)
                    if (const auto& r = groups[g].value("ref", json::object()); engine_class(cls, r.value("class", ""))) it->second = (int)g;
            if (it->second < 0 || o == pawn || is_template(o) || name_of(o).starts_with("Default__")) continue;
            const json& g = groups[it->second];
            WorldThing t;
            t.object = o;
            t.group = it->second;
            t.name = name_of(cls);
            if (t.name.ends_with("_C")) t.name.resize(t.name.size() - 2);
            t.range = g.contains("range") && g["range"].is_number() ? g["range"].get<double>() : 0;
            t.was = ident(o);
            t.health = health_of(o, g.value("health", json()));
            t.health_max = health_of(o, g.value("health_max", json()));
            double half = 0;
            if (const uintptr_t root = object_member(o, "RootComponent"))
                if (const auto h = field(class_of(root), "CapsuleHalfHeight"); h && number_at(root, *h, half)) t.height = half * 2;
            m_things.push_back(std::move(t));
        }
    }

    // A health ref names a member of the actor or of one of its components. Found once per list.
    Health health_of(uintptr_t object, const json& ref)
    {
        if (!ref.is_object()) return {};
        const std::string cls = ref.value("class", ""), member = ref.value("property", "");
        uintptr_t owner = engine_class(class_of(object), cls) ? object : 0;
        if (!owner)
            for (auto& p : props_of(class_of(object)))
                if (p.type == "ObjectProperty")
                    if (const uintptr_t v = ptr_at(object + p.offset); v && alive(v) && engine_class(class_of(v), cls)) { owner = v; break; }
        const auto p = owner ? field(class_of(owner), member) : std::nullopt;
        return p ? Health{ owner, ident(owner), p } : Health{};
    }

    bool read_health(const Health& h, double& out)
    {
        return h.prop && same(h.owner, h.was) && number_at(h.owner, *h.prop, out);
    }

    // A member path such as "Data.DisplayName" on one array element, following objects and structs.
    bool element_member(uintptr_t at, Prop p, const std::string& path, uintptr_t& out_at, Prop& out)
    {
        for (size_t start = 0; !path.empty() && start <= path.size();) {
            const auto end = path.find('.', start);
            const auto name = path.substr(start, end == std::string::npos ? end : end - start);
            uintptr_t type = 0;
            if (p.type == "ObjectProperty") {
                const uintptr_t o = ptr_at(at);
                if (!o || !alive(o)) return false;
                at = o;
                type = class_of(o);
            } else if (p.type == "StructProperty") type = ptr_at(p.addr + m_l.obj_class);
            const auto next = field(type, name);
            if (!next) return false;
            at += next->offset;
            p = *next;
            p.offset = 0;
            if (end == std::string::npos) break;
            start = end + 1;
        }
        out_at = at;
        out = p;
        return true;
    }

    void add_row(json& rows, uintptr_t at, const Prop& element, const json& source, int index)
    {
        auto simple = [&](uintptr_t where, Prop p) -> json {
            p.offset = 0;
            if (p.type == "NameProperty") return fname(where);
            if (p.type == "StrProperty") return mem::read_wstr(ptr_at(where), 512);
            if (p.type == "ObjectProperty" || p.type == "ClassProperty") {
                const uintptr_t o = ptr_at(where);
                if (!o || !alive(o)) return json();
                pick(o);
                return json{ { "object", o } };
            }
            const auto t = prim(p.type);
            return t.empty() || t == "ptr" ? json() : read_typed(where, t);
        };
        uintptr_t where = 0;
        Prop member;
        if (!element_member(at, element, source.value("value", ""), where, member)) return;
        json value = simple(where, member);
        if (value.is_null()) value = index;
        std::string name;
        if (const auto path = source.value("name", ""); !path.empty() && element_member(at, element, path, where, member)) {
            // FText has no reflected string, so only names and strings give a label.
            if (const json n = simple(where, member); n.is_string()) name = n.get<std::string>();
        }
        if (name.empty() && element.type == "ObjectProperty")
            if (const uintptr_t o = ptr_at(at); o && alive(o)) name = name_of(o);
        if (name.empty() && value.is_string()) name = value.get<std::string>();
        rows.push_back({ { "name", name }, { "value", value } });
    }

public:
private:
    std::unique_ptr<Index> m_uses;
    mutable std::recursive_mutex m_mutex;
    Layout m_l;
    bool m_fit = false;  // the layout may be measured: nothing was set by hand
    int64_t m_process_event = -1;  // from mod_offsets.json, or -1
    int64_t call_index() const { return m_process_event >= 0 ? m_process_event : m_l.process_event; }
    bool validated_properties = false, adaptive_properties = false;
    bool finding_local = false;
    uint64_t last_validation = 0;

    void retry_properties()
    {
        // The object array can appear before the engine has loaded Canvas.
        if (validated_properties || GetTickCount64() - last_validation < 2500) return;
        last_validation = GetTickCount64();
        m_children.clear();
        validated_properties = select_properties(adaptive_properties);
    }
    uintptr_t m_objects = 0, m_names = 0;
    bool m_detect = false;  // the layout was not set by hand
    std::map<std::string, std::string> m_via;  // how a scanned table was found
    std::map<std::string, std::vector<uintptr_t>> m_anchor_slots;  // where the engine texts lead, by table
    json m_dump_offsets = json::object(), m_world;
    // The tables appear a while after the game starts. The runtime looks again after 10 and 30
    // seconds, so only what is still missing on the second look counts as broken.
    const ULONGLONG m_created = GetTickCount64();
    bool still_starting() const { return GetTickCount64() - m_created < 25000; }
    std::unordered_map<int32_t, std::string> m_name_cache;
    std::unordered_map<uintptr_t, std::vector<uintptr_t>> m_children;
    std::chrono::steady_clock::time_point m_index_time{};
    std::unordered_map<std::string, uintptr_t> m_ref_cache;

    void need_ready() const
    {
        if (!ready()) {
            auto missing = !m_objects && !m_names ? "GObjects and GNames" : !m_objects ? "GObjects" : "GNames";
            throw std::runtime_error(std::format("Unreal {} could not resolve {}. Object and class browsing are unavailable.", m_l.name, missing));
        }
    }

    static std::string obj_id(uintptr_t o) { return "uobj:" + util::hex(o); }
    static uintptr_t obj_from_id(const std::string& id)
    {
        if (id.rfind("uobj:", 0) != 0) return 0;
        return static_cast<uintptr_t>(util::parse_hex(id.substr(5)).value_or(0));
    }

    // Finds both tables, starting from the layout in m_l.
    void find_tables(const json& sec, const std::string& lay, bool detect)
    {
        m_detect = detect;
        m_fit = detect && lay != "ue3";
        m_via.clear();
        m_name_cache.clear();
        const bool automatic = detect && !sec.contains("GObjects") && !sec.contains("GNames") && lay != "ue3";
        m_objects = find_global(sec, "GObjects");
        if (m_fit && m_objects) fit_objects(m_l, m_objects);
        if (m_l.names == Names::Chunked && (m_l.objects == Objects::Flat) != (m_l.name == "ue4.13"))
            use_layout(m_l.objects == Objects::Flat ? "ue4.13" : "ue4.20");
        m_names = find_global(sec, "GNames");
        if (automatic && m_objects && !m_names) {
            // UE4.23 changed the name table independently of the object table.
            auto original = m_l;
            use_layout(original.names != Names::Pool ? "ue4.23" : original.objects == Objects::Flat ? "ue4.13" : "ue4.20");
            m_names = find_global(sec, "GNames");
            if (!m_names) m_l = original;
        }
        if (m_fit && m_names && m_l.names == Names::Pool) fit_pool(m_l, m_names);
    }

    // For checking the other ways in a game where the scan works: SEER_UNREAL_SKIP="scan,names".
    static bool skipped(const char* way)
    {
        char text[32]{};
        GetEnvironmentVariableA("SEER_UNREAL_SKIP", text, sizeof text - 1);
        const auto skips = util::split(text, ',');
        return std::find(skips.begin(), skips.end(), way) != skips.end();
    }

    // GObjects / GNames: mod_offsets.json first, then a scan of the exe's data, then engine texts.
    uintptr_t find_global(const json& sec, const std::string& what)
    {
        if (sec.contains(what) && sec[what].is_object()) {
            auto t = targets::resolve_def("unreal", what, sec[what]);
            if (t.address) {
                // "deref": true means the anchor finds a pointer to the array, as UE4 GNames is.
                return sec[what].value("deref", false) ? ptr_at(t.address) : t.address;
            }
        }
        const bool names = what == "GNames", no_scan = skipped("scan");
        const Layout before = m_l;
        uintptr_t found = scan_data([&](uintptr_t a) { return names ? names_at(a) : objects_at(a); });
        m_via[what] = "data scan";
        if (no_scan || (!found && !still_starting())) {
            const uintptr_t scanned = found;
            m_l = before;
            found = anchored(what);
            m_via[what] = "engine text";
            if (no_scan)
                log::info("Unreal", "{}: the engine text gave {}, the skipped data scan {} ({})", what, util::hex(found), util::hex(scanned),
                          found == scanned ? "the same" : "not the same");
            if (!found) m_l = before;
        }
        if (names && found && skipped("names")) {
            log::info("Unreal", "GNames at {} is left out on request", util::hex(found));
            found = 0;
        }
        return found;
    }

    void report_table(const std::string& what, uintptr_t found)
    {
        const auto via = m_via.find(what);
        if (found) log::info("Unreal", "{} at {}, found by {}", what, util::hex(found), via == m_via.end() ? "mod_offsets.json" : via->second);
        if (via == m_via.end()) return;  // resolve_def has reported it
        targets::Target t;
        t.name = what;
        t.section = "unreal";
        if (found) {
            auto exe = scan::module();
            t.status = targets::Status::Ok;
            t.address = found;
            t.rva = exe && found > exe->base && found - exe->base < exe->size ? static_cast<uint32_t>(found - exe->base) : 0;
            t.module = exe ? exe->name : "";
            t.via = via->second;
        } else if (still_starting()) {
            log::info("Unreal", "{} is not there yet. Seer looks again shortly.", what);
            return;
        } else {
            t.status = targets::Status::Broken;
            t.reason = "not found by anchors, by the data scan or by engine texts";
        }
        targets::report(t);
    }

    // Every place the engine's own texts lead to gets the data scan's check. Exactly one table must pass.
    uintptr_t anchored(const std::string& what)
    {
        const bool names = what == "GNames";
        const auto texts = names ? std::vector<std::string>{ "Hardcoded name '", "ERROR_NAME_SIZE_EXCEEDED" }
                                 : std::vector<std::string>{ "MaxObjectsNotConsideredByGC" };
        const Layout before = m_l;
        std::map<uintptr_t, std::pair<uintptr_t, Layout>> found;  // by what the table holds, so one table counts once
        auto& slots = m_anchor_slots[what];  // reading a large game's code takes seconds, and it does not change
        if (slots.empty()) slots = anchor_slots(texts);
        for (uintptr_t a : slots) {
            m_l = before;
            auto g = guarded([&] {
                const uintptr_t hit = names ? names_at(a) : objects_at(a);
                if (!hit) return;
                const uintptr_t holds = !names ? object_at_from(hit, 1) : m_l.names == Names::Array ? ptr_at(hit) : hit;
                found.try_emplace(holds, hit, m_l);
            });
            (void)g;
        }
        m_l = before;
        if (found.size() > 1)
            log::warn("Unreal", "{}: {} different tables next to engine texts pass the check, so none is taken", what, found.size());
        if (found.size() != 1) return 0;
        m_l = found.begin()->second.second;
        return found.begin()->second.first;
    }

    template <class F> uintptr_t scan_data(F&& table_at)
    {
        auto exe = scan::module();
        if (!exe) return 0;
        auto img = Image::open(*exe);
        if (!img) return 0;
        uintptr_t hit = 0;
        for (auto& r : img->data()) {
            for (uintptr_t a = r.begin; a + 0x40 < r.end && !hit; a += P) {
                auto g = guarded([&] { hit = table_at(a); });
                (void)g;
            }
            if (hit) break;
        }
        return hit;
    }

    static bool is_none(uintptr_t text, bool wide = false)
    {
        if (wide) return mem::read_wstr(text, 8) == "None";
        return mem::read_cstr(text, 8) == "None";
    }

    // The name table if `a` holds it, or 0.
    uintptr_t names_at(uintptr_t a)
    {
        switch (m_l.names) {
        case Names::Pool: {
            // Blocks[0] starts with the "None" entry: its header, then the text.
            uintptr_t b0 = ptr_at(a + m_l.pool_blocks);
            if (!b0 || !(m_fit ? fit_pool(m_l, a) : is_none(b0 + m_l.pool_text))) return 0;
            // The current block, then the byte cursor in it. Small games fit in block 0.
            return val_at<uint32_t>(a + 8) > 0 || (val_at<uint32_t>(a + 12) > 0x1000 && !ptr_at(a + m_l.pool_blocks + P)) ? a : 0;
        }
        case Names::Chunked: {
            // GNames is a pointer to TNameEntryArray, whose first chunk's first entry is "None".
            // name_text indexes the chunk array, not the slot holding its address.
            uintptr_t arr = ptr_at(a);
            uintptr_t chunk = ptr_at(arr);
            uintptr_t e0 = ptr_at(chunk);
            if (!e0) return 0;
            if (is_none(e0 + m_l.entry_name)) return arr;
            if (m_fit)
                for (int64_t at : { 0x08, 0x0C, 0x14, 0x18 })
                    if (is_none(e0 + at)) { m_l.entry_name = at; return arr; }
            return 0;
        }
        case Names::Array: {
            uintptr_t data = ptr_at(a);
            int32_t num = val_at<int32_t>(a + P), max = val_at<int32_t>(a + P + 4);
            if (!data || num < 100 || num > max || max > 10'000'000) return 0;
            uintptr_t e0 = ptr_at(data), e1 = ptr_at(data + P);
            if (!e0 || !e1) return 0;
            if (P == 4 || !m_detect) return is_none(e0 + m_l.entry_name) || is_none(e0 + m_l.entry_name, true) ? a : 0;
            // 64-bit builds put the text in different places: entry 1 is always "ByteProperty".
            for (int64_t at : { m_l.entry_name, int64_t(0x14), int64_t(0x10), int64_t(0x0C), int64_t(0x18), int64_t(0x1C) })
                if ((is_none(e0 + at) && mem::read_cstr(e1 + at, 16) == "ByteProperty") ||
                    (is_none(e0 + at, true) && mem::read_wstr(e1 + at, 16) == "ByteProperty")) {
                    m_l.entry_name = at;
                    return a;
                }
            return 0;
        }
        }
        return 0;
    }

    // The object table if `a` holds it, or 0.
    uintptr_t objects_at(uintptr_t a)
    {
        if (m_fit) return fit_objects(m_l, a) ? a : 0;
        const int32_t n = count_from(a);
        if (n <= 100 || n >= 10'000'000) return 0;
        // The first two indices alone also matched unrelated arrays at UE3 startup.
        // Require independent samples before exposing this table to Explorer.
        auto ok = [&](int64_t index) {
            for (int i : {0, 1, 3, 7, 15}) {
                uintptr_t o = object_at_from(a, i);
                if (!o || val_at<int32_t>(o + index, -1) != i) return false;
            }
            return true;
        };
        if (ok(m_l.index)) return a;
        if (P == 8 && m_detect && m_l.objects == Objects::Array)
            for (int64_t index = 4; index <= 0x60; index += 4)
                if (ok(index)) {
                    m_l.index = index;
                    return a;
                }
        return 0;
    }

    // ---- objects ------------------------------------------------------------

    int32_t count_from(uintptr_t base) const
    {
        switch (m_l.objects) {
        case Objects::Chunked: {
            uintptr_t arr = base + m_l.objobjects;
            int32_t max = val_at<int32_t>(arr + m_l.arr_max), num = val_at<int32_t>(arr + m_l.arr_num);
            return num <= max ? num : -1;
        }
        case Objects::Flat: {
            uintptr_t arr = base + m_l.objobjects;
            int32_t max = val_at<int32_t>(arr + P), num = val_at<int32_t>(arr + P + 4);
            return num <= max ? num : -1;
        }
        case Objects::Array: {
            int32_t num = val_at<int32_t>(base + P), max = val_at<int32_t>(base + P + 4);
            return num <= max ? num : -1;
        }
        }
        return -1;
    }

    uintptr_t object_at_from(uintptr_t base, int32_t i) const
    {
        if (i < 0) return 0;
        switch (m_l.objects) {
        case Objects::Chunked: {
            uintptr_t chunks = ptr_at(base + m_l.objobjects + m_l.arr_data);
            uintptr_t chunk = ptr_at(chunks + (i / m_l.chunk) * P);
            return chunk ? ptr_at(chunk + (i % m_l.chunk) * m_l.item_size + m_l.item_object) : 0;
        }
        case Objects::Flat: return ptr_at(ptr_at(base + m_l.objobjects) + i * m_l.item_size + m_l.item_object);
        case Objects::Array: return ptr_at(ptr_at(base) + i * P);
        }
        return 0;
    }

    // -1 when the table's numbers or pointers make no sense.
    int32_t count() const
    {
        const int32_t n = m_objects ? count_from(m_objects) : 0;
        if (n <= 0) return n;
        const bool chunked = m_l.objects == Objects::Chunked, flat = m_l.objects == Objects::Flat;
        const uintptr_t table = ptr_at(m_objects + (chunked ? m_l.objobjects + m_l.arr_data : flat ? m_l.objobjects : 0));
        const size_t size = chunked || flat ? m_l.item_size : P;
        const int32_t per_block = chunked ? m_l.chunk : 65536;
        const int32_t there = readable_items(n, per_block, size,
            [&](int64_t i) { return !table ? 0 : chunked ? ptr_at(table + i * P) : table + i * per_block * size; },
            [](uintptr_t at, size_t bytes) { return mem::readable(at, bytes); });
        return there ? there : -1;
    }

    std::vector<uintptr_t> all_objects() const
    {
        std::vector<uintptr_t> out;
        int32_t n = count();
        out.reserve(std::max(n, 0));
        for (int32_t i = 0; i < n; i++)
            if (uintptr_t o = object_at_from(m_objects, i)) out.push_back(o);
        return out;
    }

    // Some UField chains expose only the first declaration.
    bool partial_lists() const { return m_l.name == "ue3" || m_l.name == "ue4.13"; }

    void build_index()
    {
        auto now = std::chrono::steady_clock::now();
        if (!m_children.empty() && now - m_index_time < std::chrono::seconds(15)) return;
        m_children.clear();
        for (uintptr_t o : all_objects()) m_children[outer_of(o)].push_back(o);
        m_index_time = now;
    }

    uintptr_t class_of(uintptr_t o) const { return o ? ptr_at(o + m_l.cls) : 0; }
    uintptr_t outer_of(uintptr_t o) const { return o ? ptr_at(o + m_l.outer) : 0; }
    // Broken links must not leave the dashboard worker looping under m_mutex.
    struct Walk {
        std::unordered_set<uintptr_t> seen;
        bool visit(uintptr_t p) { return p && seen.size() < 4096 && seen.insert(p).second; }
    };

    uintptr_t super_of(uintptr_t s) const { return s ? ptr_at(s + m_l.super) : 0; }

    // ---- names --------------------------------------------------------------

    std::string fname(uintptr_t at)
    {
        int32_t idx = val_at<int32_t>(at, -1);
        int32_t number = m_l.name_number < 0 ? 0 : val_at<int32_t>(at + m_l.name_number, 0);
        std::string s = name_text(idx);
        if (number > 0 && !s.empty()) s += "_" + std::to_string(number - 1);
        return s;
    }

    std::string name_text(int32_t idx, int depth = 0)
    {
        if (idx < 0) return "";
        if (auto it = m_name_cache.find(idx); it != m_name_cache.end()) return it->second;
        std::string s;
        switch (m_l.names) {
        case Names::Pool: {
            uint32_t block = static_cast<uint32_t>(idx) >> 16, off = static_cast<uint32_t>(idx) & 0xFFFF;
            uintptr_t b = ptr_at(m_names + m_l.pool_blocks + block * P);
            if (!b) break;
            uintptr_t e = b + off * m_l.name_stride;
            uint16_t h = val_at<uint16_t>(e + m_l.pool_text - 2);
            bool wide = h & 1;
            size_t len = h >> m_l.pool_shift;
            if (len == 0 && h == 0 && m_l.name_number < 0) {  // another entry and a number, not text
                const uintptr_t at = e + m_l.pool_text + (m_l.pool_text == 6 ? 2 : 0);
                const int32_t base = val_at<int32_t>(at, -1), number = val_at<int32_t>(at + 4);
                if (base != idx && depth < 4) s = name_text(base, depth + 1);
                if (!s.empty() && number > 0) s += "_" + std::to_string(number - 1);
                break;
            }
            if (len == 0 || len > 1024) break;
            if (wide) {
                std::wstring w(len, L'\0');
                if (mem::read(e + m_l.pool_text, w.data(), len * 2)) s = util::narrow(w);
            } else {
                s.resize(len);
                if (!mem::read(e + m_l.pool_text, s.data(), len)) s.clear();
            }
            break;
        }
        case Names::Chunked: {
            uintptr_t chunk = ptr_at(m_names + (idx / m_l.names_chunk) * P);
            uintptr_t e = ptr_at(chunk + (idx % m_l.names_chunk) * P);
            if (!e) break;
            bool wide = val_at<int32_t>(e) & 1;
            s = wide ? mem::read_wstr(e + m_l.entry_name, 1024) : mem::read_cstr(e + m_l.entry_name, 1024);
            break;
        }
        case Names::Array: {
            uintptr_t e = ptr_at(ptr_at(m_names) + idx * P);
            if (!e) break;
            s = mem::read_cstr(e + m_l.entry_name, 1024);
            if (s.size() < 2 && val_at<uint16_t>(e + m_l.entry_name + 1) == 0) s = mem::read_wstr(e + m_l.entry_name, 1024);
            break;
        }
        }
        if (m_name_cache.size() > 200'000) m_name_cache.clear();
        m_name_cache[idx] = s;
        return s;
    }

    // "Rifle_3" to "Rifle"
    static std::string unnumbered(const std::string& n)
    {
        const auto at = n.find_last_not_of("0123456789");
        return at != std::string::npos && at > 0 && at + 1 < n.size() && n[at] == '_' ? n.substr(0, at) : n;
    }

    std::string name_of(uintptr_t o) { return o ? fname(o + m_l.oname) : std::string(); }

    std::string path_of(uintptr_t o)
    {
        std::string s = name_of(o);
        uintptr_t cur = outer_of(o);
        for (int i = 0; cur && i < 16; i++, cur = outer_of(cur)) s = name_of(cur) + "." + s;
        return s;
    }

    uintptr_t find_class(const std::string& name)
    {
        for (uintptr_t o : all_objects())
            if (is_class(o) && name_of(o) == name) return o;
        return 0;
    }

    // ---- properties ---------------------------------------------------------

    // Canvas has stable pairs of numeric fields across Unreal releases. A
    // layout must describe both pairs coherently before we use it for edits.
    int64_t property_payload(const std::vector<uintptr_t>& inventory, const std::unordered_set<uintptr_t>& live)
    {
        int64_t payload = m_l.obj_class;
        if (m_l.array_inner >= 0) return payload;  // measured
        std::map<int64_t, int> votes;
        for (auto o : inventory) {
            const auto kind = name_of(class_of(o));
            // UProperty children are UObjects. Require both a live object and
            // the exact parent, so adjacent class pointers cannot vote.
            if (m_l.props != Props::UProperty || kind != "ArrayProperty") continue;
            for (auto off = (m_l.offset + 4 + int64_t(P) - 1) & ~int64_t(P - 1); off <= 0xC0; off += P) {
                if (off < 0) break;
                auto q = ptr_at(o + off);
                if (live.contains(q) && outer_of(q) == o && name_of(class_of(q)).ends_with("Property"))
                    ++votes[off];
            }
        }
        int best = 3;
        if (!adaptive_properties) votes.clear();
        for (auto [offset, n] : votes)
            if (n > best) { best = n; payload = offset; }
        return payload;
    }

    // The class of this name, or one built on it.
    bool engine_class(uintptr_t cls, const std::string& requested)
    {
        Walk visited;
        for (auto base = cls; visited.visit(base); base = super_of(base))
            if (name_of(base) == requested) return true;
        return false;
    }

    bool registered_object(uintptr_t o) const
    {
        if (!o) return false;
        auto index = val_at<int32_t>(o + m_l.index, -1);
        return index >= 0 && index < count() && object_at_from(m_objects, index) == o;
    }

    bool select_properties(bool adaptive)
    {
        if (!validate_properties(adaptive)) return false;
        if (m_l.name == "ue3") measure_ue3();
        return true;
    }

    // UE3 keeps an on/off value as one bit of a DWORD, with the mask after the property's common
    // fields, and the parameter flags between the sizes and the offset. Builds move both, so they
    // are read from the running game. Exactly one place must fit, or the value stays unknown.
    void measure_ue3()
    {
        std::vector<uintptr_t> bools, returns, inputs, members;
        for (auto o : all_objects()) {
            const auto kind = name_of(class_of(o));
            if (!kind.ends_with("Property")) continue;
            // A game class can be called SomethingProperty, and default objects hold no layout: only declared ones count.
            const auto owner = name_of(class_of(outer_of(o)));
            if (owner != "Function" && owner != "Class" && owner != "ScriptStruct") continue;
            if (kind == "BoolProperty") bools.push_back(o);
            if (owner != "Function") members.push_back(o);
            else if (name_of(o) == "ReturnValue") returns.push_back(o);
            else inputs.push_back(o);
        }
        auto only_place = [](int64_t from, int64_t to, auto&& fits) {
            int64_t found = -1;
            for (int64_t at = from; at <= to; at += 4)
                if (fits(at)) {
                    if (found >= 0) return int64_t(-1);
                    found = at;
                }
            return found;
        };
        if (m_l.bool_bytes < 0)
            m_l.bool_bytes = only_place((m_l.offset + 4 + 3) & ~int64_t(3), m_l.offset + 0x80, [&](int64_t at) {
                std::map<std::pair<uintptr_t, int32_t>, uint32_t> words;  // bits taken at one offset of one owner
                bool shared = false;
                for (auto p : bools) {
                    const auto mask = val_at<uint32_t>(p + at);
                    auto& taken = words[{ outer_of(p), val_at<int32_t>(p + m_l.offset) }];
                    if (!std::has_single_bit(mask) || (taken & mask)) return false;
                    shared = shared || taken;
                    taken |= mask;
                }
                return shared;  // without two values in one DWORD, any field holding 1 would fit
            });
        if (m_l.property_flags < 0 && returns.size() >= 4)
            m_l.property_flags = only_place(m_l.elem_size + 4, m_l.offset - 8, [&](int64_t at) {
                auto flags = [&](uintptr_t p) { return val_at<uint32_t>(p + at); };
                return std::all_of(returns.begin(), returns.end(), [&](auto p) { return (flags(p) & 0x480) == 0x480; }) &&
                       std::none_of(inputs.begin(), inputs.end(), [&](auto p) { return flags(p) & 0x400; }) &&
                       std::none_of(members.begin(), members.end(), [&](auto p) { return flags(p) & 0x80; });
            });
        log::info("Unreal", "UE3 on/off mask {}, parameter flags {}", m_l.bool_bytes < 0 ? "not found" : util::hex(m_l.bool_bytes),
                  m_l.property_flags < 0 ? "not found" : util::hex(m_l.property_flags));
    }

    bool validate_properties(bool adaptive)
    {
        const bool ue3_64 = adaptive && P == 8 && m_l.name == "ue3";  // nothing there is known without measuring
        if ((adaptive && m_fit) || ue3_64) {
            const auto objects = all_objects();
            const auto missing = measure(m_l, objects, [&](int32_t i) { return name_text(i); });
            if (missing.empty()) {
                m_name_cache.clear();
                m_l.process_event = find_process_event(m_l, objects[0]);
                log::info("Unreal", "Measured the {} layout: properties at 0x{:X}, ProcessEvent {}", m_l.props == Props::FField ? "FProperty" : "UProperty", m_l.offset,
                          m_l.process_event < 0 ? "not found" : std::to_string(m_l.process_event));
                return true;
            }
            if (ue3_64) {
                m_name_cache.clear();
                log::info("Unreal", "Could not measure the layout yet: {} not found. Properties stay off", missing);
                // Without these three even the names of classes would be guesses.
                if (missing == "the class pointer" || missing == "object names" || missing == "the outer pointer") m_names = 0;
                return false;
            }
            log::info("Unreal", "Could not measure the layout yet: {} not found. Trying the known ones", missing);
        }
        auto canvas = find_class("Canvas");
        if (!canvas && adaptive && P == 4 && m_l.name == "ue3") {
            // Some 32-bit games, such as Dishonored, keep an object's name and class elsewhere, so no class is found by name.
            const Layout known = m_l;
            const auto missing = measure(m_l, all_objects(), [&](int32_t i) { return name_text(i); });
            m_name_cache.clear();
            m_index_time = {};
            if (missing.empty()) {
                log::info("Unreal", "Measured the UE3 layout: names at 0x{:X}, properties at 0x{:X}", m_l.oname, m_l.offset);
                return true;
            }
            m_l = known;
            log::info("Unreal", "Could not measure the layout yet: {} not found", missing);
        }
        if (!canvas) { log::info("Unreal", "Waiting for Canvas before validating reflection"); return false; }
        const Layout original = m_l;
        auto matches = [&]() {
            auto props = props_of(canvas);
            auto offset = [&](const char* name, const char* type) {
                for (const auto& p : props)
                    if (p.name == name && p.type == type && valid_scalar(p)) return p.offset;
                return -1;
            };
            int x = offset("OrgX", "FloatProperty"), y = offset("OrgY", "FloatProperty");
            int cx = offset("ClipX", "FloatProperty"), cy = offset("ClipY", "FloatProperty");
            return x > 0 && x % 4 == 0 && y == x + 4 && cx == y + 4 && cy == cx + 4;
        };
        if (adaptive && original.name == "ue3" && P == 4) {
            // Some later UE3 builds put SuperField on UField. Check both
            // inheritance and all four Canvas fields before selecting it.
            auto actor = find_class("Actor"), pawn = find_class("Pawn");
            if (actor && pawn && ptr_at(pawn + 0x3C) == actor && name_of(ptr_at(actor + 0x3C)) == "Object") {
                m_l.super = 0x3C;
                m_l.field_next = 0x40;
                m_l.children = 0x4C;
                m_l.props_size = 0x50;
                m_l.array_dim = 0x44;
                m_l.elem_size = 0x48;
                m_l.offset = 0x64;
                m_l.obj_class = 0x84;
                if (matches()) {
                    log::info("Unreal", "Validated UE3 UField inheritance and Canvas layout");
                    return true;
                }
                m_l = original;
            }
        }
        if (matches()) return true;
        if (!adaptive) { log::warn("Unreal", "Explicit layout did not validate"); return false; }
        // Keep table selection independent of the reflection generation.
        // Try only known property families on a shared pooled-name layout.
        if (original.names == Names::Pool) {
            for (auto id : { "ue4.23", "ue4.25", "ue5.3" }) {
                use_layout(id);
                if (matches()) {
                    log::info("Unreal", "Canvas validated the {} reflection layout", m_l.name);
                    return true;
                }
                m_l = original;
            }
        }
        // Validate descriptor packing against the same four fields. Keep
        // booleans read-only when their separate mask layout is unknown.
        for (int extra : { 0, 8, 16 }) {
            for (int packing : { 0, -4, 4, 8, 12, -8 }) {
                if (!extra && !packing) continue;
                m_l = original;
                m_l.array_dim += extra;
                m_l.elem_size += extra;
                m_l.property_flags = -1; // descriptor packing is not confirmed for flags
                m_l.offset += extra + packing;
                if (matches()) {
                    if (m_l.props == Props::UProperty) {
                        const auto objects = all_objects();
                        m_l.obj_class = property_payload(objects, std::unordered_set<uintptr_t>(objects.begin(), objects.end()));
                    }
                    m_l.bool_bytes = -1;
                    log::info("Unreal", "Validated {} descriptor (prefix {}, packing {})", m_l.name, extra, packing);
                    return true;
                }
            }
        }
        m_l = original;
        log::warn("Unreal", "Canvas declarations did not validate the property layout. Editing is disabled");
        return false;
    }

    std::vector<Prop> props_of(uintptr_t cls, bool declaration = false)
    {
        std::vector<Prop> out;
        Walk bases, members;
        if (m_l.props == Props::UProperty) build_index();
        for (uintptr_t s = cls; bases.visit(s) && out.size() < 2000; s = declaration ? 0 : super_of(s)) {
            if (m_l.props == Props::FField) {
                for (uintptr_t f = ptr_at(s + m_l.child_props); members.visit(f) && out.size() < 2000; f = ptr_at(f + m_l.ff_next)) {
                    Prop p;
                    p.addr = f;
                    p.name = fname(f + m_l.ff_name);
                    p.type = field_kind(f);
                    p.owner_size = val_at<int32_t>(s + m_l.props_size);
                    fill_prop(p);
                    if (!declaration || fits_declaration(p)) out.push_back(p);
                }
            } else {
                for (uintptr_t f = ptr_at(s + m_l.children); members.visit(f) && out.size() < 2000; f = ptr_at(f + m_l.field_next)) {
                    std::string t = name_of(class_of(f));
                    if (t == "Function" || t.find("Property") == std::string::npos) continue;
                    Prop p;
                    p.addr = f;
                    p.name = name_of(f);
                    p.type = t;
                    p.owner_size = val_at<int32_t>(s + m_l.props_size);
                    fill_prop(p);
                    if (declaration ? fits_declaration(p) : in_bounds(p)) out.push_back(p);
                }
                // The ownership index also covers incomplete linked lists.
                if (auto it = m_children.find(s); it != m_children.end()) {
                    for (auto f : it->second) {
                        if (out.size() >= 2000 || !members.visit(f) || outer_of(f) != s) continue;
                        auto type = name_of(class_of(f));
                        if (!type.ends_with("Property")) continue;
                        Prop p;
                        p.addr = f;
                        p.name = name_of(f);
                        p.type = type;
                        p.owner_size = val_at<int32_t>(s + m_l.props_size);
                        fill_prop(p);
                        if (declaration ? fits_declaration(p) : in_bounds(p)) out.push_back(p);
                    }
                }
            }
        }
        return out;
    }

    void fill_prop(Prop& p)
    {
        p.offset = val_at<int32_t>(p.addr + m_l.offset);
        p.size = val_at<int32_t>(p.addr + m_l.elem_size);
        p.dim = val_at<int32_t>(p.addr + m_l.array_dim, 1);
        if (p.type == "BoolProperty" && m_l.name == "ue3") {
            // The DWORD mask, as the byte and bit inside it.
            const auto mask = m_l.bool_bytes >= 0 ? val_at<uint32_t>(p.addr + m_l.bool_bytes) : 0;
            const int bit = std::has_single_bit(mask) ? std::countr_zero(mask) : -1;
            p.byte_offset = bit < 0 ? 0 : uint8_t(bit / 8);
            p.byte_mask = bit < 0 ? 0 : uint8_t(1 << bit % 8);
        } else if (p.type == "BoolProperty" && m_l.bool_bytes >= 0) {
            p.byte_offset = val_at<uint8_t>(p.addr + m_l.bool_bytes + 1);
            p.byte_mask = val_at<uint8_t>(p.addr + m_l.bool_bytes + 3, 0xFF);
        }
    }

    // Switches the reflection layout and keeps what is known about the two tables.
    void use_layout(const std::string& id)
    {
        Layout next = layout_for(id);
        next.objects = m_l.objects, next.index = m_l.index, next.objobjects = m_l.objobjects;
        next.item_size = m_l.item_size, next.item_object = m_l.item_object, next.chunk = m_l.chunk;
        next.arr_data = m_l.arr_data, next.arr_max = m_l.arr_max, next.arr_num = m_l.arr_num;
        next.pool_text = m_l.pool_text, next.pool_shift = m_l.pool_shift, next.name_stride = m_l.name_stride;
        next.entry_name = m_l.entry_name;
        m_l = next;
    }

    // The type name of a UE4.25+ property. Editor-style builds wrap object pointers, with the same memory.
    std::string field_kind(uintptr_t f)
    {
        const uintptr_t cls = ptr_at(f + m_l.ff_class);
        auto kind = cls ? fname(cls + m_l.ffc_name) : std::string();
        return kind == "ObjectPtrProperty" ? "ObjectProperty" : kind == "ClassPtrProperty" ? "ClassProperty" : kind;
    }

    // Where a container property keeps the property of its first element.
    int64_t element_at(uintptr_t p, int64_t otherwise)
    {
        const auto kind = m_l.props == Props::UProperty ? name_of(class_of(p)) : field_kind(p);
        const int64_t at = kind == "ArrayProperty" ? m_l.array_inner : kind == "MapProperty" ? m_l.map_key : kind == "SetProperty" ? m_l.set_element : -1;
        return at >= 0 ? at : otherwise;
    }

    std::vector<std::pair<std::string, int64_t>> enum_values(uintptr_t e)
    {
        std::vector<std::pair<std::string, int64_t>> out;
        if (m_l.enum_names < 0) return out;
        const uintptr_t at = e + m_l.enum_names, names = ptr_at(at) & ~uintptr_t(1), values = ptr_at(at + P) & ~uintptr_t(1);
        const int32_t count = val_at<int32_t>(at + (m_l.enum_split ? 2 * P : P));
        const int64_t pair = ((m_l.name_size + 7) & ~int64_t(7)) + 8;
        for (int32_t i = 0; i < count && i < 4096; i++) {
            const uintptr_t n = names + i * (m_l.enum_split ? m_l.name_size : pair);
            std::optional<int64_t> value;
            if (m_l.enum_value == 1) value = mem::read<uint8_t>(n + pair - 8);
            else value = mem::read<int64_t>(m_l.enum_split ? values + i * 8 : n + pair - 8);
            auto text = fname(n);
            if (!value || text.empty()) break;
            out.emplace_back(std::move(text), *value);
        }
        return out;
    }

    // ---- function calls -------------------------------------------------------

    uint32_t function_flags(uintptr_t f) const { return m_l.func_flags < 0 ? 0 : val_at<uint32_t>(f + m_l.func_flags); }

    // The parameters in order, the return value (flag 0x400) included. Empty when unknown.
    std::vector<Prop> params_of(uintptr_t f)
    {
        std::vector<Prop> out;
        if (!validated_properties || m_l.property_flags < 0) return out;
        for (auto& p : props_of(f, true)) {
            p.flags = val_at<uint64_t>(p.addr + m_l.property_flags);
            if (p.flags & 0x80) out.push_back(p);
        }
        std::sort(out.begin(), out.end(), [](const Prop& a, const Prop& b) { return a.offset < b.offset; });
        return out;
    }

    std::string param_type(const Prop& p)
    {
        if (p.type == "BoolProperty") return "bool";
        if (p.type == "StrProperty") return "string";
        if (p.type == "StructProperty") return name_of(ptr_at(p.addr + m_l.obj_class));
        if (p.type == "ObjectProperty") return name_of(ptr_at(p.addr + m_l.obj_class));
        const auto t = prim(p.type);
        return t.empty() || t == "ptr" ? p.type : t;
    }

    void describe(uintptr_t f, json& row, const char* result_key)
    {
        json params = json::array();
        for (auto& p : params_of(f)) {
            if (p.flags & 0x400) row[result_key] = param_type(p);
            else params.push_back(param_type(p) + " " + p.name);
        }
        row["params"] = params;
    }

    void set_param(uintptr_t base, const Prop& p, const json& v, std::list<std::wstring>& texts, int depth = 0)
    {
        const uintptr_t at = base + p.offset;
        auto text = [&] { return v.is_string() ? v.get<std::string>() : v.dump(); };
        auto fail = [&](const char* need) { throw std::runtime_error(p.name + " needs " + need); };
        const auto t = prim(p.type);
        if (p.type == "BoolProperty") {
            if (!p.byte_mask) fail("a type Seer can not pass yet");
            const bool on = v.is_boolean() ? v.get<bool>() : text() == "true" || text() == "1";
            const auto b = val_at<uint8_t>(at + p.byte_offset);
            mem::write<uint8_t>(at + p.byte_offset, on ? b | p.byte_mask : b & ~p.byte_mask);
        } else if (p.type == "StrProperty") {
            auto& w = texts.emplace_back(util::widen(text()));
            struct { const wchar_t* data; int32_t num, max; } s{ w.c_str(), int32_t(w.size() + 1), int32_t(w.size() + 1) };
            mem::write(at, s);
        } else if (p.type == "NameProperty") {
            // Only a name the game already has can be passed. Object names are all in the cache.
            const auto want = util::lower(text());
            for (auto& [i, n] : m_name_cache)
                if (util::lower(n) == want) { mem::write<int32_t>(at, i); if (m_l.name_size == 12) mem::write<int32_t>(at + (m_l.name_number == 8 ? 4 : 8), i); return; }
            fail("a name the game already uses");
        } else if (p.type == "StructProperty" && depth < 3) {
            // Vectors, rotators and colors: [1, 2, 3] or "1, 2, 3"
            json list = v;
            if (v.is_string()) list = json::parse("[" + v.get<std::string>() + "]", nullptr, false);
            const auto members = props_of(ptr_at(p.addr + m_l.obj_class), true);
            if (!list.is_array() || list.size() > members.size()) fail("its numbers, separated by commas");
            for (size_t i = 0; i < list.size(); i++) {
                if (members[i].offset + members[i].size > p.size) fail("a simpler type");
                set_param(at, members[i], list[i], texts, depth + 1);
            }
        } else if (t == "ptr") {
            const uintptr_t o = v.is_object() && v.contains("object") && v["object"].is_number_unsigned()
                ? picked(v["object"].get<uintptr_t>()) : obj_from_id(text());
            if (!registered_object(o)) fail("an object id such as uobj:0x1234");
            mem::write(at, o);
        } else if (!t.empty()) {
            bool ok = false;
            try { ok = write_typed(at, t, v); } catch (const std::exception&) {}
            if (!ok) fail("a number");
        } else fail("a type Seer can not pass yet");
    }

    json get_param(uintptr_t base, const Prop& p, int depth = 0)
    {
        const uintptr_t at = base + p.offset;
        if (p.type == "BoolProperty") return (val_at<uint8_t>(at + p.byte_offset) & p.byte_mask) != 0;
        if (p.type == "StrProperty") return mem::read_wstr(ptr_at(at), 512);
        if (p.type == "NameProperty") return fname(at);
        if (p.type == "StructProperty" && depth < 3) {
            json out = json::object();
            for (auto& m : props_of(ptr_at(p.addr + m_l.obj_class), true))
                if (m.offset + m.size <= p.size) out[m.name] = get_param(at, m, depth + 1);
            return out;
        }
        const auto t = prim(p.type);
        if (t == "ptr") return ptr_at(at) ? json(obj_id(ptr_at(at))) : json();
        return t.empty() ? json("a " + p.type) : read_typed(at, t);
    }

    std::vector<uintptr_t> funcs_of(uintptr_t cls, bool declaration = false)
    {
        std::vector<uintptr_t> out;
        std::unordered_set<std::string> visible;
        Walk bases, members;
        for (uintptr_t s = cls; bases.visit(s) && out.size() < 2000; s = declaration ? 0 : super_of(s))
            for (uintptr_t f = ptr_at(s + m_l.children); members.visit(f) && out.size() < 2000; f = ptr_at(f + m_l.field_next))
                if (name_of(class_of(f)) == "Function" && visible.insert(name_of(f)).second) out.push_back(f);
        // As in props_of: the ownership index also covers incomplete linked lists.
        Walk owners;
        for (uintptr_t s = cls; owners.visit(s) && out.size() < 2000; s = declaration ? 0 : super_of(s))
            if (auto it = m_children.find(s); it != m_children.end())
                for (uintptr_t f : it->second)
                    if (out.size() < 2000 && outer_of(f) == s && name_of(class_of(f)) == "Function" && visible.insert(name_of(f)).second) out.push_back(f);
        return out;
    }

    std::optional<Prop> find_prop(uintptr_t cls, const std::string& name)
    {
        for (auto& p : props_of(cls))
            if (p.name == name) return p;
        // Features saved by 0.4.0 and older have names without the number at the end.
        for (auto& p : props_of(cls))
            if (unnumbered(p.name) == name) return p;
        return std::nullopt;
    }

    static std::string prim(const std::string& t)
    {
        static const std::unordered_map<std::string, std::string> map = {
            { "IntProperty", "int32" }, { "UInt32Property", "uint32" }, { "Int64Property", "int64" }, { "UInt64Property", "uint64" },
            { "Int16Property", "int16" }, { "UInt16Property", "uint16" }, { "Int8Property", "int8" }, { "ByteProperty", "uint8" },
            { "FloatProperty", "float" }, { "DoubleProperty", "double" }, { "EnumProperty", "uint8" },
            { "ObjectProperty", "ptr" }, { "ClassProperty", "ptr" }, { "WeakObjectProperty", "int32" },
        };
        auto it = map.find(t);
        return it == map.end() ? "" : it->second;
    }

    // SDK declarations may include fixed arrays and zero-offset struct fields.
    // Live access still requires the stricter scalar checks below.
    static bool fits_declaration(const Prop& p)
    {
        return p.offset >= 0 && p.size > 0 && p.dim > 0 &&
               p.owner_size >= p.offset && p.owner_size <= 16 * 1024 * 1024 &&
               p.dim <= (p.owner_size - p.offset) / p.size;
    }

    static bool in_bounds(const Prop& p)
    {
        return p.offset >= static_cast<int32_t>(P) && p.size > 0 && p.dim == 1 &&
               p.owner_size >= p.size && p.owner_size <= 16 * 1024 * 1024 &&
               p.offset <= p.owner_size - p.size;
    }

    bool editable(const Prop& p) const { return validated_properties && valid_scalar(p); }

    // The Explorer and saved features also set a one-byte enum. Discover's list leaves them out.
    bool settable(const Prop& p) const
    {
        if (p.type != "EnumProperty") return editable(p);
        Prop byte = p;
        byte.type = "ByteProperty";
        return editable(byte);
    }

    bool valid_scalar(const Prop& p) const
    {
        if (!in_bounds(p) || p.offset < m_l.outer + static_cast<int64_t>(P)) return false;
        if (p.type == "BoolProperty")
            return m_l.bool_bytes >= 0 && p.byte_offset < p.size && p.byte_mask != 0;
        if (p.type == "EnumProperty" || p.type == "WeakObjectProperty") return false;
        auto t = prim(p.type);
        if (t == "uint8" || t == "int8") return p.size == 1;
        if (t == "uint16" || t == "int16") return p.size == 2;
        if (t == "int32" || t == "uint32" || t == "float") return p.size == 4;
        if (t == "int64" || t == "uint64" || t == "double") return p.size == 8;
        return false;
    }

    json read_prop(uintptr_t o, const Prop& p)
    {
        if (!validated_properties || !in_bounds(p)) return nullptr;
        uintptr_t at = o + p.offset;
        if (p.type == "BoolProperty") {
            if (!valid_scalar(p)) return nullptr;
            auto b = mem::read<uint8_t>(at + p.byte_offset);
            return b ? json((*b & p.byte_mask) != 0) : json();
        }
        if (p.type == "NameProperty") return fname(at);
        if (p.type == "StrProperty") return mem::read_wstr(ptr_at(at), 512);
        if (p.type == "ObjectProperty" || p.type == "ClassProperty") {
            uintptr_t v = ptr_at(at);
            return v ? json(obj_id(v)) : json();
        }
        if (auto t = prim(p.type); !t.empty()) return read_typed(at, t);
        return "@" + util::hex(at);
    }

    bool write_prop(uintptr_t o, const Prop& p, const json& v)
    {
        if (!o || !settable(p)) return false;
        if (p.type == "BoolProperty") {
            if (!v.is_boolean() && v != 0 && v != 1) return false;
        } else {
            if (!v.is_number()) return false;
            double value = v.get<double>();
            if (!std::isfinite(value)) return false;
            auto type = prim(p.type);
            if (type == "float" && std::abs(value) > std::numeric_limits<float>::max()) return false;
            bool sign = type.starts_with("int");
            // A 64-bit integer in range is exact as it is: the double check below would round INT64_MAX out.
            bool exact = p.size == 8 && v.is_number_integer() && (sign ? v <= INT64_MAX : v >= 0);
            if (type != "float" && type != "double" && !exact) {
                double limit = std::ldexp(1.0, p.size * 8 - int(sign));
                if (std::trunc(value) != value || value < (sign ? -limit : 0) || value >= limit) return false;
            }
        }
        int32_t index = val_at<int32_t>(o + m_l.index, -1);
        if (index < 0 || index >= count() || object_at_from(m_objects, index) != o) return false;
        uintptr_t at = o + p.offset;
        if (p.type == "BoolProperty") {
            auto b = mem::read<uint8_t>(at + p.byte_offset);
            if (!b) return false;
            bool on = v.is_boolean() ? v.get<bool>() : v.is_number() ? v.get<double>() != 0 : v == "true";
            uint8_t nb = on ? (*b | p.byte_mask) : (*b & ~p.byte_mask);
            return mem::write<uint8_t>(at + p.byte_offset, nb);
        }
        auto t = prim(p.type);
        return !t.empty() && t != "ptr" && write_typed(at, t, v);
    }

    void bind_property(const std::string& name, const json& b)
    {
        targets::Target t;
        t.name = name;
        t.section = "unreal";
        std::string cname = b.value("class", ""), pname = b.value("property", "");
        uintptr_t c = ready() ? find_class(cname) : 0;
        if (!ready() && still_starting()) return;
        if (!c) {
            t.reason = ready() ? "class " + cname + " not found" : "GObjects or GNames missing";
            targets::report(t);
            return;
        }
        auto props = props_of(c);
        const Prop* hit = nullptr;
        for (auto& p : props)
            if (p.name == pname) hit = &p;
        json entry = b;
        if (hit) {
            t.status = targets::Status::Ok;
            t.via = "reflection";
        } else {
            std::vector<std::string> names;
            for (auto& p : props)
                if (b.value("type", "").empty() || p.type == b.value("type", "")) names.push_back(p.name);
            std::string guess = closest(pname, names);
            for (auto& p : props)
                if (p.name == guess) hit = &p;
            if (hit) {
                t.status = targets::Status::Pending;  // a similar name is one clue, so the user decides
                t.reason = "renamed property: " + pname + " -> " + guess;
                t.via = "closest name";
                entry["property"] = guess;
                targets::Candidate cand;
                cand.note = t.reason;
                cand.votes = 1;
                cand.strong = true;
                cand.rva = hit->offset;
                cand.entry = entry;
                t.candidates.push_back(cand);
            } else {
                t.reason = "property " + pname + " not found on " + cname;
            }
        }
        if (hit) {
            t.rva = hit->offset;
            t.extra = { { "offset", util::hex(hit->offset) }, { "type", hit->type }, { "entry", entry } };
        }
        if (t.status == targets::Status::Pending) t.extra.erase("entry");
        targets::report(t);
    }

    bool is_class(uintptr_t o)
    {
        const auto kind = name_of(class_of(o));
        return kind == "Class" || kind.ends_with("BlueprintGeneratedClass");
    }

    // Default subobjects and Blueprint component templates are not the running game's objects,
    // though only the default object itself is named Default__.
    // shortcut: UE3 archetypes saved in content packages pass. Reading RF_ArchetypeObject would catch them.
    bool is_template(uintptr_t o)
    {
        Walk seen;
        for (uintptr_t x = outer_of(o); seen.visit(x); x = outer_of(x))
            if (name_of(x).starts_with("Default__") || name_of(class_of(x)).ends_with("GeneratedClass")) return true;
        return false;
    }

    // Static functions live on a class's default object, so a call may fall back to that.
    // The object a feature ref names; 0 when a picked one is gone.
    uintptr_t ref_object(const json& ref, bool or_default = false)
    {
        const std::string how = ref.value("instance", ""), cls = ref.value("class", "");
        if (how.rfind("object:", 0) != 0) return find_object(cls, ref.value("object", ""), or_default);
        const uintptr_t o = picked(std::strtoull(how.c_str() + 7, nullptr, 10));
        return o && engine_class(class_of(o), cls) ? o : 0;
    }

    uintptr_t find_object(const std::string& cname, const std::string& oname, bool or_default = false)
    {
        std::string key = cname + "|" + oname;
        if (auto it = m_ref_cache.find(key); it != m_ref_cache.end() && registered_object(it->second) && engine_class(class_of(it->second), cname))
            if (auto n = name_of(it->second); !n.empty() && (oname.empty() || n == oname || unnumbered(n) == oname)) return it->second;
        if (oname.empty())
            for (auto x : local_objects())
                if (engine_class(class_of(x), cname)) return m_ref_cache[key] = x;
        uintptr_t close = 0, fallback = 0, derived = 0;
        std::unordered_map<uintptr_t, int> kinds;  // 2: this class, 1: one built on it
        for (uintptr_t x : all_objects()) {
            const auto [kind, fresh] = kinds.try_emplace(class_of(x), 0);
            if (fresh) kind->second = name_of(kind->first) == cname ? 2 : engine_class(kind->first, cname) ? 1 : 0;
            if (!kind->second) continue;
            std::string n = name_of(x);
            if (n.starts_with("Default__")) {
                if (kind->second == 2 || !fallback) fallback = x;
                continue;
            }
            if (is_template(x)) continue;
            if (oname.empty() || n == oname) {
                if (kind->second == 2) return m_ref_cache[key] = x;
                if (!derived) derived = x;
                continue;
            }
            // Features saved by 0.4.0 and older have names without the number at the end.
            if (!close && unnumbered(n) == oname) close = x;
        }
        if (derived) close = derived;
        if (close) m_ref_cache[key] = close;
        return close ? close : or_default ? fallback : 0;
    }

    std::pair<uintptr_t, std::optional<Prop>> resolve_ref(const json& ref, json* element = nullptr)
    {
        retry_properties();
        std::string pname = ref.value("property", "");
        uintptr_t o = ref_object(ref);
        if (!o) return { 0, std::nullopt };
        // Keep the UObject as the lifetime anchor, including for fields inside structs.
        size_t start = 0;
        uintptr_t schema = class_of(o);
        int base = 0, extent = 0;
        for (int depth = 0; depth < 12; ++depth) {
            auto end = pname.find('.', start);
            CollectionStep step;
            if (!step.parse(pname.substr(start, end - start))) break;
            auto prop = find_prop(schema, step.member);
            if (base || step.index >= 0) {
                prop.reset();
                Walk visited;
                for (auto c = schema; !prop && visited.visit(c); c = super_of(c))
                    for (auto& candidate : props_of(c, true))
                        if (candidate.name == step.member) { prop = candidate; break; }
            }
            if (!prop || !fits_declaration(*prop)) break;
            if (!base) extent = prop->owner_size;
            if (prop->owner_size > extent - base) break;
            prop->offset += base;
            prop->owner_size = extent;
            if (!step.selector.empty()) {
                // Only the default 64-bit UE4 and UE5 sparse layout with reflected int32 children.
                const bool map = prop->type == "MapProperty";
                if (!element || !validated_properties || !registered_object(o) || P != 8 ||
                    m_l.name == "ue3" || prop->size != 80 || !in_bounds(*prop) ||
                    (!map && prop->type != "SetProperty") || end != std::string::npos ||
                    !step.selector.starts_with("key:") ||
                    (ref.contains("_seerOwner") && ref.at("_seerOwner") != obj_id(o))) break;
                int32_t keyValue = 0;
                const auto last = step.selector.data() + step.selector.size();
                auto parsed = std::from_chars(step.selector.data() + 4, last, keyValue);
                if (parsed.ec != std::errc{} || parsed.ptr != last) break;
                auto integer_child = [&](int index) {
                    auto child = ptr_at(prop->addr + element_at(prop->addr, m_l.obj_class) + index * P);
                    if (!child || child == prop->addr || val_at<int32_t>(child + m_l.elem_size) != 4 ||
                        val_at<int32_t>(child + m_l.array_dim) != 1) return false;
                    if (m_l.props == Props::UProperty)
                        return registered_object(child) && outer_of(child) == prop->addr && name_of(class_of(child)) == "IntProperty";
                    return field_kind(child) == "IntProperty";
                };
                if (!integer_child(0) || (map && !integer_child(1))) break;
                auto result = sparse_integer(o + prop->offset, map, keyValue,
                    [](uintptr_t at, void* buffer, size_t count) { return mem::read(at, buffer, count); });
                if (result && registered_object(o)) *element = map ? json(*result) : json(*result != 0);
                break;
            }
            if (prop->dim > 1) {
                if (step.index < 0 || step.index >= prop->dim) break;
                prop->offset += step.index * prop->size;
                prop->dim = 1;
            } else if (step.index >= 0) {
                // Only dereference reflected object arrays. Never write into a reallocatable buffer.
                if (!validated_properties || prop->type != "ArrayProperty" || !in_bounds(*prop) ||
                    prop->size != P + 8) break;
                auto inner = ptr_at(prop->addr + element_at(prop->addr, m_l.obj_class));
                if (!inner || inner == prop->addr) break;
                auto kind = m_l.props == Props::UProperty ? name_of(class_of(inner)) : field_kind(inner);
                const auto stride = val_at<int32_t>(inner + m_l.elem_size);
                auto at = o + prop->offset;
                auto data = ptr_at(at);
                auto num = val_at<int32_t>(at + P, -1), cap = val_at<int32_t>(at + P + 4, -1);
                if (!data || step.index >= num || num > cap || cap > 1000000) break;
                if (end == std::string::npos) {
                    // Return a copy only. A TArray may move before a later write.
                    if (!element || kind == "BoolProperty" || !registered_object(o) ||
                        (ref.contains("_seerOwner") && ref.at("_seerOwner") != obj_id(o))) break;
                    Prop scalar = *prop;
                    scalar.type = kind;
                    scalar.size = stride;
                    if (!valid_scalar(scalar) || size_t(num) > (UINTPTR_MAX - data) / size_t(stride)) break;
                    auto value = read_typed(data + size_t(step.index) * stride, prim(kind));
                    if (ptr_at(at) == data && val_at<int32_t>(at + P, -1) == num &&
                        val_at<int32_t>(at + P + 4, -1) == cap && registered_object(o))
                        *element = value;
                    break;
                }
                if (kind != "ObjectProperty" || stride != P || size_t(num) > (UINTPTR_MAX - data) / P) break;
                auto item = ptr_at(data + P * size_t(step.index));
                auto index = item ? val_at<int32_t>(item + m_l.index, -1) : -1;
                if (index < 0 || index >= count() || object_at_from(m_objects, index) != item ||
                    ptr_at(at) != data || val_at<int32_t>(at + P, -1) != num || ptr_at(data + P * size_t(step.index)) != item) break;
                o = item;
                schema = class_of(o);
                base = 0;
                start = end + 1;
                continue;
            }
            if (!in_bounds(*prop)) break;
            if (end == std::string::npos) {
                if (ref.contains("_seerOwner") && ref.at("_seerOwner") != obj_id(o)) break;
                return { o, prop };
            }
            if (!validated_properties) break;
            if (prop->type == "StructProperty") {
                schema = ptr_at(prop->addr + m_l.obj_class);
                if (!schema || name_of(class_of(schema)) != "ScriptStruct" ||
                    val_at<int32_t>(schema + m_l.props_size) != prop->size) break;
                base = prop->offset;
                extent = base + prop->size;
            } else {
                if (prop->type != "ObjectProperty" || prop->size != sizeof(uintptr_t)) break;
                o = ptr_at(o + prop->offset);
                if (!registered_object(o) || name_of(o).empty() || !class_of(o)) break;
                schema = class_of(o);
                base = 0;
            }
            start = end + 1;
        }
        return { 0, std::nullopt };
    }
};

}

std::unique_ptr<Engine> make_unreal() { return std::make_unique<UnrealEngine>(); }

}
