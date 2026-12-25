#include "engines/unreal_sparse.hpp"
#include "core/main_thread.hpp"
#include "engines/collection_path.hpp"
// Unreal explorer for UE3, UE4 and UE5. Finds GObjects and GNames (anchors from the
// "unreal" section of mod_offsets.json first, a data scan second), then walks
// objects, classes and reflected properties. Every offset can be overridden in
// "unreal.offsets" because studios change engine structs.
#include "engines/common.hpp"
#include "self/self.hpp"
#include "engines/unreal_signature.hpp"
#include "engines/unreal_layout.hpp"
#include "engines/unreal_sdk.hpp"
#include "engines/factories.hpp"
#include "loathe/game.hpp"
#include "loathe/guard.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/files.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"

#include <windows.h>

#include <algorithm>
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
        apply_overrides(m_l, offsets);
        const bool detect = sec.value("layout", "").empty() && offsets.empty();
        // Respect supplied layouts and bindings. Only try alternatives for
        // automatically selected UE4/5 tables, never for explicit offsets.
        bool automatic = detect && !sec.contains("GObjects") && !sec.contains("GNames") && lay != "ue3";
        m_fit = detect && lay != "ue3";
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
        m_name_cache.clear();
        m_index_time = {};
        m_children.clear();
        m_ref_cache.clear();
        if (automatic && ready()) {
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
        return call([&] { return find_object(ref.value("class", ""), ref.value("object", ""), true); }, ref.value("function", ""), args, true);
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
                reinterpret_cast<void(*)(uintptr_t, uintptr_t, void*)>(pe)(o, f, params.data());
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
    json dump(const std::filesystem::path& dir) override
    {
        std::lock_guard lock(m_mutex);
        if (!ready()) return { { "files", json::array() }, { "notes", { "Unreal is not ready: GObjects or GNames were not found, so there is nothing to dump" } } };
        retry_properties();
        namespace fs = std::filesystem;
        fs::path root = dir / L"unreal";
        std::error_code ec;
        fs::create_directories(root / L"sdk", ec);
        std::string objects;
        std::map<std::string, std::string> packages;
        std::string enums;
        size_t n_obj = 0, n_cls = 0;
        auto prefix = [&](uintptr_t c, bool is_struct) {
            if (is_struct) return std::string("F");
            Walk bases;
            for (uintptr_t s = c; bases.visit(s); s = super_of(s))
                if (name_of(s) == "Actor") return std::string("A");
            return std::string("U");
        };
        build_index();
        using namespace unreal_sdk;
        const auto inventory = all_objects();
        std::unordered_set<uintptr_t> live(inventory.begin(), inventory.end());
        std::unordered_map<uintptr_t, std::string> types;
        std::vector<uintptr_t> enum_types;
        std::unordered_map<std::string, int32_t> enum_sizes;  // from the properties that hold them
        std::unordered_set<std::string> identifiers{ "FString", "FText", "FName", "FBool", "FDelegate", "FMulticastDelegate", "Unresolved", "Field" };
        std::string declarations = preamble;
        const auto payload = property_payload(inventory, live);
        for (auto o : inventory) {
            const auto kind = name_of(class_of(o));
            const bool record = kind == "ScriptStruct" || kind == "UserDefinedStruct";
            const bool enumeration = kind == "Enum" || kind == "UserDefinedEnum";
            if (record || enumeration || is_class(o)) {
                auto id = unique(identifiers, (enumeration ? std::string("E") : prefix(o, record)) + identifier(name_of(o)));
                types[o] = id;
                if (enumeration) enum_types.push_back(o);  // defined once the field sizes are known
                else declarations += "struct " + id + ";\n";
            }
        }
        auto child = [&](uintptr_t p, unsigned index) -> std::pair<uintptr_t, std::string> {
            auto q = ptr_at(p + element_at(p, payload) + P * index);
            if (!q || q == p) return {};
            std::string kind;
            if (m_l.props == Props::UProperty) {
                if (!live.contains(q) || outer_of(q) != p) return {};
                kind = name_of(class_of(q));
            } else {
                kind = field_kind(q);
            }
            if (!kind.ends_with("Property")) return {};
            return {q, kind};
        };
        auto leaf = [&](uintptr_t p, const std::string& kind) -> std::string {
            static const std::map<std::string, std::string> primitives{
                {"IntProperty","std::int32_t"}, {"Int8Property","std::int8_t"}, {"Int16Property","std::int16_t"},
                {"Int64Property","std::int64_t"}, {"UInt16Property","std::uint16_t"}, {"UInt32Property","std::uint32_t"},
                {"UInt64Property","std::uint64_t"}, {"FloatProperty","float"}, {"DoubleProperty","double"},
                {"DelegateProperty","FDelegate"}, {"MulticastDelegateProperty","FMulticastDelegate"},
                {"MulticastInlineDelegateProperty","FMulticastDelegate"}, {"MulticastSparseDelegateProperty","FMulticastDelegate"},
                {"BoolProperty","FBool"}, {"NameProperty","FName"}, {"StrProperty","FString"}, {"TextProperty","FText"}
            };
            if (auto it = primitives.find(kind); it != primitives.end()) return it->second;
            bool cls = kind == "ClassProperty" || kind == "SoftClassProperty" || kind == "AssetClassProperty";
            auto target = ptr_at(p + payload + ((cls || kind == "EnumProperty") ? P : 0));
            if (kind == "ByteProperty" && !target) return "std::uint8_t";
            auto it = types.find(target);
            if (it == types.end()) return "Unresolved";
            const auto& id = it->second;
            if (kind == "StructProperty") return id.starts_with('F') ? id : "Unresolved";
            if (kind == "EnumProperty" || kind == "ByteProperty") return id.starts_with('E') ? id : "Unresolved";
            if (!id.starts_with('U') && !id.starts_with('A')) return "Unresolved";
            if (cls) return "ClassRef<" + id + ">";
            if (kind == "ObjectProperty" || kind == "ComponentProperty" || kind == "ObjectPtrProperty") return "ObjectRef<" + id + ">";
            if (kind == "LazyObjectProperty") return "LazyRef<" + id + ">";
            if (kind == "WeakObjectProperty") return "WeakRef<" + id + ">";
            if (kind == "SoftObjectProperty" || kind == "AssetObjectProperty") return "SoftRef<" + id + ">";
            if (kind == "InterfaceProperty") return "InterfaceRef<" + id + ">";
            return "Unresolved";
        };
        std::string unresolved;
        size_t containers = 0, partial = 0;
        auto resolved = [&](const Prop& p) { return unreal_sdk::resolve(p.addr, p.type, child, leaf); };
        for (uintptr_t o : inventory) {
            std::string cname = name_of(class_of(o));
            objects += std::format("{} {} {}\n", util::hex(o), cname, path_of(o));
            n_obj++;
            if (cname == "Enum" || cname == "UserDefinedEnum") {
                enums += path_of(o) + "\n";
                for (auto& [n, v] : enum_values(o)) enums += std::format("    {} = {}\n", n, v);
            }
            const bool a_class = is_class(o);
            bool is_struct = cname == "ScriptStruct" || cname == "UserDefinedStruct";
            if (!a_class && !is_struct) continue;
            uintptr_t pkg = o;
            for (int i = 0; i < 16 && outer_of(pkg); i++) pkg = outer_of(pkg);
            std::string pname = name_of(pkg);
            if (auto sl = pname.rfind('/'); sl != std::string::npos) pname = pname.substr(sl + 1);
            if (pname.empty()) pname = "Unknown";
            uintptr_t sup = super_of(o);
            int32_t size = val_at<int32_t>(o + m_l.props_size);
            int32_t sup_size = sup ? val_at<int32_t>(sup + m_l.props_size) : 0;
            if (!types.contains(o)) continue;
            const auto& id = types.at(o);
            auto comment = [](std::string s) {
                for (char& c : s) if (c == '\\' || static_cast<unsigned char>(c) < 32) c = ' ';
                return s;
            };
            std::string line = std::format("// {} {}\nstruct {} {{\n", a_class ? "Class" : "Struct", comment(path_of(o)), id);
            std::unordered_set<std::string> fields_used;
            if (types.contains(sup)) line += "    using Base = " + types.at(sup) + ";\n";
            if (size > 0 && size <= 16 * 1024 * 1024)
                line += std::format("    std::byte storage[0x{:X}];\n", size);
            else line += "    // Unknown size. No byte storage.\n";
            int32_t cursor = sup_size;
            const bool sized = size > 0 && size <= 16 * 1024 * 1024 &&
                               (!sup || (sup_size > 0 && sup_size <= size));
            auto gap = [&](int32_t end) {
                if (sized && cursor < end)
                    line += std::format("    // Unreflected bytes at 0x{:04X}, length 0x{:X}\n", cursor, end - cursor);
            };
            for (const auto& p : own_props(o)) {
                gap(p.offset);
                int32_t bytes = p.size * p.dim; // bounded by fits_declaration
                auto type = resolved(p);
                if (type.starts_with('E')) enum_sizes.try_emplace(type, p.size);
                if (type.starts_with("T")) {
                    ++containers;
                    if (type.find("Unresolved") != std::string::npos) {
                        ++partial;
                        unresolved += comment(path_of(o)) + "." + comment(p.name) + ": " + type;
                        for (unsigned i = 0; i < (p.type == "MapProperty" ? 2u : 1u); ++i) {
                            auto q = ptr_at(p.addr + element_at(p.addr, payload) + i * P);
                            auto [valid, kind] = child(p.addr, i);
                            unresolved += !q ? " [null descriptor]" : valid ? " [" + kind + "]" : " [unverified descriptor]";
                        }
                        unresolved += "\n";
                    }
                }
                auto field = unique(fields_used, "field_" + identifier(p.name));
                unsigned mask = p.type == "BoolProperty" && m_l.bool_bytes >= 0 && p.byte_offset < p.size ? p.byte_mask : 0;
                line += std::format("    using {} = Field<{}, 0x{:X}, {}, {}, {}, {}>; // {} {}",
                                    field, type, p.offset, p.size, p.dim, mask, mask ? p.byte_offset : 0, comment(p.type), comment(p.name));
                if (p.type == "BoolProperty" && p.byte_mask && p.byte_mask != 0xFF && p.byte_offset < p.size)
                    line += std::format(" byte +{} mask 0x{:02X}", p.byte_offset, p.byte_mask);
                if (p.offset < cursor) line += " shared or overlapping storage";
                line += "\n";
                cursor = std::max(cursor, p.offset + bytes);
            }
            gap(size);
            // Function child properties can include locals. Don't infer a calling ABI.
            std::unordered_set<uintptr_t> seen;
            auto function = [&](uintptr_t f) {
                if (outer_of(f) != o || name_of(class_of(f)) != "Function" || !seen.insert(f).second) return;
                const auto fields = own_props(f);
                std::string signature;
                if (validated_properties && m_l.property_flags >= m_l.elem_size + 4 &&
                    m_l.property_flags <= m_l.offset - 8 && m_l.property_flags >= 0) {
                    std::vector<unreal_sdk::FrameMember> frame;
                    for (const auto& field : fields) {
                        auto flags = mem::read<uint64_t>(field.addr + m_l.property_flags);
                        if (!flags) { frame.clear(); break; }
                        frame.push_back({resolved(field), field.name, field.dim, *flags});
                    }
                    signature = unreal_sdk::signature(name_of(f), frame);
                }
                line += "    // function " + (signature.empty() ? comment(name_of(f)) : comment(signature)) + "\n";
                for (const auto& field : fields)
                    line += std::format("    //   frame +0x{:X}: {} {} ({} bytes)\n",
                                        field.offset, resolved(field), comment(field.name), field.size * field.dim);
            };
            Walk children;
            for (uintptr_t f = ptr_at(o + m_l.children); children.visit(f); f = ptr_at(f + m_l.field_next))
                function(f);
            if (auto it = m_children.find(o); it != m_children.end()) {
                auto owned = it->second; // own_props may refresh the index
                for (auto f : owned) function(f);
            }
            line += "};\n\n";
            if (size > 0 && size <= 16 * 1024 * 1024)
                line += std::format("static_assert(sizeof({}) == 0x{:X});\n\n", id, size);
            packages[pname] += line;
            n_cls++;
        }
        for (auto e : enum_types) declarations += enum_declaration(types.at(e), enum_values(e), enum_sizes);
        declarations += "}\n";
        json files = json::array();
        auto put = [&](const fs::path& p, const std::string& text) {
            if (!files::write_atomic(p, text)) throw std::runtime_error("Could not write Unreal dump file " + util::narrow(p.filename().wstring()));
            files.push_back(util::narrow(fs::relative(p, dir, ec).wstring()));
        };
        put(root / L"unresolved.txt", unresolved.empty() ? "No unresolved container fields.\n" : unresolved);
        put(root / L"objects.txt", objects);
        put(root / L"enums.txt", enums);
        put(root / L"sdk" / L"Types.hpp", declarations);
        std::string umbrella = "#pragma once\n#include \"Types.hpp\"\n";
        std::unordered_set<std::string> filenames{"types","sdk"};
        for (auto& [pkg, text] : packages) {
            std::string base = "Pkg_" + identifier(pkg), safe = base;
            for (int i = 2; !filenames.insert(util::lower(safe)).second; ++i) safe = base + "_" + std::to_string(i);
            put(root / L"sdk" / util::widen(safe + ".hpp"),
                "#pragma once\n#include \"Types.hpp\"\nnamespace seer_sdk {\n" + text + "}\n");
            umbrella += "#include \"" + safe + ".hpp\"\n";
        }
        put(root / L"sdk" / L"SDK.hpp", umbrella);
        log::info("Unreal", "Container payload 0x{:X}, {} fields, {} incomplete", payload, containers, partial);
        return { { "files", files },
                 { "notes", { std::format("{} objects, {} classes and structs in {} packages ({} layout)", n_obj, n_cls, packages.size(), m_l.name), std::format("{} container fields, {} incomplete", containers, partial) } } };
    }

    // As wide as the fields that hold it, or as its values need when nothing does.
    static std::string enum_declaration(const std::string& id, const std::vector<std::pair<std::string, int64_t>>& values,
                                        const std::unordered_map<std::string, int32_t>& sizes)
    {
        int64_t low = 0, high = 0;
        for (auto& [_, v] : values) low = std::min(low, v), high = std::max(high, v);
        const auto used = sizes.find(id);
        const int bytes = used != sizes.end() ? used->second : low < INT32_MIN || high > INT32_MAX ? 8 : low < 0 || high > 255 ? 4 : 1;
        const int bits = bytes == 2 || bytes == 4 || bytes == 8 ? bytes * 8 : 8;
        std::string out = std::format("enum class {} : std::{}int{}_t {{\n", id, low < 0 ? "" : "u", bits);
        std::unordered_set<std::string> taken;
        for (auto& [full, v] : values) {
            // The engine's own MAX entry can be one past what the field holds.
            if (bits < 64 && (low < 0 ? v >= (int64_t(1) << (bits - 1)) : v >= (int64_t(1) << bits))) continue;
            const auto at = full.rfind("::");
            auto name = unreal_sdk::identifier(at == std::string::npos ? full : full.substr(at + 2));
            if (!(name[0] >= 'A' && name[0] <= 'Z')) name = "_" + name;  // never a keyword
            out += std::format("    {} = {},\n", unreal_sdk::unique(taken, name), v);
        }
        return out + "};\n";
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

        // Exact names: a game's own package may contain words like Online or Editor.
        static const std::unordered_set<std::string> engine_packages{
            "/Script/CoreUObject", "/Script/Engine", "/Script/UMG", "/Script/Slate", "/Script/SlateCore", "/Script/InputCore",
            "/Script/AIModule", "/Script/NavigationSystem", "/Script/GameplayTags", "/Script/GameplayTasks", "/Script/MovieScene",
            "/Script/MovieSceneTracks", "/Script/MovieSceneCapture", "/Script/LevelSequence", "/Script/CinematicCamera",
            "/Script/Niagara", "/Script/Paper2D", "/Script/Landscape", "/Script/Foliage", "/Script/MediaAssets", "/Script/AudioMixer",
            "/Script/AnimGraphRuntime", "/Script/ClothingSystemRuntime", "/Script/ProceduralMeshComponent", "/Script/CableComponent",
            "/Script/HeadMountedDisplay", "/Script/MoviePlayer", "/Script/EngineSettings", "/Script/PacketHandler",
            "/Script/OnlineSubsystem", "/Script/OnlineSubsystemUtils", "/Script/OnlineSubsystemSteam", "/Script/UnrealEd",
            // UE3
            "Core", "Engine", "GameFramework", "GFxUI", "IpDrv", "UnrealEd", "WinDrv", "OnlineSubsystemSteamworks" };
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

private:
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

    // GObjects / GNames: anchors first, then a scan of the exe's data.
    uintptr_t find_global(const json& sec, const std::string& what)
    {
        if (sec.contains(what) && sec[what].is_object()) {
            auto t = targets::resolve_def("unreal", what, sec[what]);
            if (t.address) {
                // "deref": true means the anchor finds a pointer to the array, as UE4 GNames is.
                return sec[what].value("deref", false) ? ptr_at(t.address) : t.address;
            }
        }
        uintptr_t found = what == "GNames" ? scan_names() : scan_objects();
        targets::Target t;
        t.name = what;
        t.section = "unreal";
        if (found) {
            auto exe = scan::module();
            t.status = targets::Status::Ok;
            t.address = found;
            t.rva = exe && found > exe->base && found - exe->base < exe->size ? static_cast<uint32_t>(found - exe->base) : 0;
            t.module = exe ? exe->name : "";
            t.via = "data scan";
        } else if (still_starting()) {
            log::info("Unreal", "{} is not there yet. Seer looks again shortly.", what);
            return 0;
        } else {
            t.status = targets::Status::Broken;
            t.reason = "not found by anchors or by the data scan";
        }
        targets::report(t);
        return found;
    }

    template <class F> uintptr_t scan_data(F&& looks_right)
    {
        auto exe = scan::module();
        if (!exe) return 0;
        auto img = Image::open(*exe);
        if (!img) return 0;
        uintptr_t hit = 0;
        for (auto& r : img->data()) {
            for (uintptr_t a = r.begin; a + 0x40 < r.end && !hit; a += P) {
                auto g = guarded([&] {
                    if (looks_right(a)) hit = a;
                });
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

    uintptr_t scan_names()
    {
        switch (m_l.names) {
        case Names::Pool:
            // Blocks[0] starts with the "None" entry: its header, then the text.
            return scan_data([&](uintptr_t a) {
                uintptr_t b0 = ptr_at(a + m_l.pool_blocks);
                if (!b0 || !(m_fit ? fit_pool(m_l, a) : is_none(b0 + m_l.pool_text))) return false;
                // The current block, then the byte cursor in it. Small games fit in block 0.
                return val_at<uint32_t>(a + 8) > 0 || (val_at<uint32_t>(a + 12) > 0x1000 && !ptr_at(a + m_l.pool_blocks + P));
            });
        case Names::Chunked: {
            // GNames is a pointer to TNameEntryArray, whose first chunk's first entry is "None".
            auto slot = scan_data([&](uintptr_t a) {
                uintptr_t arr = ptr_at(a);
                uintptr_t chunk = ptr_at(arr);
                uintptr_t e0 = ptr_at(chunk);
                if (!e0) return false;
                if (is_none(e0 + m_l.entry_name)) return true;
                if (m_fit)
                    for (int64_t at : { 0x08, 0x0C, 0x14, 0x18 })
                        if (is_none(e0 + at)) { m_l.entry_name = at; return true; }
                return false;
            });
            // name_text indexes the chunk array, not the slot holding its address.
            return slot ? ptr_at(slot) : 0;
        }
        case Names::Array:
            return scan_data([&](uintptr_t a) {
                uintptr_t data = ptr_at(a);
                int32_t num = val_at<int32_t>(a + P), max = val_at<int32_t>(a + P + 4);
                if (!data || num < 100 || num > max || max > 10'000'000) return false;
                uintptr_t e0 = ptr_at(data), e1 = ptr_at(data + P);
                return e0 && e1 && (is_none(e0 + m_l.entry_name) || is_none(e0 + m_l.entry_name, true));
            });
        }
        return 0;
    }

    uintptr_t scan_objects()
    {
        if (m_fit)
            return scan_data([&](uintptr_t a) { return fit_objects(m_l, a); });
        // The first two indices alone also matched unrelated arrays at UE3 startup.
        // Require independent samples before exposing this table to Explorer.
        auto ok = [&](uintptr_t base) {
            for (int i : {0, 1, 3, 7, 15}) {
                uintptr_t o = object_at_from(base, i);
                if (!o || val_at<int32_t>(o + m_l.index, -1) != i) return false;
            }
            return true;
        };
        return scan_data([&](uintptr_t a) {
            int32_t n = count_from(a);
            return n > 100 && n < 10'000'000 && ok(a);
        });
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

    bool engine_class(uintptr_t cls, const std::string& requested)
    {
        if (name_of(cls) == requested) return true;
        if (requested != "GameEngine" && requested != "GameViewportClient") return false;
        Walk visited;
        for (auto base = super_of(cls); visited.visit(base); base = super_of(base))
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
            if (kind == "BoolProperty") bools.push_back(o);
            if (name_of(class_of(outer_of(o))) != "Function") members.push_back(o);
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
        if (adaptive && m_fit) {
            const auto objects = all_objects();
            const auto missing = measure(m_l, objects, [&](int32_t i) { return name_text(i); });
            if (missing.empty()) {
                m_name_cache.clear();
                m_l.process_event = find_process_event(m_l, objects[0]);
                log::info("Unreal", "Measured the {} layout: properties at 0x{:X}, ProcessEvent {}", m_l.props == Props::FField ? "FProperty" : "UProperty", m_l.offset,
                          m_l.process_event < 0 ? "not found" : std::to_string(m_l.process_event));
                return true;
            }
            log::info("Unreal", "Could not measure the layout yet: {} not found. Trying the known ones", missing);
        }
        auto canvas = find_class("Canvas");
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
            auto value = mem::read<int64_t>(m_l.enum_split ? values + i * 8 : n + pair - 8);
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
            const uintptr_t o = obj_from_id(text());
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
    uintptr_t find_object(const std::string& cname, const std::string& oname, bool or_default = false)
    {
        std::string key = cname + "|" + oname;
        if (auto it = m_ref_cache.find(key); it != m_ref_cache.end() && registered_object(it->second) && engine_class(class_of(it->second), cname))
            if (auto n = name_of(it->second); !n.empty() && (oname.empty() || n == oname || unnumbered(n) == oname)) return it->second;
        if (oname.empty())
            for (auto x : local_objects())
                if (engine_class(class_of(x), cname)) return m_ref_cache[key] = x;
        uintptr_t close = 0, fallback = 0;
        for (uintptr_t x : all_objects()) {
            if (!engine_class(class_of(x), cname)) continue;
            std::string n = name_of(x);
            if (n.starts_with("Default__")) { fallback = x; continue; }
            if (is_template(x)) continue;
            if (oname.empty() || n == oname) return m_ref_cache[key] = x;
            // Features saved by 0.4.0 and older have names without the number at the end.
            if (!close && unnumbered(n) == oname) close = x;
        }
        if (close) m_ref_cache[key] = close;
        return close ? close : or_default ? fallback : 0;
    }

    std::pair<uintptr_t, std::optional<Prop>> resolve_ref(const json& ref, json* element = nullptr)
    {
        retry_properties();
        std::string pname = ref.value("property", "");
        uintptr_t o = find_object(ref.value("class", ""), ref.value("object", ""));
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
