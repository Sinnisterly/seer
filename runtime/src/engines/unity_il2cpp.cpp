#include "engines/collection_path.hpp"
// Unity IL2CPP explorer. IL2CPP compiles the game's C# to native code, but the
// runtime keeps the full metadata (assemblies, classes, fields, properties, methods)
// in memory, already decrypted, and offers it through the il2cpp_* exports of
// GameAssembly.dll. Everything here reads that live metadata, so an encrypted
// global-metadata.dat on disk does not matter.
//
// Unity allows most of its API only on the game's main thread, so anything that
// runs game code (property getters, method calls, finding objects) is sent there
// through core/main_thread. Plain field reads and writes go straight to memory.
#include "core/unity_close.hpp"
#include "core/main_thread.hpp"
#include "engines/il2cpp_skip.hpp"
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "self/self.hpp"
#include "self/il2cpp_writers.hpp"
#include "loathe/image.hpp"
#include "loathe/memory.hpp"
#include "loathe/guard.hpp"
#include "loathe/log.hpp"
#include "loathe/files.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"

#include <windows.h>
#include "core/internal.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace loathe::engines {

namespace {

constexpr size_t P = sizeof(void*);
constexpr int FIELD_STATIC = 0x10, FIELD_INITONLY = 0x20, FIELD_LITERAL = 0x40;
constexpr int METHOD_STATIC = 0x10, METHOD_FINAL = 0x20, METHOD_VIRTUAL = 0x40, METHOD_ABSTRACT = 0x400, METHOD_SPECIAL = 0x800;
constexpr int CLASS_INTERFACE = 0x20, CLASS_ABSTRACT = 0x80, CLASS_SEALED = 0x100;

// Il2CppTypeEnum values.
const std::map<int, std::string> kPrim = {
    { 0x02, "bool" }, { 0x03, "char" }, { 0x04, "int8" }, { 0x05, "uint8" }, { 0x06, "int16" }, { 0x07, "uint16" },
    { 0x08, "int32" }, { 0x09, "uint32" }, { 0x0A, "int64" }, { 0x0B, "uint64" }, { 0x0C, "float" }, { 0x0D, "double" },
    { 0x18, P == 8 ? "int64" : "int32" }, { 0x19, P == 8 ? "uint64" : "uint32" },  // IntPtr, UIntPtr
};
constexpr int T_VOID = 0x01, T_STRING = 0x0E, T_PTR = 0x0F, T_VALUETYPE = 0x11, T_CLASS = 0x12, T_ARRAY = 0x14, T_GENERICINST = 0x15,
              T_OBJECT = 0x1C, T_SZARRAY = 0x1D;

constexpr size_t kPrimSize(int t)
{
    switch (t) {
    case 0x02: case 0x04: case 0x05: return 1;
    case 0x03: case 0x06: case 0x07: return 2;
    case 0x08: case 0x09: case 0x0C: return 4;
    case 0x0A: case 0x0B: case 0x0D: return 8;
    case 0x18: case 0x19: return P;
    default: return 0;
    }
}

// Getters that make copies or allocate when read. Reading them every second leaks.
const std::set<std::string> kSkipProps = { "material", "materials", "mesh", "mainTexture", "sharedMesh" };

struct Api
{
#define F(ret, name, ...) ret (*name)(__VA_ARGS__) = nullptr;
    F(void*, domain_get)
    F(void*, thread_attach, void*)
    F(void*, thread_current)
    F(void, thread_detach, void*)
    F(void**, domain_get_assemblies, void*, size_t*)
    F(void*, assembly_get_image, void*)
    F(const char*, image_get_name, void*)
    F(size_t, image_get_class_count, void*)
    F(void*, image_get_class, void*, size_t)
    F(const char*, class_get_name, void*)
    F(const char*, class_get_namespace, void*)
    F(void*, class_get_parent, void*)
    F(void*, class_get_fields, void*, void**)
    F(void*, class_get_methods, void*, void**)
    F(void*, class_get_properties, void*, void**)
    F(void*, class_from_name, void*, const char*, const char*)
    F(void*, class_get_type, void*)
    F(void*, class_from_type, void*)
    F(bool, class_is_enum, void*)
    F(void*, class_enum_basetype, void*)
    F(bool, class_is_valuetype, void*)
    F(int32_t, class_value_size, void*, uint32_t*)
    F(int, class_get_flags, void*)
    F(bool, class_is_interface, void*)
    F(bool, class_has_attribute, void*, void*)
    F(void*, class_get_declaring_type, void*)
    F(int32_t, class_instance_size, void*)
    F(void*, class_get_interfaces, void*, void**)
    F(void*, class_get_events, void*, void**)
    F(void*, class_get_nested_types, void*, void**)
    F(void*, class_get_element_class, void*)
    F(int, class_array_element_size, void*)
    F(bool, class_is_assignable_from, void*, void*)
    F(const char*, field_get_name, void*)
    F(size_t, field_get_offset, void*)
    F(void*, field_get_type, void*)
    F(int, field_get_flags, void*)
    F(void, field_static_get_value, void*, void*)
    F(void, field_static_set_value, void*, void*)
    F(const char*, property_get_name, void*)
    F(void*, property_get_get_method, void*)
    F(void*, property_get_set_method, void*)
    F(char*, type_get_name, void*)
    F(int, type_get_type, void*)
    F(void*, type_get_object, void*)
    F(bool, type_is_byref, void*)
    F(const char*, method_get_name, void*)
    F(uint32_t, method_get_param_count, void*)
    F(void*, method_get_param, void*, uint32_t)
    F(const char*, method_get_param_name, void*, uint32_t)
    F(void*, method_get_return_type, void*)
    F(uint32_t, method_get_flags, void*, uint32_t*)
    F(bool, method_is_generic, void*)
    F(void*, runtime_invoke, void*, void*, void**, void**)
    F(void*, object_get_class, void*)
    F(void*, object_unbox, void*)
    F(void*, string_new, const char*)
    F(uint32_t, array_length, void*)
    F(void, gc_wbarrier_set_field, void*, void**, void*)
    F(void, format_exception, void*, char*, int)
    F(void, free, void*)
#undef F
};

// A field, property or method of a class, found by name.
struct Field
{
    void* f = nullptr;
    void* type = nullptr;
    std::string name, type_name;
    int tenum = 0, flags = 0;
    size_t offset = 0;
    bool is_static = false;
};

struct Prop
{
    void* p = nullptr;
    std::string name;
    void* get = nullptr;
    void* set = nullptr;
    void* type = nullptr;
    bool is_static = false;
};

// Argument storage for one call: value types point into a buffer, reference types are the object itself.
struct Args
{
    std::vector<std::vector<uint8_t>> bufs;
    std::vector<void*> ptrs;
};

class Il2cppEngine : public Engine
{
public:
    explicit Il2cppEngine(HMODULE mod) : m_mod(mod)
    {
#define L(name) m_api.name = reinterpret_cast<decltype(m_api.name)>(GetProcAddress(mod, "il2cpp_" #name));
        L(domain_get) L(thread_attach) L(thread_current) L(thread_detach) L(domain_get_assemblies) L(assembly_get_image) L(image_get_name)
        L(image_get_class_count) L(image_get_class) L(class_get_name) L(class_get_namespace) L(class_get_parent)
        L(class_get_fields) L(class_get_methods) L(class_get_properties) L(class_from_name) L(class_get_type) L(class_from_type)
        L(class_is_enum) L(class_enum_basetype) L(class_is_valuetype) L(class_value_size) L(class_get_flags) L(class_is_interface) L(class_has_attribute)
        L(class_get_declaring_type) L(class_instance_size) L(class_get_interfaces) L(class_get_events) L(class_get_nested_types) L(class_get_element_class) L(class_array_element_size) L(class_is_assignable_from)
        L(field_get_name) L(field_get_offset) L(field_get_type) L(field_get_flags) L(field_static_get_value)
        L(field_static_set_value) L(property_get_name) L(property_get_get_method) L(property_get_set_method)
        L(type_get_name) L(type_get_type) L(type_get_object) L(type_is_byref)
        L(method_get_name) L(method_get_param_count) L(method_get_param) L(method_get_param_name) L(method_get_return_type)
        L(method_get_flags) L(method_is_generic) L(runtime_invoke) L(object_get_class) L(object_unbox) L(string_new)
        L(array_length) L(gc_wbarrier_set_field) L(format_exception) L(free)
#undef L
        m_ok = m_api.domain_get && m_api.thread_attach && m_api.domain_get_assemblies && m_api.assembly_get_image &&
               m_api.image_get_name && m_api.image_get_class_count && m_api.image_get_class && m_api.class_get_name &&
               m_api.class_get_namespace && m_api.class_get_parent && m_api.class_get_fields && m_api.class_get_methods &&
               m_api.field_get_name && m_api.field_get_offset && m_api.field_get_type && m_api.field_get_flags &&
               m_api.type_get_type && m_api.method_get_name && m_api.method_get_param_count && m_api.method_get_flags &&
               m_api.method_get_return_type && m_api.runtime_invoke && m_api.object_get_class && m_api.object_unbox;
        if (!m_ok) log::warn("Unity", "GameAssembly.dll is missing il2cpp exports (the game may hide or rename them), so the explorer stays off");
        if (!m_ok) return;
        // A loaded module can precede the first Unity frame. Never probe a domain on the loader worker.
        const auto deadline = GetTickCount64() + 15000;
        while (!detail::shutting_down() && GetTickCount64() < deadline) {
            bool fault = false;
            bool ran = main_thread::run([&] {
                fault = !guarded([&] { m_domain = m_api.domain_get(); }).ok;
            }, 250);
            if (fault || (ran && m_domain)) break;
            Sleep(100);
        }
        if (!m_domain) log::warn("Unity", "No responsive Unity domain. IL2CPP features are disabled for this session.");
    }

    std::string id() const override { return "unity"; }
    std::string label() const override { return "Unity (IL2CPP)"; }
    bool ready() const override { return m_ok && m_domain != nullptr; }
    json info() const override { return { { "runtime", "il2cpp" }, { "assemblies", (int)m_images.size() } }; }

    // The game's cursor lock, let go while a menu is open and then given back.
    json menu(const json& a) override
    {
        if (a.value("op", "") != "cursor") return nullptr;
        const bool free = a.value("free", false);
        Operation lock(*this);
        if (!attach()) return nullptr;
        load_images();
        return on_main([&]() -> json {
            void* k = unity_class("Cursor");
            for (auto& c : m_cursor) {
                if (!free && !c.held) continue;
                void* get = k ? find_method(k, c.get, 0) : nullptr;
                void* set = k ? find_method(k, c.set, 1) : nullptr;
                if (!get || !set) continue;  // stripped from this game
                void* boxed = invoke(get, nullptr, nullptr);
                void* at = boxed ? m_api.object_unbox(boxed) : nullptr;
                if (!at) continue;
                const int32_t now = c.boolean ? *static_cast<uint8_t*>(at) : *static_cast<int32_t*>(at);
                auto write = [&](int32_t value) {
                    uint8_t flag = value != 0;
                    void* args[] = { c.boolean ? static_cast<void*>(&flag) : static_cast<void*>(&value) };
                    invoke(set, nullptr, args);
                };
                if (free) {
                    // Anything else than what Seer set is the game's newest wish.
                    if (!c.held || now != c.free) c.wanted = now;
                    write(c.free);
                } else if (now == c.free) {
                    write(c.wanted);
                }
                c.held = free;
            }
            return json{ { "ok", true } };
        }, 200);
    }

    // What the game says about itself: Application.version and friends.
    json info() override
    {
        Operation lock(*this);
        if (!attach()) return nullptr;
        load_images();
        try {
            return on_main([&]() -> json {
                json out = json::object();
                if (void* app = unity_class("Application")) {
                    auto text = [&](const char* getter) -> std::string {
                        void* m = find_method(app, getter, 0);
                        if (!m) return "";
                        json s = managed_string((uintptr_t)invoke(m, nullptr, nullptr));
                        return s.is_string() ? s.get<std::string>() : "";
                    };
                    if (auto v = text("get_version"); !v.empty()) out["version"] = v, out["versionFrom"] = "Application.version";
                    if (auto v = text("get_productName"); !v.empty()) out["product"] = v;
                    if (auto v = text("get_companyName"); !v.empty()) out["company"] = v;
                }
                if (void* si = unity_class("SystemInfo"))
                    if (void* m = find_method(si, "get_graphicsDeviceType", 0)) {
                        void* r = invoke(m, nullptr, nullptr);
                        int t = r ? val_at<int32_t>((uintptr_t)m_api.object_unbox(r), -1) : -1;
                        static const std::map<int, std::string> api = { { 2, "dx11" }, { 18, "dx12" }, { 21, "vulkan" }, { 17, "opengl" }, { 1, "dx9" } };
                        if (auto it = api.find(t); it != api.end()) out["graphics"] = it->second;
                    }
                return out.empty() ? json() : out;
            }, 3000);
        } catch (const std::exception&) {
            return nullptr;
        }
    }

    // ---- bindings -----------------------------------------------------------

    void resolve_bindings() override
    {
        Operation lock(*this);
        if (!attach()) return;
        load_images();
        json sec = targets::section("unity");
        for (auto& [name, b] : sec.items())
            if (b.is_object()) bind(name, b);
    }

    json layout_dump() override
    {
        Operation lock(*this);
        if (!attach()) return json::object();
        json out = json::object();
        json sec = targets::section("unity");
        for (auto& [name, b] : sec.items()) {
            if (!b.is_object()) continue;
            std::string key = b.value("ns", "") + "." + b.value("class", "");
            if (out.contains(key)) continue;
            if (void* k = find_class(b)) {
                json fs = json::array();
                for (auto& f : fields_of(k)) fs.push_back({ { "name", f.name }, { "type", f.type_name }, { "offset", util::hex(f.offset) }, { "static", f.is_static } });
                out[key] = fs;
            }
        }
        return out;
    }

    // ---- explorer -----------------------------------------------------------
    // Ids: scene:roots, asm:<i>, ns:<i>|<namespace>, cls:0x.., obj:0x..

    json tree(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string parent = a.value("parent", "");
        json nodes = json::array();
        if (parent.empty()) {
            int roots = -1;
            try { roots = on_main([&] { return json((int)scene_roots().size()); }, 3000).get<int>(); } catch (const std::exception&) {}
            nodes.push_back(node("scene:roots", "Objects in the scene", "Scene", std::max(roots, 0),
                                 roots < 0 ? "the game did not answer, try again in a moment" : ""));
            for (size_t i : image_order())
                nodes.push_back(node("asm:" + std::to_string(i), safe(m_api.image_get_name(m_images[i])), "assembly", (int)m_api.image_get_class_count(m_images[i])));
        } else if (parent == "scene:roots") {
            nodes = on_main([&] {
                json list = json::array();
                for (void* go : scene_roots()) list.push_back(go_node(go));
                return list;
            });
        } else if (parent.rfind("asm:", 0) == 0) {
            size_t i = std::stoul(parent.substr(4));
            if (i >= m_images.size()) throw std::runtime_error("no such assembly");
            std::map<std::string, int> ns;
            for (void* k : classes_of(m_images[i])) ns[safe(m_api.class_get_namespace(k))]++;
            for (auto& [n, c] : ns) nodes.push_back(node("ns:" + std::to_string(i) + "|" + n, n.empty() ? "(global)" : n, "namespace", c));
        } else if (parent.rfind("ns:", 0) == 0) {
            auto bar = parent.find('|');
            size_t i = std::stoul(parent.substr(3, bar - 3));
            std::string want = parent.substr(bar + 1);
            if (i >= m_images.size()) throw std::runtime_error("no such assembly");
            for (void* k : classes_of(m_images[i]))
                if (safe(m_api.class_get_namespace(k)) == want) nodes.push_back(node(cls_id(k), class_label(k), "class", 0));
        } else if (uintptr_t o = obj_from_id(parent)) {
            nodes = on_main([&] {
                json list = json::array();
                void* k = class_of(o);
                if (!k || !is_a(k, unity_class("GameObject"))) return list;
                void* tr = call_obj(unity_class("GameObject"), "get_transform", (void*)o);
                for (void* c : children_of(tr))
                    if (void* go = call_obj(unity_class("Component"), "get_gameObject", c)) list.push_back(go_node(go));
                return list;
            });
        }
        return { { "nodes", nodes } };
    }

    json inspect(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string id = a.value("id", "");
        if (id == "scene:roots")
            return on_main([&] {
                json rows = json::array();
                for (void* go : scene_roots()) rows.push_back(link_row(obj_name(go), "GameObject", (uintptr_t)go));
                return json{ { "title", "Objects in the scene" }, { "type", "Scene" }, { "address", id },
                             { "hint", "Root objects of every loaded scene, including ones kept between scenes. Pick one to see its components." },
                             { "sections", json::array({ section("Objects in the scene", rows) }) } };
            });
        if (id.rfind("asm:", 0) == 0 || id.rfind("ns:", 0) == 0) {
            json rows = json::array();
            json kids = tree({ { "parent", id } })["nodes"];
            for (auto& n : kids) {
                json r = member(n.value("name", ""), n.value("kind", ""), n.value("name", ""));
                r["kind"] = "link";
                r["link"] = n.value("id", "");
                rows.push_back(r);
            }
            std::string title = id.substr(id.find('|') == std::string::npos ? 4 : id.find('|') + 1);
            if (id.rfind("asm:", 0) == 0) {
                size_t i = std::stoul(id.substr(4));
                if (i >= m_images.size()) throw std::runtime_error("no such assembly");
                title = safe(m_api.image_get_name(m_images[i]));
            }
            return { { "title", title },
                     { "type", id.rfind("asm:", 0) == 0 ? "Assembly" : "Namespace" }, { "address", id },
                     { "sections", json::array({ section(id.rfind("asm:", 0) == 0 ? "Namespaces" : "Classes", rows) }) } };
        }
        if (void* k = cls_from_id(id)) return on_main([&] { return class_page(k); });
        if (uintptr_t o = obj_from_id(id)) return on_main([&] { return object_page(o); });
        throw std::runtime_error("pick a class or object");
    }

    json set(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string id = a.value("id", ""), name = a.value("member", "");
        json v = a.value("value", json());
        return on_main([&]() -> json {
            void* k = cls_from_id(id);
            uintptr_t o = obj_from_id(id);
            if (o) k = class_of(o);
            if (!k) throw std::runtime_error("pick a class or object");
            if (o && is_a(k, unity_class("GameObject"))) {
                void* goc = unity_class("GameObject");
                if (name == "active") {
                    invoke_args(need_method(goc, "SetActive", 1), (void*)o, json::array({ json(truthy(v)) }));
                    return { { "value", go_bool(o, "get_activeSelf") } };
                }
                if (name == "name") return set_member(unity_class("Object"), o, "name", v);
                if (name == "layer") return set_member(goc, o, "layer", v);
                if (name == "position" || name == "localPosition" || name == "localEulerAngles" || name == "localScale") {
                    void* tr = call_obj(goc, "get_transform", (void*)o);
                    if (!tr) throw std::runtime_error("this object has no transform");
                    return set_member(class_of((uintptr_t)tr), (uintptr_t)tr, name, v);
                }
            }
            return set_member(k, o, name, v);
        });
    }

    json invoke(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string id = a.value("id", ""), name = a.value("member", "");
        json args = a.value("args", json::array());
        if (!args.is_array()) args = json::array();
        return on_main([&]() -> json {
            void* k = cls_from_id(id);
            uintptr_t o = obj_from_id(id);
            if (o) k = class_of(o);
            if (!k) throw std::runtime_error("pick a class or object");
            if (name == "__instances") {
                json list = json::array();
                for (uintptr_t x : instances(k, 200)) list.push_back({ { "id", obj_id(x) }, { "name", obj_title(x) } });
                return { { "result", list } };
            }
            void* m = find_method(k, name, (int)args.size(), a.value("signature", json()));
            if (!m) throw std::runtime_error("no method " + name + " with " + std::to_string(args.size()) + " parameters");
            if (!is_static(m) && !o) throw std::runtime_error("open a live object first, " + name + " needs one");
            void* r = invoke_args(m, is_static(m) ? nullptr : (void*)o, args);
            json out = { { "result", returned(m, r) } };
            if (r && !value_type(m_api.method_get_return_type(m))) out["link"] = obj_id((uintptr_t)r);
            return out;
        }, 8000);
    }

    json classes(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string f = util::lower(a.value("filter", ""));
        const size_t limit = a.value("limit", size_t(500));
        json out = json::array();
        for (size_t i : image_order()) {
            void* img = m_images[i];
            for (void* k : classes_of(img)) {
                std::string n = class_label(k);
                if (!f.empty() && util::lower(n).find(f) == std::string::npos) continue;
                out.push_back({ { "id", cls_id(k) }, { "name", n }, { "ns", safe(m_api.class_get_namespace(k)) }, { "assembly", safe(m_api.image_get_name(img)) } });
                if (out.size() >= limit) return { { "classes", out } };
            }
        }
        return { { "classes", out } };
    }

    json class_info(const json& a) override
    {
        Operation lock(*this);
        need();
        void* k = cls_from_id(a.value("id", ""));
        if (!k) throw std::runtime_error("pick a class");
        json fields = json::array(), methods = json::array(), base = json::array();
        for (auto& f : fields_of(k)) {
            if (f.name.find('<') != std::string::npos) continue;
            fields.push_back({ { "name", f.name }, { "type", f.type_name }, { "offset", util::hex(f.offset) }, { "static", f.is_static },
                               { "const", (f.flags & FIELD_LITERAL) != 0 }, { "readonly", (f.flags & FIELD_INITONLY) != 0 }, { "writable", writable(f) } });
        }
        for (auto& p : props_of(k, false))
            fields.push_back({ { "name", p.name }, { "type", friendly(p.type) }, { "property", true }, { "static", p.is_static },
                               { "const", false }, { "readonly", !p.set }, { "writable", p.set && editable(p.type) } });
        for (void* m : methods_of(k)) methods.push_back(method_row(m));
        for (void* p = m_api.class_get_parent(k); p; p = m_api.class_get_parent(p)) base.push_back(full_name(p));
        return { { "name", full_name(k) }, { "base", base }, { "fields", fields }, { "methods", methods } };
    }

    // ---- self-finding -------------------------------------------------------

    json search(const json& a) override
    {
        json r = { { "results", json::array() } };
        if (a.value("only", "") != "objects") {
            Attached once(*this);
            r = self::search_generic(*this, a);
        }
        std::string q = util::lower(util::trim(a.value("query", "")));
        Operation lock(*this);
        if (!attach()) return r;
        try {
            json objs = on_main([&] {
                json found = json::array();
                std::vector<std::pair<void*, std::string>> stack;
                for (void* go : scene_roots()) stack.push_back({ go, "" });
                int visited = 0;
                while (!stack.empty() && visited < 8000 && found.size() < 100) {
                    auto [go, path] = stack.back();
                    stack.pop_back();
                    visited++;
                    std::string name = obj_name(go);
                    std::string full = path + "/" + name;
                    if (util::lower(name).find(q) != std::string::npos)
                        found.push_back({ { "group", "object" }, { "id", obj_id((uintptr_t)go) }, { "title", name }, { "subtitle", full }, { "kind", "GameObject" } });
                    void* tr = call_obj(unity_class("GameObject"), "get_transform", go);
                    for (void* c : children_of(tr))
                        if (void* cg = call_obj(unity_class("Component"), "get_gameObject", c)) stack.push_back({ cg, full });
                }
                return found;
            }, 5000);
            for (auto& o : objs) r["results"].push_back(o);
            r["note"] = "Searched class names, members of player and game classes, and the names of objects in the scene.";
        } catch (const std::exception&) {
        }
        return r;
    }

    // Name based like the generic version, then given refs and live values so the rows can be used right away.
    json discover(const json& a) override
    {
        // More than are shown, so that members of live objects can move up before the list is cut.
        json r;
        {
            Attached once(*this);
            r = self::discover_generic(*this, a, 40);
        }
        Operation lock(*this);
        if (!attach() || !r.contains("categories")) return r;
        std::unordered_map<std::string, std::string> live;  // class id to its live object's name, or empty
        std::vector<std::string> todo;  // the best of every category first
        for (size_t i = 0; i < 40; i++)
            for (auto& cat : r["categories"])
                if (i < cat["items"].size())
                    if (std::string cid = cat["items"][i].value("classId", ""); live.emplace(cid, "").second) todo.push_back(cid);
        try {
            // Short turns on the game's thread, so the game keeps running in between.
            const auto deadline = GetTickCount64() + 4000;
            for (size_t next = 0; next < todo.size() && GetTickCount64() < deadline;)
                on_main([&] {
                    const auto stop = GetTickCount64() + 15;
                    do {
                        const auto& cid = todo[next++];
                        void* k = cls_from_id(cid);
                        if (uintptr_t o = k ? find_instance(k, true) : 0) live[cid] = obj_title(o);
                    } while (next < todo.size() && GetTickCount64() < stop);
                    return json();
                }, 6000);
        } catch (const std::exception&) {
        }
        for (auto& cat : r["categories"]) {
            json keep = json::array();
            std::set<std::string> listed;  // overloads share a row
            for (auto& it : cat["items"]) {
                void* k = cls_from_id(it.value("classId", ""));
                if (!k) continue;
                std::string mname = it.value("member", "");
                if (mname.starts_with(".") || mname.find('<') != std::string::npos) continue;
                if (!listed.insert(it.value("classId", "") + " " + mname).second) continue;
                json ref = { { "ns", safe(m_api.class_get_namespace(k)) }, { "class", class_label(k) } };
                bool st = false;
                std::string why;
                if (it.value("action", false)) {
                    if (self::callback_name(mname)) continue;
                    // Of several overloads, one Seer can supply wins.
                    void* m = nullptr;
                    Params params;
                    for (void* x : methods_of(k)) {
                        if (safe(m_api.method_get_name(x)) != mname) continue;
                        Params p = params_of(x);
                        if (!m || p.missing.empty()) m = x, params = std::move(p);
                        if (params.missing.empty()) break;
                    }
                    if (!m) continue;
                    const uint32_t pc = m_api.method_get_param_count(m);
                    ref["method"] = mname;
                    ref["params"] = pc;
                    json signature = json::array();
                    for (uint32_t i = 0; i < pc && m_api.method_get_param; i++) signature.push_back(friendly(m_api.method_get_param(m, i)));
                    ref["signature"] = signature;
                    it["argType"] = pc == 1 && params.list.size() == 1 && params.list[0]["kind"] == "bool" ? "bool" : "";
                    it["params"] = std::move(params.list);
                    if (!params.missing.empty()) why = self::reason::needs(params.missing);
                    if (pc) it["score"] = it.value("score", 0) - 5;
                    st = is_static(m);
                } else {
                    if (auto f = field_named(k, mname)) {
                        if (f->flags & FIELD_LITERAL) continue;  // a constant
                        ref["field"] = mname;
                        st = f->is_static;
                        if (!writable(*f)) why = self::reason::read_only;
                    } else if (auto p = prop_named(k, mname); p && p->get) {
                        ref["property"] = mname;
                        st = p->is_static;
                        if (!p->set || !editable(p->type)) why = self::reason::read_only;
                    } else {
                        continue;
                    }
                    ref["type"] = it.value("type", "");
                }
                const std::string& object = live[it.value("classId", "")];
                const bool is_live = st || !object.empty();
                if (why.empty() && !is_live) why = self::reason::no_object;
                ref["instance"] = st ? "static" : "first";
                it["ref"] = ref;
                it["live"] = is_live;
                it["usable"] = why.empty();
                it["reason"] = why;
                it["target"] = st ? "static" : object;
                if (is_live) it["score"] = it.value("score", 0) + 20;
                keep.push_back(it);
            }
            // Not cut here: discover_split keeps the best usable rows.
            std::stable_sort(keep.begin(), keep.end(), [](const json& x, const json& y) { return x.value("score", 0) > y.value("score", 0); });
            cat["items"] = keep;
        }
        try {
            auto nested = on_main([&] { return nested_values(); }, 2000);
            if (nested.is_array() && !nested.empty()) {
                json category = {{"id","nested"},{"label","Nested gameplay values"},
                    {"hint","Live fields reached through game state and collections."},{"items",nested}};
                r["categories"].insert(r["categories"].begin(), category);
            }
        } catch (const std::exception&) {
            // Keep class suggestions available if the current scene is unloading.
        }
        r["note"] = "Found by name in the game's classes. Values are read from the live game.";
        r["partial"] = true;
        return r;
    }

    // The live object a class member belongs to, so the Explorer can open it.
    json locate(const json& a) override
    {
        Operation lock(*this);
        need();
        load_images();
        std::string id = a.value("id", ""), mname = a.value("member", "");
        void* k = cls_from_id(id);
        if (!k) return nullptr;
        bool st = true;
        if (auto f = field_named(k, mname)) st = f->is_static;
        else if (auto p = prop_named(k, mname)) st = p->is_static;
        else
            for (void* m : methods_of(k))
                if (safe(m_api.method_get_name(m)) == mname) { st = is_static(m); break; }
        std::string cn = class_label(k);
        if (st) return { { "id", id }, { "name", cn }, { "live", true } };
        uintptr_t o = 0;
        try { o = on_main([&] { return json((uint64_t)find_instance(k, true)); }, 5000).get<uint64_t>(); } catch (const std::exception&) {}
        if (o) return { { "id", obj_id(o) }, { "name", on_main([&] { return json(obj_title(o)); }) }, { "live", true } };
        return { { "id", id }, { "name", cn }, { "live", false },
                 { "note", "There is no live " + cn + " right now, so this shows the class. Load into the game world and search again." } };
    }

    // ---- dumper ---------------------------------------------------------------
    // Every type for the dump writers. Runs on the dump's own thread and takes the lock one
    // class at a time, so features on the game's thread never wait for the whole dump.
    std::string dump_folder() const override { return "il2cpp"; }

    bool types(const types::Sink& sink) override
    {
        std::vector<void*> images;
        std::vector<size_t> order;
        {
            Operation lock(*this);
            if (!m_ok || !attach()) return false;
            load_images();
            images = m_images;
            order = image_order();
        }
        Attached attached(*this);
        const scan::Module ga = game_assembly();
        // Signatures name other types, so every C name is chosen before the first type goes out.
        CNames names;
        std::unordered_set<std::string> taken = { "Il2CppObject", "Il2CppString", "Il2CppArray" };
        for (size_t i : order)
            for (void* k : classes_of(images[i]))
                guarded([&] {
                    const std::string base = self::c_name(full_name(k));
                    std::string name = base;
                    for (int n = 1; !taken.insert(name).second; n++) name = base + "_" + std::to_string(n);
                    names.emplace(k, name);
                });
        for (size_t i : order) {
            const std::string assembly = safe(m_api.image_get_name(images[i]));
            for (void* k : classes_of(images[i])) {
                types::Type t;
                t.module = assembly;
                t.native = "GameAssembly.dll";
                {
                    Operation lock(*this);
                    if (detail::shutting_down() || detail::unity_closing()) throw std::runtime_error("the game is closing");
                    if (!guarded([&] { describe(k, names, ga, t); }).ok) t.notes.push_back("Part of this type could not be read.");
                }
                if (t.name.empty()) t.name = "Unknown_" + util::hex((uintptr_t)k).substr(2);
                sink(t);
            }
        }
        return true;
    }

    // What script.json needs beside the types: the addresses where the game keeps string
    // literals, classes and methods. Only the ones it has already loaded can be seen.
    json dump_facts() override
    {
        std::vector<void*> images;
        {
            Operation lock(*this);
            if (!m_ok || !attach()) return json::object();
            load_images();
            images = m_images;
        }
        Attached attached(*this);
        const scan::Module ga = game_assembly();
        auto img = ga.base ? Image::open(ga) : nullptr;
        if (!img) return json::object();
        std::unordered_map<uintptr_t, std::string> classes;
        std::unordered_map<uintptr_t, std::pair<std::string, uintptr_t>> methods;  // MethodInfo -> name, code
        void* string_class = nullptr;
        for (void* image : images)
            for (void* k : classes_of(image))
                guarded([&] {
                    const std::string full = full_name(k);
                    if (full == "System.String") string_class = k;
                    classes.emplace((uintptr_t)k, full);
                    for (void* m : methods_of(k)) methods.emplace((uintptr_t)m, std::pair{ full + "." + safe(m_api.method_get_name(m)) + "()", ptr_at((uintptr_t)m) });
                });
        json strings = json::array(), metadata = json::array(), metadata_methods = json::array();
        constexpr size_t kMost = 200000;
        std::vector<uintptr_t> page(0x1000 / P);
        for (auto& r : img->data())
            for (uintptr_t a = (r.begin + P - 1) & ~(P - 1), first = 0, end = 0; a + P <= r.end; a += P) {
                if (a >= end) {  // a page at a time, so a big game does not cost millions of reads
                    if (detail::shutting_down()) return json::object();
                    first = a;
                    end = (std::min)((a | 0xFFF) + 1, r.end);
                    if (!mem::read(first, page.data(), end - first)) std::fill(page.begin(), page.end(), 0);
                }
                const uintptr_t v = page[(a - first) / P];
                if (v < 0x10000 || v % P) continue;
                if (auto c = classes.find(v); c != classes.end()) {
                    if (metadata.size() < kMost) metadata.push_back({ { "Address", img->rva(a) }, { "Name", c->second + "_TypeInfo" }, { "Signature", "Il2CppClass*" } });
                } else if (auto m = methods.find(v); m != methods.end()) {
                    const uintptr_t code = m->second.second;
                    if (metadata_methods.size() < kMost)
                        metadata_methods.push_back({ { "Address", img->rva(a) }, { "Name", "Method$" + m->second.first }, { "MethodAddress", img->contains(code) ? img->rva(code) : 0 } });
                } else if (uintptr_t klass = 0; string_class && !img->contains(v) && strings.size() < kMost && mem::read(v, &klass, P) && klass == (uintptr_t)string_class) {
                    int32_t length = -1;
                    if (!mem::read(v + 2 * P, &length, sizeof length) || length < 0 || length > 0x10000) continue;
                    std::wstring text(length, L'\0');
                    if (length && !mem::read(v + 2 * P + 4, text.data(), length * sizeof(wchar_t))) continue;
                    strings.push_back({ { "Address", img->rva(a) }, { "Value", util::narrow(text) } });
                }
            }
        return { { "ScriptString", strings }, { "ScriptMetadata", metadata }, { "ScriptMetadataMethod", metadata_methods } };
    }

    json dump(const std::filesystem::path&) override
    {
        Operation lock(*this);
        if (!m_ok || !attach()) return { { "files", json::array() }, { "notes", { "IL2CPP is not ready, so only the metadata file and native dump ran" } } };
        return { { "files", json::array() },
                 { "notes", { "script.json names the strings, classes and methods the game had loaded when you dumped. Play a little first to get more of them." } } };
    }

    using CNames = std::unordered_map<void*, std::string>;

    static scan::Module game_assembly()
    {
        for (auto& m : scan::modules())
            if (util::iequals(m.name, "GameAssembly.dll")) return m;
        return {};
    }

    // The C type of a value of type t, matching il2cpp.h. "" when it cannot be known.
    std::string c_type(void* t, const CNames& names)
    {
        if (!t) return "";
        const int te = m_api.type_get_type(t);
        if (m_api.type_is_byref && m_api.type_is_byref(t)) {
            const std::string inner = c_value_type(t, te, names);
            return inner.empty() ? "" : inner + "*";
        }
        return c_value_type(t, te, names);
    }

    std::string c_value_type(void* t, int te, const CNames& names)
    {
        static const std::map<int, const char*> plain = {
            { T_VOID, "void" }, { 0x02, "bool" }, { 0x03, "uint16_t" }, { 0x04, "int8_t" }, { 0x05, "uint8_t" }, { 0x06, "int16_t" },
            { 0x07, "uint16_t" }, { 0x08, "int32_t" }, { 0x09, "uint32_t" }, { 0x0A, "int64_t" }, { 0x0B, "uint64_t" }, { 0x0C, "float" },
            { 0x0D, "double" }, { 0x18, "void*" }, { 0x19, "void*" }, { T_PTR, "void*" }, { T_STRING, "Il2CppString_o*" },
            { T_ARRAY, "Il2CppArray_o*" }, { T_SZARRAY, "Il2CppArray_o*" },
        };
        if (auto it = plain.find(te); it != plain.end()) return it->second;
        void* k = class_from(t);
        auto known = names.find(k);
        if (te == T_VALUETYPE || (te == T_GENERICINST && value_type(t))) {
            if (known != names.end() && (is_enum(k) || class_label(k).find('`') == std::string::npos)) return known->second + "_o";
            const size_t size = value_size(t);
            return size ? "Il2CppValue_" + std::to_string(size) : "";
        }
        if (te == 0x16) return "";  // TypedReference
        return (known != names.end() ? known->second : "Il2CppObject") + "_o*";
    }

    // "float&" is written "ref float".
    std::string cs_type(void* t)
    {
        std::string s = friendly(t, true);
        if (t && m_api.type_is_byref && m_api.type_is_byref(t)) {
            if (s.ends_with('&')) s.pop_back();
            return "ref " + s;
        }
        return s;
    }

    static std::string trimmed_access(int a, bool type_level)
    {
        std::string s = access(a, type_level);
        if (!s.empty()) s.pop_back();
        return s;
    }

    // Fills t as it goes, so what was read before a bad pointer is kept.
    void describe(void* k, const CNames& names, const scan::Module& ga, types::Type& t)
    {
        const int cf = m_api.class_get_flags ? m_api.class_get_flags(k) : 0;
        const bool enumeration = is_enum(k);
        const bool vt = !enumeration && m_api.class_is_valuetype && m_api.class_is_valuetype(k);
        const bool iface = (m_api.class_is_interface && m_api.class_is_interface(k)) || (cf & CLASS_INTERFACE);
        t.ns = safe(m_api.class_get_namespace(k));
        t.name = class_label(k);
        void* parent = m_api.class_get_parent(k);
        const std::string base = parent ? full_name(parent) : "";
        t.kind = enumeration ? "enum" : vt ? "struct" : iface ? "interface" : base == "System.MulticastDelegate" ? "delegate" : "class";
        const bool plain_class = !enumeration && !vt && !iface;
        if (plain_class && base != "System.Object") t.base = base;
        t.extra = { { "access", trimmed_access(cf & 7, true) } };
        if (plain_class) {
            const bool abstract = cf & CLASS_ABSTRACT, sealed = cf & CLASS_SEALED;
            if (abstract || sealed) t.extra["modifiers"] = abstract && sealed ? "static" : abstract ? "abstract" : "sealed";
        }
        if (auto it = names.find(k); it != names.end()) t.extra["c_name"] = it->second;
        if (plain_class)
            if (auto it = names.find(parent); it != names.end()) t.extra["c_base"] = it->second;
        const bool generic = t.name.find('`') != std::string::npos;

        if (enumeration) {
            const int te = enum_base(k);
            static const std::map<int, std::pair<const char*, const char*>> numbers = {
                { 0x04, { "sbyte", "int8_t" } }, { 0x05, { "byte", "uint8_t" } }, { 0x06, { "short", "int16_t" } }, { 0x07, { "ushort", "uint16_t" } },
                { 0x08, { "int", "int32_t" } }, { 0x09, { "uint", "uint32_t" } }, { 0x0A, { "long", "int64_t" } }, { 0x0B, { "ulong", "uint64_t" } },
            };
            if (auto it = numbers.find(te); it != numbers.end()) {
                t.underlying = it->second.first;
                t.extra["c_underlying"] = it->second.second;
            }
            t.size = kPrimSize(te);
        } else if (vt && m_api.class_value_size) {
            uint32_t align = 0;
            if (int32_t size = m_api.class_value_size(k, &align); size > 0 && !generic) t.size = size, t.align = align;
        } else if (plain_class && m_api.class_instance_size && !generic) {
            if (int32_t size = m_api.class_instance_size(k); size > 0) t.size = size;
        }
        if (generic) t.notes.push_back("A generic type: its offsets depend on what it is used with, so il2cpp.h leaves them out.");

        // Value type field offsets include the object header the runtime adds when boxing.
        const size_t header = vt || enumeration ? 2 * P : 0;
        for (auto& f : fields_of(k, false)) {
            const bool literal = f.flags & FIELD_LITERAL;
            if (enumeration) {
                if (!literal) continue;
                json v = enum_literal(f, k);
                if (v.is_null()) t.notes.push_back("The value of " + f.name + " could not be read.");
                else t.values.push_back({ f.name, v });
                continue;
            }
            types::Field x;
            x.name = f.name;
            x.type = friendly(f.type, true);
            x.access = trimmed_access(f.flags & 7, false);
            x.is_const = literal;
            x.is_static = f.is_static && !literal;
            x.size = value_size(f.type);
            if (f.flags & FIELD_INITONLY) x.extra["readonly"] = true;
            if (literal) {
                if (json v = enum_literal(f); !v.is_null()) x.value = v.dump();
            } else {
                // -1 marks a field that lives in thread storage.
                if (f.offset != static_cast<size_t>(-1) && f.offset != 0xFFFFFFFFu) x.offset = f.is_static ? f.offset : f.offset - std::min(f.offset, header);
                if (const std::string c = c_type(f.type, names); !c.empty()) x.extra["c_type"] = c;
            }
            t.fields.push_back(std::move(x));
        }

        for (auto& p : props_of(k, true)) {
            uint32_t pf = 0, iflags = 0;
            if (void* any = p.get ? p.get : p.set) pf = m_api.method_get_flags(any, &iflags);
            t.properties.push_back({ friendly(p.type, true), p.name, trimmed_access(pf & 7, false), p.get != nullptr, p.set != nullptr, p.is_static });
        }

        const std::string cname = names.count(k) ? names.at(k) : "";
        for (void* m : methods_of(k)) {
            types::Method x;
            x.name = safe(m_api.method_get_name(m));
            uint32_t iflags = 0;
            const uint32_t mf = m_api.method_get_flags(m, &iflags);
            x.access = trimmed_access(mf & 7, false);
            x.is_static = mf & METHOD_STATIC;
            x.is_abstract = mf & METHOD_ABSTRACT;
            x.is_virtual = !x.is_abstract && (mf & METHOD_VIRTUAL) && !(mf & METHOD_FINAL);
            x.constructor = x.name == ".ctor" || x.name == ".cctor";
            void* ret = m_api.method_get_return_type(m);
            x.ret = cs_type(ret);
            const uintptr_t code = ptr_at((uintptr_t)m);
            if (code >= ga.base && code - ga.base < ga.size) x.rva = code - ga.base;

            const std::string cret = c_type(ret, names);
            bool known = !cname.empty() && !cret.empty();
            std::string list;
            std::unordered_set<std::string> used = { "__this", "method" };
            if (!x.is_static) list = cname + "_o* __this, ";
            const uint32_t pc = m_api.method_get_param_count(m);
            for (uint32_t i = 0; i < pc && i < 256; i++) {
                void* type = m_api.method_get_param ? m_api.method_get_param(m, i) : nullptr;
                const std::string name = m_api.method_get_param_name ? safe(m_api.method_get_param_name(m, i)) : "";
                x.params.push_back({ type ? cs_type(type) : "?", name });
                const std::string c = c_type(type, names);
                if (c.empty()) known = false;
                std::string unique = self::c_name(name.empty() ? "arg" + std::to_string(i + 1) : name);
                while (!used.insert(unique).second) unique += "_" + std::to_string(i + 1);
                list += c + " " + unique + ", ";
            }
            if (known) x.signature = cret + " " + cname + "__" + self::c_name(x.name) + " (" + list + "const MethodInfo* method);";
            t.methods.push_back(std::move(x));
        }

        void* it = nullptr;
        for (int n = 0; m_api.class_get_interfaces && n < 512; n++) {
            void* i = m_api.class_get_interfaces(k, &it);
            if (!i) break;
            t.interfaces.push_back(full_name(i));
        }
        it = nullptr;
        for (int n = 0; m_api.class_get_events && n < 4096; n++) {
            auto e = (uintptr_t)m_api.class_get_events(k, &it);
            if (!e) break;
            // EventInfo has no name export. It starts {name, type, declaring class}; the last must match.
            if (ptr_at(e + 2 * P) != (uintptr_t)k || !ptr_at(e) || !ptr_at(e + P)) {
                t.notes.push_back("Events are laid out in a way Seer does not know, so they are left out.");
                break;
            }
            const std::string name = mem::read_cstr(ptr_at(e));
            t.events.push_back({ friendly((void*)ptr_at(e + P), true), name });
            // Its add method follows. Only one that the class lists is trusted.
            const auto methods = methods_of(k);
            if (void* add = (void*)ptr_at(e + 3 * P); std::find(methods.begin(), methods.end(), add) != methods.end() && is_static(add))
                t.extra["static_events"].push_back(name);
        }
        it = nullptr;
        for (int n = 0; m_api.class_get_nested_types && n < 4096; n++) {
            void* nested = m_api.class_get_nested_types(k, &it);
            if (!nested) break;
            t.extra["nested"].push_back(safe(m_api.class_get_name(nested)));
        }
    }

    // ---- user features ------------------------------------------------------
    // ref: {"engine":"unity","ns":"","class":"PlayerHealth","field":"current","instance":"static|first"}
    //  field may also be "property" or "method". {"binding":"Player.Health"} uses the mod_offsets.json entry.

    // Features do this many times a second, so it runs on the game's thread, which IL2CPP already knows.
    // Attaching a worker each time makes the game slow to close: IL2CPP then waits for every one of them.
    json read_ref(const json& r) override
    {
        Operation lock(*this);
        json out;
        auto fast_read = [&](const json& ref) {
            auto fast = fast_field(ref);
            if (fast) out = value_of(fast->first.type, fast->second + (fast->first.is_static ? 0 : fast->first.offset), fast->first.is_static ? &fast->first : nullptr);
            return fast.has_value();
        };
        try {
            if (main_thread::run([&] {
                    if (!attach()) return;
                    load_images();
                    json ref = expand(r);
                    if (!fast_read(ref)) out = read_ref_main(ref);
                }, 1000))
                return out;
            // The game is loading or paused. A plain field can still be read from here.
            if (!attach()) return nullptr;
            load_images();
            fast_read(expand(r));
            return out;
        } catch (const std::exception&) {
            return nullptr;
        }
    }

    json ref_owner(const json& r) override
    {
        Operation lock(*this);
        auto ref = expand(r);
        if (ref.value("instance", "") == "static") return "static";
        return on_main([&]() -> json {
            if (!attach()) return "";
            auto k = find_class(ref);
            if (!k) return "";
            if (ref.contains("field")) {
                auto f = field_named(k, ref.value("field", ""));
                if (f && f->is_static) return "static";
            } else if (ref.contains("property")) {
                auto p = prop_named(k, ref.value("property", ""));
                if (p && p->is_static) return "static";
            } else if (ref.contains("method")) {
                auto m = find_method(k, ref.value("method", ""), ref.value("params", -1), ref.value("signature", json()));
                if (m && is_static(m)) return "static";
            }
            auto o = instance_for(ref, k);
            return o ? obj_id(o) : std::string{};
        }, 1000);
    }

    json read_refs(const json& refs) override
    {
        Operation lock(*this);
        json out = json::array();
        try {
            return on_main([&] {
                need();
                load_images();
                json vals = json::array();
                for (auto& r : refs) {
                    try { vals.push_back(read_ref_main(expand(r))); } catch (const std::exception&) { vals.push_back(nullptr); }
                }
                return vals;
            }, 2000);
        } catch (const std::exception&) {
            for (size_t i = 0; i < refs.size(); i++) out.push_back(nullptr);
            return out;
        }
    }

    bool write_ref(const json& r, const json& v) override
    {
        Operation lock(*this);
        auto fast_write = [&](const json& ref) -> std::optional<bool> {
            if (auto fast = fast_field(ref)) return write_field(fast->first, fast->first.is_static ? 0 : fast->second, v);
            return {};
        };
        try {
            json done;
            const bool ran = main_thread::run([&] { done = [&] {
                if (!attach()) return json(false);
                load_images();
                json ref = expand(r);
                if (auto ok = fast_write(ref)) return json(*ok);
                void* k = find_class(ref);
                if (!k) return json(false);
                bool st = ref.value("instance", "") == "static";
                if (ref.contains("property")) {
                    auto p = prop_named(k, ref.value("property", ""));
                    if (!p || !p->set) return json(false);
                    uintptr_t o = p->is_static ? 0 : instance_for(ref, k);
                    if (!p->is_static && !o) return json(false);
                    invoke_args(p->set, (void*)o, json::array({ v }));
                    return json(true);
                }
                auto f = field_named(k, ref.value("field", ""));
                if (!f) return json(false);
                uintptr_t o = f->is_static || st ? 0 : instance_for(ref, k);
                if (!f->is_static && !o) return json(false);
                return json(write_field(*f, o, v));
            }(); }, 500);
            if (ran) return done.get<bool>();
            // The game is loading or paused. A plain field can still be written from here.
            if (!attach()) return false;
            load_images();
            return fast_write(expand(r)).value_or(false);
        } catch (const std::exception&) {
            return false;
        }
    }

    json call_ref(const json& r, const json& args) override
    {
        Operation lock(*this);
        json ref = expand(r);
        json list = args.is_array() ? args : json::array();
        return on_main([&]() -> json {
            if (!attach()) return nullptr;
            load_images();
            void* k = find_class(ref);
            if (!k) throw std::runtime_error("class " + ref.value("class", "") + " not found");
            void* m = method_for(ref, (int)list.size(), r.contains("binding"));
            if (!m) throw std::runtime_error(no_method(ref));
            // Saved without arguments but the method takes one bool: a toggle passes it.
            while (list.size() < m_api.method_get_param_count(m)) list.push_back(true);
            uintptr_t o = is_static(m) ? 0 : instance_for(ref, k);
            if (!is_static(m) && !o) throw std::runtime_error("there is no live " + ref.value("class", "") + " right now");
            return returned(m, invoke_args(m, (void*)o, list));
        }, 3000);
    }

    bool skip_method(const json& r, bool on) override
    {
        Operation lock(*this);
        if (!attach()) return false;
        json ref = expand(r);
        void* m = method_for(ref, -1, r.contains("binding"));
        if (!m) {
            if (on) throw std::runtime_error(no_method(ref));
            return false;
        }
        uintptr_t code = ptr_at((uintptr_t)m);  // MethodInfo::methodPointer
        if (!code) return false;
        auto& patch = m_skips[code];
        if (!on) return !patch.applied() || patch.restore();
        if (patch.applied() || patch.address()) return patch.apply();  // built before: reuse its stub
        check_own_code(ref.value("method", ""), m, code);
        std::vector<uint8_t> body;
        if (!guarded([&] { body = skipped_return(m_api.method_get_return_type(m)); }).ok || body.empty()) return false;
        // Without an unwind entry, the next method bounds how much may be overwritten.
        const uintptr_t next = body.size() > 1 && !unwind_size(code) ? next_method(code) : 0;
        auto bytes = skip_patch(code, body, method_room(code, next));
        if (bytes.empty()) {
            log::warn("Unity", "{} is too short to patch", ref.value("method", ""));
            return false;
        }
        patch = mem::Patch(code, bytes);
        return patch.apply();
    }

    // Code returning zero of type t. Empty when the type's size is unknown.
    std::vector<uint8_t> skipped_return(void* t)
    {
        if (!t) return {};
        if (m_api.type_is_byref && m_api.type_is_byref(t)) {
            // A null ref return would crash the caller, so hand out zeros. Kept for as long as the game runs.
            auto* zeros = new uint8_t[std::max<size_t>(16, value_size(t))]();
            return skip_code(SkipReturn::Address, reinterpret_cast<uintptr_t>(zeros));
        }
        const int te = m_api.type_get_type(t);
        if (te == T_VOID) return skip_code(SkipReturn::Nothing);
        if (te == 0x0C || te == 0x0D) return skip_code(SkipReturn::Floating);
        if (te == 0x0A || te == 0x0B) return skip_code(SkipReturn::Wide);
        if (!kPrim.count(te) && value_type(t)) {
            const size_t size = value_size(t);
            return size ? skip_code(SkipReturn::Struct, size) : std::vector<uint8_t>{};
        }
        return skip_code(SkipReturn::Integer);
    }

    // Every method with its code, sorted by code. Built on first use.
    const std::vector<std::pair<uintptr_t, void*>>& all_code()
    {
        advance_code(std::chrono::hours(1));
        return m_code;
    }

    // Lists every method's code, for about `budget` at a time. True when the whole game is listed.
    bool advance_code(std::chrono::milliseconds budget)
    {
        size_t assemblies = 0;
        m_api.domain_get_assemblies(m_domain, &assemblies);
        if (assemblies != m_assemblies) {
            m_assemblies = assemblies;
            m_images.clear(), m_classes.clear(), m_code.clear(), m_owner.clear();
            m_listed = 0, m_code_ready = false;
        }
        if (m_code_ready) return true;
        if (m_classes.empty()) {
            load_images();
            for (void* img : m_images)
                for (void* k : classes_of(img)) m_classes.push_back(k);
        }
        const auto end = std::chrono::steady_clock::now() + budget;
        while (m_listed < m_classes.size()) {
            if (std::chrono::steady_clock::now() >= end) return false;
            void* k = m_classes[m_listed++];
            guarded([&] {
                for (void* m : methods_of(k))
                    if (uintptr_t at = ptr_at((uintptr_t)m)) m_code.emplace_back(at, m), m_owner.emplace(m, k);
            });
        }
        std::sort(m_code.begin(), m_code.end());
        m_code.erase(std::unique(m_code.begin(), m_code.end()), m_code.end());
        return m_code_ready = true;
    }

    // ---- used by ------------------------------------------------------------

    // A lambda or coroutine body belongs to the method it was written in: Player.<Regen>d__4.MoveNext is Player.Regen.
    std::pair<void*, std::string> written_in(void* k, void* m)
    {
        std::string name = safe(m_api.method_get_name(m)), from = name;
        while (k && m_api.class_get_declaring_type && safe(m_api.class_get_name(k)).find('<') != std::string::npos) {
            void* outer = m_api.class_get_declaring_type(k);
            if (!outer) break;
            if (from.rfind('<', 0) != 0 || from.rfind("<>", 0) == 0) from = safe(m_api.class_get_name(k));
            k = outer;
        }
        if (const auto end = from.find('>'); from.rfind('<', 0) == 0 && end != std::string::npos && end > 1) name = from.substr(1, end - 1);
        return { k, name };
    }

    // The rows of one answer, each listed once.
    struct Uses {
        json rows = json::array();
        std::unordered_set<std::string> seen;
        size_t more = 0;
        bool shared = false;
    };

    // The methods whose code starts at an address. A few names are enough when many share it.
    // used: the address is something a method calls, so the call says what kind of use it is.
    void add_methods(Uses& out, uintptr_t at, const char* how, bool used)
    {
        auto it = std::lower_bound(m_code.begin(), m_code.end(), std::make_pair(at, (void*)nullptr));
        for (int names = 0; it != m_code.end() && it->first == at; ++it) {
            void* declared = m_owner[it->second];
            auto [k, name] = written_in(declared, it->second);
            if (used && (safe(m_api.class_get_name(declared)).find('<') != std::string::npos || name.find('<') != std::string::npos)) continue;
            std::string word = how ? how : "calls";
            uint32_t implementation = 0;
            const bool special = m_api.method_get_flags(it->second, &implementation) & 0x0800;  // accessors and constructors
            if (special && (name.rfind("get_", 0) == 0 || name.rfind("set_", 0) == 0)) {
                if (used) word = name[0] == 'g' ? "reads" : "writes";
                name = name.substr(4);  // the Explorer lists a property, not its accessors
            } else if (used && name == ".ctor") word = "creates";
            if (!out.seen.insert(word + cls_id(k) + "|" + name).second) continue;
            if (names >= 5 || out.rows.size() >= 300) {
                out.more++;
                continue;
            }
            if (names++) out.shared = true;
            out.rows.push_back({ { "how", word }, { "id", cls_id(k) }, { "member", name }, { "title", class_label(k) + "." + name }, { "type", full_name(k) } });
        }
    }

    json used_by(const json& a) override
    {
        Attached attached(*this);
        void* k = cls_from_id(a.value("id", ""));
        const std::string member = a.value("member", "");
        const bool from = a.value("dir", "") == "from";
        std::vector<std::pair<uintptr_t, const char*>> targets;  // code to look for, and what calling it means
        std::string note;
        {
            Operation lock(*this);
            need();
            if (!k) throw std::runtime_error("pick a class");
            if (!advance_code(std::chrono::milliseconds(100)))
                return { { "ready", false }, { "done", m_listed }, { "total", m_classes.size() } };

            bool found = false;
            auto add = [&](void* m, const char* how) {
                if (!m) return;
                found = true;
                if (const uintptr_t at = ptr_at((uintptr_t)m)) targets.emplace_back(at, how);
            };
            const auto property = member.empty() ? std::nullopt : prop_named(k, member);
            if (from) {
                for (void* c : m_classes) {
                    void* up = c;
                    while (up && up != k) up = m_api.class_get_declaring_type ? m_api.class_get_declaring_type(up) : nullptr;
                    if (!up) continue;
                    for (void* m : methods_of(c))
                        if (written_in(c, m) == std::make_pair(k, member)) add(m, nullptr);
                }
                if (property) add(property->get, nullptr), add(property->set, nullptr);
            } else if (member.empty()) {
                found = true;
                for (void* m : methods_of(k))
                    if (safe(m_api.method_get_name(m)) == ".ctor") add(m, "creates");
            } else if (property) {
                add(property->set, "writes");
                add(property->get, "reads");
            } else {
                for (void* c = k; c && !found; c = m_api.class_get_parent(c))
                    for (void* m : methods_of(c))
                        if (safe(m_api.method_get_name(m)) == member) add(m, "calls");
            }
            if (!found) {
                if (!field_named(k, member)) throw std::runtime_error("that class has no " + member);
                return { { "ready", true }, { "rows", json::array() }, { "more", 0 }, { "code", false },
                         { "note", "Compiled code does not keep the names of the values it touches, so Seer cannot tell which methods use this field." } };
            }
        }

        const auto img = Image::open(game_assembly());
        if (!img) throw std::runtime_error("GameAssembly.dll could not be read");
        // The code is read without the lock: it can take a moment in a big game.
        std::vector<std::pair<uintptr_t, const char*>> hits;
        for (auto& [at, how] : targets) {
            if (from)
                for (auto f : calls_from(*img, at)) hits.emplace_back(f, nullptr);
            else
                for (auto f : img->callers(at, 1000)) hits.emplace_back(f, how);
        }
        Operation lock(*this);
        need();
        Uses out;
        for (auto& [at, how] : hits) guarded([&] { add_methods(out, at, how, from); });
        note = from ? "Seer looked at the direct calls in this method's compiled code." : "Seer looked for direct calls in the game's compiled code.";
        note += " Calls through virtual methods or delegates cannot be seen, and code the compiler copied into a caller does not show as a call.";
        bool shared = out.shared;
        for (auto& [at, how] : targets) {
            auto it = std::lower_bound(m_code.begin(), m_code.end(), std::make_pair(at, (void*)nullptr));
            shared |= !from && it != m_code.end() && it + 1 != m_code.end() && (it + 1)->first == at;
        }
        if (shared) note += " Some methods share the same compiled code, so a row may stand for another method with the same code.";
        if (targets.empty()) note += " There is no compiled code of its own to look for here, which is usual for generic methods.";
        return { { "ready", true }, { "rows", out.rows }, { "more", out.more }, { "code", true }, { "note", note } };
    }

    std::string class_id(const json& type) override
    {
        Operation lock(*this);
        if (!m_ok || !attach()) return "";
        load_images();
        const std::string module = type.value("module", ""), ns = type.value("ns", ""), name = type.value("name", ""),
                          full = type.value("full", "");
        // A type from the saved list has its module and name, one from the Inspector only its full name.
        for (size_t i : image_order()) {
            if (!module.empty() && safe(m_api.image_get_name(m_images[i])) != module) continue;
            for (void* k : classes_of(m_images[i]))
                if (name.empty() ? full_name(k) == full : safe(m_api.class_get_namespace(k)) == ns && class_label(k) == name) return cls_id(k);
        }
        return "";
    }

    // The linker folds identical bodies and generic instances share theirs, so patching
    // the code of one method can patch others. Throws unless m is its only owner.
    void check_own_code(const std::string& name, void* m, uintptr_t code)
    {
        const auto& all = all_code();
        auto first = std::lower_bound(all.begin(), all.end(), std::make_pair(code, (void*)nullptr));
        size_t owners = 0;
        bool listed = false;
        for (auto it = first; it != all.end() && it->first == code; ++it) ++owners, listed |= it->second == m;
        if (owners > 1)
            throw std::runtime_error(std::format("{} shares its code with {} other method(s), so skipping it would skip those too", name, owners - (listed ? 1 : 0)));
        // Image lists hold definitions only, so an unlisted method comes from a generic instance.
        if (!listed) throw std::runtime_error(name + " belongs to a generic class, whose code other types share, so it can not be skipped");
    }

    // The closest method above code.
    uintptr_t next_method(uintptr_t code)
    {
        const auto& all = all_code();
        auto it = std::upper_bound(all.begin(), all.end(), code, [](uintptr_t at, const auto& entry) { return at < entry.first; });
        return it == all.end() ? 0 : it->first;
    }

private:
    HMODULE m_mod;
    Api m_api;
    bool m_ok = false;
    void* m_domain = nullptr;
    main_thread::Mutex m_mutex;  // held across on_main
    std::vector<void*> m_images;
    std::unordered_map<uintptr_t, mem::Patch> m_skips;
    std::vector<std::pair<uintptr_t, void*>> m_code;
    std::unordered_map<void*, void*> m_owner;  // method -> its class
    std::vector<void*> m_classes;
    size_t m_listed = 0, m_assemblies = 0;
    bool m_code_ready = false;
    // field is the static the object came from, or null for one from Unity's object list.
    struct Cached { uintptr_t obj; void* field; };
    std::unordered_map<void*, Cached> m_inst_cache;
    std::map<std::string, void*> m_unity;
    void* m_flags_attribute = nullptr;
    std::map<std::tuple<void*, std::string, int, std::string>, void*> m_method_cache;
    std::vector<void*> m_roots;
    std::chrono::steady_clock::time_point m_roots_at{};

    static std::string safe(const char* s) { return s ? s : ""; }

    // ---- threading ----------------------------------------------------------

    // Runs f on the game's main thread and returns what it returned. Runs it here when
    // already there. Fail closed if the window thread is unavailable.
    struct CursorSetting
    {
        const char *get, *set;
        int32_t free, wanted;
        bool boolean, held;
    } m_cursor[2] = { { "get_lockState", "set_lockState", 0, 0, false, false },  // CursorLockMode.None
                      { "get_visible", "set_visible", 1, 0, true, false } };

    template <class F> json on_main(F&& f, int timeout_ms = 4000)
    {
        if (main_thread::here()) return f();
        json out;
        if (!main_thread::run([&] { out = f(); }, timeout_ms))
            throw std::runtime_error("The game's main thread did not answer in time. It may be loading or paused, so try again in a moment.");
        return out;
    }

    // The recursive lock serializes calls and protects the attachment state.
    // Only the outer operation releases a worker that Seer attached itself.
    unsigned depth = 0;
    void* owned_thread = nullptr;
    struct Operation {
        Il2cppEngine& engine;
        std::lock_guard<main_thread::Mutex> lock;
        explicit Operation(Il2cppEngine& e) : engine(e), lock(e.m_mutex) { ++engine.depth; }
        ~Operation() {
            if (--engine.depth || !engine.owned_thread) return;
            auto* thread = engine.owned_thread;
            engine.owned_thread = nullptr;
            if (!detail::shutting_down())
                guarded([&] { engine.m_api.thread_detach(thread); });
        }
    };

    // Keeps this thread attached over many operations, without holding the lock in between.
    struct Attached {
        Il2cppEngine& engine;
        void* thread = nullptr;
        explicit Attached(Il2cppEngine& e) : engine(e) {
            auto& api = e.m_api;
            if (!e.m_ok || !e.m_domain || !api.thread_current || !api.thread_detach || detail::shutting_down() || detail::unity_closing()) return;
            guarded([&] { if (!api.thread_current()) thread = api.thread_attach(e.m_domain); });
        }
        ~Attached() {
            if (thread && !detail::shutting_down()) guarded([&] { engine.m_api.thread_detach(thread); });
        }
    };

    bool attach()
    {
        if (!m_ok || !m_domain || detail::shutting_down() || detail::unity_closing()) return false;
        if (owned_thread) return true;
        if (m_api.thread_current && m_api.thread_detach) {
            void* current = nullptr;
            if (!guarded([&] { current = m_api.thread_current(); }).ok) return false;
            if (current) return true;
            return guarded([&] { owned_thread = m_api.thread_attach(m_domain); }).ok && owned_thread;
        }
        // Older export sets cannot identify ownership. Preserve their behavior.
        thread_local bool attached = false;
        if (!attached) {
            void* thread = nullptr;
            attached = guarded([&] { thread = m_api.thread_attach(m_domain); }).ok && thread;
        }
        return attached;
    }

    void need()
    {
        if (!attach()) throw std::runtime_error("IL2CPP is not ready yet");
    }

    // ---- metadata -----------------------------------------------------------

    void load_images()
    {
        if (!m_images.empty()) return;
        size_t n = 0;
        void** asms = m_api.domain_get_assemblies(m_domain, &n);
        for (size_t i = 0; asms && i < n; i++)
            if (void* img = m_api.assembly_get_image(asms[i])) m_images.push_back(img);
    }

    static bool engine_image(const std::string& n)
    {
        for (const char* p : { "UnityEngine", "Unity.", "System", "mscorlib", "Mono.", "netstandard", "Newtonsoft", "__Generated" })
            if (n.rfind(p, 0) == 0) return true;
        return false;
    }

    // The game's own assemblies first, then the engine's.
    std::vector<size_t> image_order()
    {
        std::vector<size_t> idx(m_images.size());
        for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
        std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) {
            auto rank = [&](size_t i) {
                std::string n = safe(m_api.image_get_name(m_images[i]));
                return n.rfind("Assembly-CSharp", 0) == 0 ? 0 : engine_image(n) ? 2 : 1;
            };
            return rank(a) < rank(b);
        });
        return idx;
    }

    std::vector<void*> classes_of(void* img)
    {
        std::vector<void*> out;
        size_t n = m_api.image_get_class_count(img);
        for (size_t i = 0; i < n; i++)
            if (void* k = m_api.image_get_class(img, i)) out.push_back(k);
        return out;
    }

    // Nested classes are named Outer.Inner, like in C#.
    std::string class_label(void* k)
    {
        std::string n = safe(m_api.class_get_name(k));
        if (m_api.class_get_declaring_type)
            for (void* d = m_api.class_get_declaring_type ? m_api.class_get_declaring_type(k) : nullptr; d; d = m_api.class_get_declaring_type(d)) n = safe(m_api.class_get_name(d)) + "." + n;
        return n;
    }

    std::string full_name(void* k)
    {
        std::string ns = safe(m_api.class_get_namespace(k));
        return ns.empty() ? class_label(k) : ns + "." + class_label(k);
    }

    static std::string cls_id(void* k) { return "cls:" + util::hex((uintptr_t)k); }
    static std::string obj_id(uintptr_t o) { return "obj:" + util::hex(o); }
    static void* cls_from_id(const std::string& id)
    {
        return id.rfind("cls:", 0) == 0 ? (void*)(uintptr_t)util::parse_hex(id.substr(4)).value_or(0) : nullptr;
    }
    static uintptr_t obj_from_id(const std::string& id)
    {
        return id.rfind("obj:", 0) == 0 ? (uintptr_t)util::parse_hex(id.substr(4)).value_or(0) : 0;
    }

    std::string type_name(void* t)
    {
        if (!t) return "";
        char* n = m_api.type_get_name ? m_api.type_get_name(t) : nullptr;
        std::string s = safe(n);
        if (n && m_api.free) m_api.free(n);
        return s;
    }

    // "System.Collections.Generic.List<UnityEngine.Vector3>" -> "List<Vector3>", the way the
    // Mono explorer shows it. With cs, System types get their C# names: "List<float>".
    std::string friendly(void* t, bool cs = false)
    {
        static const std::map<std::string, std::string> alias = {
            { "System.Single", "float" }, { "System.Double", "double" }, { "System.Int32", "int" }, { "System.UInt32", "uint" },
            { "System.Int64", "long" }, { "System.UInt64", "ulong" }, { "System.Int16", "short" }, { "System.UInt16", "ushort" },
            { "System.Byte", "byte" }, { "System.SByte", "sbyte" }, { "System.Boolean", "bool" }, { "System.String", "string" },
            { "System.Object", "object" }, { "System.Void", "void" }, { "System.Char", "char" },
        };
        std::string s = type_name(t), out, full;
        auto flush = [&] {
            if (full.empty()) return;
            auto it = cs ? alias.find(full) : alias.end();
            out += it != alias.end() ? it->second : full.substr(full.rfind('.') == std::string::npos ? 0 : full.rfind('.') + 1);
            full.clear();
        };
        for (char c : s) {
            if (isalnum((unsigned char)c) || c == '_' || c == '`' || c == '.') { full += c; continue; }
            flush();
            out += c;
        }
        flush();
        return out;
    }

    static std::string access(int a, bool type_level)
    {
        if (type_level) {
            switch (a) {
            case 1: case 2: return "public ";
            case 3: return "private ";
            case 4: return "protected ";
            default: return "internal ";
            }
        }
        switch (a) {
        case 1: return "private ";
        case 2: return "private protected ";
        case 3: return "internal ";
        case 4: return "protected ";
        case 5: return "protected internal ";
        case 6: return "public ";
        default: return "";
        }
    }

    std::vector<Field> fields_of(void* k, bool parents = true)
    {
        std::vector<Field> out;
        for (void* c = k; c; c = parents ? m_api.class_get_parent(c) : nullptr) {
            void* it = nullptr;
            while (void* f = m_api.class_get_fields(c, &it)) {
                Field x;
                x.f = f;
                x.name = safe(m_api.field_get_name(f));
                x.type = m_api.field_get_type(f);
                x.type_name = friendly(x.type);
                x.tenum = m_api.type_get_type(x.type);
                x.offset = m_api.field_get_offset(f);
                x.flags = m_api.field_get_flags(f);
                x.is_static = (x.flags & (FIELD_STATIC | FIELD_LITERAL)) != 0;
                out.push_back(x);
            }
        }
        return out;
    }

    std::optional<Field> field_named(void* k, const std::string& name)
    {
        for (auto& f : fields_of(k))
            if (f.name == name) return f;
        return std::nullopt;
    }

    // Unity's own base classes have hundreds of properties that say little about the game.
    bool engine_class(void* k)
    {
        std::string ns = safe(m_api.class_get_namespace(k));
        return ns.rfind("UnityEngine", 0) == 0 || ns.rfind("System", 0) == 0 || ns.rfind("Unity.", 0) == 0;
    }

    std::vector<Prop> props_of(void* k, bool own_only)
    {
        std::vector<Prop> out;
        if (!m_api.class_get_properties || !m_api.property_get_name) return out;
        std::set<std::string> seen;
        for (void* c = k; c; c = m_api.class_get_parent(c)) {
            if (c != k && (own_only || engine_class(c))) break;
            void* it = nullptr;
            while (void* p = m_api.class_get_properties(c, &it)) {
                Prop x;
                x.p = p;
                x.name = safe(m_api.property_get_name(p));
                x.get = m_api.property_get_get_method ? m_api.property_get_get_method(p) : nullptr;
                x.set = m_api.property_get_set_method ? m_api.property_get_set_method(p) : nullptr;
                void* any = x.get ? x.get : x.set;
                if (!any || !seen.insert(x.name).second) continue;
                // Indexers (this[int]) need arguments, so they are not values.
                if (x.get && m_api.method_get_param_count(x.get) != 0) continue;
                x.is_static = is_static(any);
                x.type = x.get ? m_api.method_get_return_type(x.get) : (m_api.method_get_param ? m_api.method_get_param(x.set, 0) : nullptr);
                if (!x.type) continue;
                out.push_back(x);
            }
        }
        return out;
    }

    std::optional<Prop> prop_named(void* k, const std::string& name)
    {
        for (auto& p : props_of(k, false))
            if (p.name == name) return p;
        return std::nullopt;
    }

    std::vector<void*> methods_of(void* k)
    {
        std::vector<void*> out;
        void* it = nullptr;
        while (void* m = m_api.class_get_methods(k, &it)) out.push_back(m);
        return out;
    }

    // First method with this name and parameter count (-1: any), searching base classes too.
    // signature lists parameter types, each optionally followed by a name, and picks between overloads.
    bool takes(void* m, const json& signature)
    {
        if (!signature.is_array()) return true;
        uint32_t n = m_api.method_get_param_count(m);
        if (n != signature.size() || !m_api.method_get_param) return false;
        for (uint32_t i = 0; i < n; i++) {
            const std::string type = friendly(m_api.method_get_param(m, i));
            const std::string want = signature[i].is_string() ? signature[i].get<std::string>() : "";
            if (want != type && !want.starts_with(type + " ")) return false;
        }
        return true;
    }

    void* find_method(void* k, const std::string& name, int argc, const json& signature = json())
    {
        auto key = std::make_tuple(k, name, argc, signature.dump());
        if (auto it = m_method_cache.find(key); it != m_method_cache.end()) return it->second;
        void* hit = nullptr;
        for (void* c = k; c && !hit; c = m_api.class_get_parent(c))
            for (void* m : methods_of(c))
                if (safe(m_api.method_get_name(m)) == name && (argc < 0 || (int)m_api.method_get_param_count(m) == argc) &&
                    !(m_api.method_is_generic && m_api.method_is_generic(m)) && takes(m, signature)) {
                    hit = m;
                    break;
                }
        m_method_cache[key] = hit;
        return hit;
    }

    void* need_method(void* k, const std::string& name, int argc)
    {
        void* m = k ? find_method(k, name, argc) : nullptr;
        if (!m) throw std::runtime_error(name + " is not in this game (Unity strips what a game does not use)");
        return m;
    }

    bool is_static(void* m)
    {
        uint32_t iflags = 0;
        return (m_api.method_get_flags(m, &iflags) & METHOD_STATIC) != 0;
    }

    // Can the dashboard pass this type as an argument?
    bool simple_type(void* t)
    {
        if (!t) return false;
        int te = m_api.type_get_type(t);
        if (m_api.type_is_byref && m_api.type_is_byref(t)) return false;
        if (kPrim.count(te) || te == T_STRING) return true;
        if (te == T_VALUETYPE) {
            void* k = class_from(t);
            return k && (is_enum(k) || struct_fields(k).size() > 0);
        }
        return te == T_CLASS || te == T_OBJECT;  // an obj: id
    }

    // A function's parameters for Discover. missing names the first one Seer cannot supply.
    struct Params
    {
        json list = json::array();
        std::string missing;
    };
    Params params_of(void* m)
    {
        Params out;
        const uint32_t pc = m_api.method_get_param_count(m);
        if (pc > 6) out.missing = "more than six values";
        if (m_api.method_is_generic && m_api.method_is_generic(m)) out.missing = "a generic type";
        for (uint32_t i = 0; i < pc && out.missing.empty(); i++) {
            void* t = m_api.method_get_param ? m_api.method_get_param(m, i) : nullptr;
            if (!t) { out.missing = "an unknown type"; break; }
            const int te = m_api.type_get_type(t);
            std::string name = m_api.method_get_param_name ? safe(m_api.method_get_param_name(m, i)) : "";
            json p = { { "name", name.empty() ? "arg" + std::to_string(i + 1) : name }, { "type", friendly(t) } };
            void* k = te == T_VALUETYPE ? class_from(t) : nullptr;
            if (m_api.type_is_byref && m_api.type_is_byref(t)) out.missing = friendly(t);
            else if (te == 0x02) p["kind"] = "bool";
            else if (te >= 0x04 && te <= 0x0D) p["kind"] = "number";  // int8 to double
            else if (te == T_STRING) p["kind"] = "string";
            else if (is_enum(k)) {
                p["kind"] = "enum";
                p["choices"] = json::array();
                for (auto& [n, v] : enum_values(k)) p["choices"].push_back({ { "name", n }, { "value", v } });
            } else out.missing = friendly(t);
            if (out.missing.empty()) out.list.push_back(std::move(p));
        }
        return out;
    }

    json method_row(void* m)
    {
        uint32_t pc = m_api.method_get_param_count(m);
        json names = json::array();
        bool callable = !(m_api.method_is_generic && m_api.method_is_generic(m));
        for (uint32_t i = 0; i < pc; i++) {
            void* t = m_api.method_get_param ? m_api.method_get_param(m, i) : nullptr;
            std::string pn = m_api.method_get_param_name ? safe(m_api.method_get_param_name(m, i)) : "";
            names.push_back((t ? friendly(t) : "?") + (pn.empty() ? "" : " " + pn));
            if (!simple_type(t)) callable = false;
        }
        json r = member(safe(m_api.method_get_name(m)), friendly(m_api.method_get_return_type(m)), nullptr, "method", callable);
        r["params"] = names;
        r["static"] = is_static(m);
        r["address"] = util::hex(ptr_at((uintptr_t)m));
        return r;
    }

    // ---- types and values ---------------------------------------------------

    // Optional exports: null without them.
    void* class_from(void* t) { return t && m_api.class_from_type ? m_api.class_from_type(t) : nullptr; }
    void* class_named(void* img, const std::string& ns, const std::string& name)
    {
        if (m_api.class_from_name) return m_api.class_from_name(img, ns.c_str(), name.c_str());
        for (void* k : classes_of(img))
            if (class_label(k) == name && safe(m_api.class_get_namespace(k)) == ns) return k;
        return nullptr;
    }

    bool is_enum(void* k) { return m_api.class_is_enum && k && m_api.class_is_enum(k); }

    // A type stored inline (struct, enum, primitive) rather than as a reference.
    bool value_type(void* t)
    {
        if (!t) return false;
        int te = m_api.type_get_type(t);
        if (kPrim.count(te) || te == T_VALUETYPE) return true;
        if (te == T_GENERICINST && m_api.class_from_type && m_api.class_is_valuetype) {
            void* k = class_from(t);
            return k && m_api.class_is_valuetype(k);
        }
        return false;
    }

    size_t value_size(void* t)
    {
        int te = m_api.type_get_type(t);
        if (size_t s = kPrimSize(te)) return s;
        if (!value_type(t)) return P;
        void* k = class_from(t);
        uint32_t align = 0;
        int32_t s = k && m_api.class_value_size ? m_api.class_value_size(k, &align) : 0;
        return s > 0 ? (size_t)s : 0;
    }

    // The underlying number type of an enum.
    int enum_base(void* k)
    {
        void* bt = k && m_api.class_enum_basetype ? m_api.class_enum_basetype(k) : nullptr;
        int te = bt ? m_api.type_get_type(bt) : 0x08;
        return kPrimSize(te) ? te : 0x08;
    }

    // A constant's number. owner is the enum that declares it, when that is what is being read.
    json enum_literal(const Field& f, void* owner = nullptr)
    {
        const int te = f.tenum == T_VALUETYPE ? enum_base(owner ? owner : class_from(f.type)) : f.tenum;
        alignas(16) uint8_t buf[16] = {};
        if (!kPrim.count(te) || !m_api.field_static_get_value || !guarded([&] { m_api.field_static_get_value(f.f, buf); }).ok) return nullptr;
        return read_typed((uintptr_t)buf, kPrim.at(te));
    }

    // name -> value for every value of an enum.
    std::vector<std::pair<std::string, int64_t>> enum_values(void* k)
    {
        std::vector<std::pair<std::string, int64_t>> out;
        int bt = enum_base(k);
        for (auto& f : fields_of(k, false)) {
            if (!(f.flags & FIELD_LITERAL)) continue;
            alignas(16) uint8_t buf[16] = {};
            if (!guarded([&] { m_api.field_static_get_value(f.f, buf); }).ok) continue;
            json v = read_typed((uintptr_t)buf, kPrim.at(bt));
            if (v.is_number()) out.push_back({ f.name, v.get<int64_t>() });
        }
        return out;
    }

    bool is_flags(void* k)
    {
        if (!m_api.class_has_attribute) return false;
        if (!m_flags_attribute)
            for (void* img : m_images)
                if ((m_flags_attribute = class_named(img, "System", "FlagsAttribute"))) break;
        bool has = false;
        return m_flags_attribute && guarded([&] { has = m_api.class_has_attribute(k, m_flags_attribute); }).ok && has;
    }

    // The game's names for an enum member. Flags combine, so they are not a list, and a dropdown holds 64.
    void add_choices(json& row, void* t)
    {
        if (!value_type(t)) return;
        void* k = class_from(t);
        if (!is_enum(k) || is_flags(k)) return;
        const auto values = enum_values(k);
        if (values.empty() || values.size() > 64) return;
        for (auto& [n, v] : values) row["choices"].push_back({ { "name", n }, { "value", v } });
    }

    // Instance fields of a struct that are plain numbers, with offsets into the unboxed data.
    std::vector<Field> struct_fields(void* k)
    {
        std::vector<Field> out;
        for (auto& f : fields_of(k, false)) {
            if (f.is_static) continue;
            if (!kPrim.count(f.tenum) || f.offset < 2 * P) return {};
            f.offset -= 2 * P;
            out.push_back(f);
        }
        return out.size() <= 8 ? out : std::vector<Field>{};
    }

    json managed_string(uintptr_t s)
    {
        if (!s) return nullptr;
        int32_t len = val_at<int32_t>(s + 2 * P, -1);
        if (len < 0 || len > 1 << 20) return nullptr;
        len = std::min(len, 4096);
        std::wstring w(len, L'\0');
        if (len && !mem::read(s + 2 * P + 4, w.data(), len * 2)) return nullptr;
        return util::narrow(w);
    }

    // Shows the value of type t stored at address at. Objects become links (obj: ids).
    json value_of(void* t, uintptr_t at, const Field* static_field = nullptr)
    {
        alignas(16) uint8_t buf[256] = {};
        int te = m_api.type_get_type(t);
        if (static_field) {
            size_t need_size = value_size(t);
            if (need_size > sizeof(buf)) return "(too large to show)";
            if (!guarded([&] { m_api.field_static_get_value(static_field->f, buf); }).ok) return nullptr;
            at = (uintptr_t)buf;
        }
        if (auto it = kPrim.find(te); it != kPrim.end()) return read_typed(at, it->second);
        if (te == T_STRING) return managed_string(ptr_at(at));
        if (value_type(t)) {
            void* k = class_from(t);
            if (is_enum(k)) {
                json n = read_typed(at, kPrim.at(enum_base(k)));
                if (!n.is_number()) return nullptr;
                for (auto& [name, v] : enum_values(k))
                    if (v == n.get<int64_t>()) return name;
                return n;
            }
            auto fs = struct_fields(k);
            if (fs.empty()) return "(" + friendly(t) + ")";
            std::string s;
            for (auto& f : fs) {
                json v = read_typed(at + f.offset, kPrim.at(f.tenum));
                if (!s.empty()) s += ", ";
                s += v.is_number_float() ? std::format("{:g}", v.get<double>()) : v.dump();
            }
            return s;
        }
        if (te == T_PTR) return util::hex(ptr_at(at));
        uintptr_t v = ptr_at(at);
        return v ? json(obj_id(v)) : json();
    }

    bool editable(void* t, int field_flags = 0)
    {
        if (field_flags & FIELD_LITERAL) return false;
        int te = m_api.type_get_type(t);
        if (kPrim.count(te) || te == T_STRING) return true;
        if (te == T_VALUETYPE) {
            void* k = class_from(t);
            return is_enum(k) || !struct_fields(k).empty();
        }
        return false;
    }

    bool writable(const Field& f) { return editable(f.type, f.flags) && !(f.flags & FIELD_INITONLY && f.is_static); }

    // Turns a dashboard value into what the runtime stores for type t.
    // Value types fill buf; reference types return the object pointer in ref.
    void convert(void* t, const json& v, std::vector<uint8_t>& buf, void*& ref)
    {
        int te = m_api.type_get_type(t);
        ref = nullptr;
        buf.assign(std::max<size_t>(16, value_size(t)), 0);
        if (auto it = kPrim.find(te); it != kPrim.end()) {
            json x = v;
            if (te == 0x02) x = truthy(v);
            if (!write_typed((uintptr_t)buf.data(), it->second, x)) throw std::runtime_error("expected a " + it->second);
            return;
        }
        if (te == T_STRING) {
            if (v.is_null()) return;
            if (!m_api.string_new) throw std::runtime_error("this game can not make new text");
            std::string s = v.is_string() ? v.get<std::string>() : v.dump();
            ref = m_api.string_new(s.c_str());
            return;
        }
        if (value_type(t)) {
            void* k = class_from(t);
            if (is_enum(k)) {
                json n = v;
                if (v.is_string()) {
                    std::string s = v.get<std::string>();
                    n = nullptr;
                    for (auto& [name, val] : enum_values(k))
                        if (util::lower(name) == util::lower(s)) n = val;
                    if (n.is_null()) n = std::stoll(s);
                }
                if (!write_typed((uintptr_t)buf.data(), kPrim.at(enum_base(k)), n)) throw std::runtime_error("expected a number or a name");
                return;
            }
            auto fs = struct_fields(k);
            if (fs.empty()) throw std::runtime_error(friendly(t) + " can not be edited here");
            std::vector<double> nums;
            if (v.is_array()) {
                for (auto& x : v) nums.push_back(x.get<double>());
            } else {
                std::string s = v.is_string() ? v.get<std::string>() : v.dump();
                for (auto& part : util::split(s, ',')) {
                    std::string p = util::trim(part);
                    if (!p.empty() && p.front() == '(') p.erase(0, 1);
                    if (!p.empty() && p.back() == ')') p.pop_back();
                    if (!p.empty()) nums.push_back(std::stod(p));
                }
            }
            if (nums.size() != fs.size()) throw std::runtime_error(std::format("{} takes {} numbers, like 1, 2, 3", friendly(t), fs.size()));
            for (size_t i = 0; i < fs.size(); i++) write_typed((uintptr_t)buf.data() + fs[i].offset, kPrim.at(fs[i].tenum), nums[i]);
            return;
        }
        if (v.is_null()) return;
        if (uintptr_t o = v.is_string() ? obj_from_id(v.get<std::string>()) : 0) {
            void* k = class_of(o);  // throws when the object is gone
            if (!assignable(t, k)) throw std::runtime_error(friendly(t) + " can not hold a " + class_label(k));
            ref = (void*)o;
            return;
        }
        throw std::runtime_error(friendly(t) + " takes an object id (obj:0x...) or null");
    }

    // Whether a reference of type t may point at an object of class k.
    bool assignable(void* t, void* k)
    {
        void* target = m_api.class_from_type ? m_api.class_from_type(t) : nullptr;
        if (!target) return true;
        if (m_api.class_is_assignable_from) {
            bool fits = false;
            return guarded([&] { fits = m_api.class_is_assignable_from(target, k); }).ok && fits;
        }
        // Without the runtime's check, only a plain class can be judged. Let the rest through.
        if (m_api.type_get_type(t) != T_CLASS || !m_api.class_is_interface || m_api.class_is_interface(target)) return true;
        return is_a(k, target);
    }

    static bool truthy(const json& v)
    {
        if (v.is_boolean()) return v.get<bool>();
        if (v.is_number()) return v.get<double>() != 0;
        if (v.is_string()) {
            auto s = util::lower(v.get<std::string>());
            return s == "true" || s == "1" || s == "on" || s == "yes";
        }
        return false;
    }

    bool write_field(const Field& f, uintptr_t o, const json& v)
    {
        if (f.flags & FIELD_LITERAL) return false;  // a constant has no storage of its own
        std::vector<uint8_t> buf;
        void* ref = nullptr;
        convert(f.type, v, buf, ref);
        bool vt = value_type(f.type);
        if (f.is_static) {
            if (!m_api.field_static_set_value) return false;
            void* src = vt ? (void*)buf.data() : ref;  // a reference is passed as is, not by address
            return guarded([&] { m_api.field_static_set_value(f.f, src); }).ok;
        }
        if (!o) return false;
        uintptr_t at = o + f.offset;
        if (vt) return mem::write(at, buf.data(), value_size(f.type));
        // References go through the GC's write barrier when the game has one.
        if (m_api.gc_wbarrier_set_field) return guarded([&] { m_api.gc_wbarrier_set_field((void*)o, (void**)at, ref); }).ok;
        return mem::write<uintptr_t>(at, (uintptr_t)ref);
    }

    // ---- calling game code (main thread) ------------------------------------

    std::string exception_text(void* exc)
    {
        if (m_api.format_exception) {
            char buf[512] = {};
            if (guarded([&] { m_api.format_exception(exc, buf, sizeof(buf) - 1); }).ok && buf[0]) return buf;
        }
        void* k = nullptr;
        guarded([&] { k = m_api.object_get_class(exc); });
        return k ? full_name(k) : "a managed exception";
    }

    void* invoke(void* m, void* obj, void** args)
    {
        void* exc = nullptr;
        void* ret = nullptr;
        auto g = guarded([&] { ret = m_api.runtime_invoke(m, obj, args, &exc); });
        if (!g.ok) throw std::runtime_error("the call crashed: " + exception_name(g.code));
        if (exc) {
            std::string t = exception_text(exc);
            if (t.find("main thread") != std::string::npos) t += " (Seer could not reach the game's main thread)";
            throw std::runtime_error("the game threw: " + t);
        }
        return ret;
    }

    void* invoke_args(void* m, void* obj, const json& list)
    {
        uint32_t pc = m_api.method_get_param_count(m);
        if (list.size() != pc) throw std::runtime_error(std::format("{} takes {} arguments", safe(m_api.method_get_name(m)), pc));
        Args a;
        a.bufs.resize(pc);
        for (uint32_t i = 0; i < pc; i++) {
            void* t = m_api.method_get_param ? m_api.method_get_param(m, i) : nullptr;
            if (!t) throw std::runtime_error("this game does not say what the arguments are");
            void* ref = nullptr;
            convert(t, list[i], a.bufs[i], ref);
            a.ptrs.push_back(value_type(t) ? (void*)a.bufs[i].data() : ref);
        }
        return invoke(m, obj, pc ? a.ptrs.data() : nullptr);
    }

    // What a call returned, for the dashboard.
    json returned(void* m, void* r)
    {
        void* rt = m_api.method_get_return_type(m);
        if (!rt || m_api.type_get_type(rt) == T_VOID || !r) return nullptr;
        if (value_type(rt)) return value_of(rt, (uintptr_t)m_api.object_unbox(r));
        if (m_api.type_get_type(rt) == T_STRING) return managed_string((uintptr_t)r);
        uintptr_t slot = (uintptr_t)r;
        return value_of(rt, (uintptr_t)&slot);
    }

    // A getter's value. Returns {value} or {error}.
    json prop_value(const Prop& p, uintptr_t o)
    {
        try {
            void* r = invoke(p.get, p.is_static ? nullptr : (void*)o, nullptr);
            return returned(p.get, r);
        } catch (const std::exception& e) {
            return std::string("(error: ") + e.what() + ")";
        }
    }

    // ---- Unity objects (main thread) ----------------------------------------

    void* unity_class(const std::string& name)
    {
        if (auto it = m_unity.find(name); it != m_unity.end()) return it->second;
        void* hit = nullptr;
        for (void* img : m_images) {
            std::string n = safe(m_api.image_get_name(img));
            if (n.rfind("UnityEngine", 0) != 0) continue;
            if ((hit = class_named(img, "UnityEngine", name))) break;
        }
        m_unity[name] = hit;
        return hit;
    }

    void* class_of(uintptr_t o)
    {
        void* k = nullptr;
        if (!o || !guarded([&] { k = m_api.object_get_class((void*)o); }).ok || !k) throw std::runtime_error("this object is gone");
        // A freed object can point anywhere. A real class has a readable name.
        std::string n;
        if (!guarded([&] { n = safe(m_api.class_get_name(k)); }).ok || n.empty()) throw std::runtime_error("this object is gone");
        return k;
    }

    bool is_a(void* k, void* base)
    {
        if (!base) return false;
        for (void* c = k; c; c = m_api.class_get_parent(c))
            if (c == base) return true;
        return false;
    }

    // Calls a method with no arguments that returns an object.
    void* call_obj(void* k, const char* name, void* obj)
    {
        void* m = k ? find_method(k, name, 0) : nullptr;
        return m ? invoke(m, obj, nullptr) : nullptr;
    }

    std::string obj_name(void* o)
    {
        void* m = unity_class("Object") ? find_method(unity_class("Object"), "get_name", 0) : nullptr;
        if (!m) return "";
        try {
            json s = managed_string((uintptr_t)invoke(m, o, nullptr));
            return s.is_string() ? s.get<std::string>() : "";
        } catch (const std::exception&) {
            return "";
        }
    }

    std::string obj_title(uintptr_t o)
    {
        void* k = class_of(o);
        std::string cn = class_label(k);
        if (!is_a(k, unity_class("Object"))) return cn;
        std::string n = obj_name((void*)o);
        return n.empty() ? cn : n + " (" + cn + ")";
    }

    json go_bool(uintptr_t go, const char* getter)
    {
        void* m = find_method(unity_class("GameObject"), getter, 0);
        if (!m) return nullptr;
        void* r = invoke(m, (void*)go, nullptr);
        return r ? json(val_at<uint8_t>((uintptr_t)m_api.object_unbox(r)) != 0) : json();
    }

    std::vector<void*> children_of(void* tr)
    {
        std::vector<void*> out;
        void* tk = unity_class("Transform");
        if (!tr || !tk) return out;
        void* cnt = find_method(tk, "get_childCount", 0);
        void* get = find_method(tk, "GetChild", 1);
        if (!cnt || !get) return out;
        void* r = invoke(cnt, tr, nullptr);
        int n = r ? val_at<int32_t>((uintptr_t)m_api.object_unbox(r)) : 0;
        for (int i = 0; i < n && i < 5000; i++) {
            int32_t idx = i;
            void* args[1] = { &idx };
            if (void* c = invoke(get, tr, args)) out.push_back(c);
        }
        return out;
    }

    json go_node(void* go)
    {
        void* tr = call_obj(unity_class("GameObject"), "get_transform", go);
        int kids = 0;
        if (void* cnt = tr ? find_method(unity_class("Transform"), "get_childCount", 0) : nullptr)
            if (void* r = invoke(cnt, tr, nullptr)) kids = val_at<int32_t>((uintptr_t)m_api.object_unbox(r));
        json active = go_bool((uintptr_t)go, "get_activeSelf");
        return node(obj_id((uintptr_t)go), obj_name(go), "GameObject", kids, "", active.is_boolean() ? active.get<bool>() : true);
    }

    // Live objects of class k: FindObjectsOfType(Type), or FindObjectsByType on newer Unity.
    std::vector<uintptr_t> instances(void* k, size_t limit, bool include_inactive = false)
    {
        std::vector<uintptr_t> out;
        void* uo = unity_class("Object");
        if (!uo) throw std::runtime_error("UnityEngine.CoreModule not found");
        if (!is_a(k, uo)) throw std::runtime_error(class_label(k) + " is not a Unity object, so it can not be listed");
        if (!m_api.type_get_object || !m_api.class_get_type) throw std::runtime_error("this game does not offer type objects");
        void* type_obj = m_api.type_get_object(m_api.class_get_type(k));
        void* arr = nullptr;
        uint8_t inactive = include_inactive ? 1 : 0;
        int32_t sort_none = 0;
        if (void* m = include_inactive ? find_method(uo, "FindObjectsOfType", 2) : nullptr) {
            void* args[2] = { type_obj, &inactive };
            arr = invoke(m, nullptr, args);
        } else if (void* m1 = find_method(uo, "FindObjectsOfType", 1)) {
            void* args[1] = { type_obj };
            arr = invoke(m1, nullptr, args);
        } else if (void* m2 = find_method(uo, "FindObjectsByType", 2)) {
            void* args[2] = { type_obj, &sort_none };
            arr = invoke(m2, nullptr, args);
        } else {
            throw std::runtime_error("FindObjectsOfType is not in this game");
        }
        if (!arr) return out;
        uintptr_t a = (uintptr_t)arr;
        size_t n = m_api.array_length ? m_api.array_length(arr) : static_cast<size_t>(val_at<uintptr_t>(a + 3 * P));  // klass, monitor, bounds, max_length
        for (size_t i = 0; i < n && i < limit; i++)
            if (uintptr_t o = ptr_at(a + 4 * P + i * P)) out.push_back(o);
        return out;
    }

    // Root objects of every loaded scene. Kept for a second because the tree asks often.
    std::vector<void*> scene_roots()
    {
        auto now = std::chrono::steady_clock::now();
        if (now - m_roots_at < std::chrono::seconds(1)) return m_roots;
        std::vector<void*> roots;
        void* tk = unity_class("Transform");
        if (!tk) throw std::runtime_error("UnityEngine.Transform not found");
        void* parent = find_method(tk, "get_parent", 0);
        void* go_of = unity_class("Component") ? find_method(unity_class("Component"), "get_gameObject", 0) : nullptr;
        if (!parent || !go_of) throw std::runtime_error("Transform.parent is not in this game");
        for (uintptr_t t : instances(tk, 200000, true)) {
            if (invoke(parent, (void*)t, nullptr)) continue;
            if (void* go = invoke(go_of, (void*)t, nullptr)) roots.push_back(go);
            if (roots.size() >= 3000) break;
        }
        std::vector<std::pair<std::string, void*>> named;
        for (void* go : roots) named.push_back({ util::lower(obj_name(go)), go });
        std::stable_sort(named.begin(), named.end(), [](auto& a, auto& b) { return a.first < b.first; });
        m_roots.clear();
        for (auto& [n, go] : named) m_roots.push_back(go);
        m_roots_at = now;
        return m_roots;
    }

    // How an object reference reads in the dashboard: "Name (Class)" for Unity objects,
    // "List<Item> (12)" for collections, else the class name. The row links to the object.
    json describe_obj(uintptr_t o)
    {
        void* k = nullptr;
        if (!guarded([&] { k = m_api.object_get_class((void*)o); }).ok || !k) return "(gone)";
        if (is_a(k, unity_class("Object"))) return alive(o) ? obj_title(o) : "(destroyed)";
        std::string tn = class_label(k);
        if (tn.size() > 2 && tn.substr(tn.size() - 2) == "[]") {
            size_t n = m_api.array_length ? m_api.array_length((void*)o) : (size_t)val_at<uintptr_t>(o + 3 * P);
            return std::format("{} ({})", tn, n);
        }
        if (auto f = field_named(k, "_size"); f && f->tenum == 0x08 && !f->is_static) return std::format("{} ({})", friendly(m_api.class_get_type(k)), val_at<int32_t>(o + f->offset));
        return m_api.class_get_type ? friendly(m_api.class_get_type(k)) : tn;
    }

    json linkify(json r)
    {
        json v = r["value"];
        if (v.is_string() && v.get<std::string>().rfind("obj:", 0) == 0) {
            r["kind"] = "link";
            r["link"] = v;
            r["value"] = describe_obj(obj_from_id(v.get<std::string>()));
        }
        return r;
    }

    json link_row(const std::string& name, const std::string& type, uintptr_t o)
    {
        json r = member(name, type, describe_obj(o));
        r["kind"] = "link";
        r["link"] = obj_id(o);
        return r;
    }

    // ---- pages (main thread) ------------------------------------------------

    json field_row(const Field& f, uintptr_t o)
    {
        json v = o ? value_of(f.type, o + f.offset) : value_of(f.type, 0, &f);
        json r = member(f.name, f.type_name, v, "field", writable(f));
        add_choices(r, f.type);
        if (!o && f.is_static) r["static"] = true;
        if (o) {
            r["offset"] = util::hex(f.offset);
            r["address"] = util::hex(o + f.offset);
        }
        return linkify(r);
    }

    json prop_row(const Prop& p, uintptr_t o)
    {
        json v = p.get ? prop_value(p, o) : json("(set only)");
        json r = member(p.name, friendly(p.type), v, "field", p.set && editable(p.type));
        add_choices(r, p.type);
        r["property"] = true;
        if (p.is_static) r["static"] = true;
        return linkify(r);
    }

    json members_of(void* k, uintptr_t o, bool statics)
    {
        json rows = json::array();
        std::set<std::string> seen;
        for (void* c = k; c && rows.size() < 400; c = statics ? nullptr : m_api.class_get_parent(c)) {
            if (c != k && engine_class(c)) break;
            for (auto& f : fields_of(c, false)) {
                if (f.is_static != statics || f.name.find('<') != std::string::npos || !seen.insert(f.name).second) continue;
                rows.push_back(field_row(f, statics ? 0 : o));
            }
        }
        for (auto& p : props_of(k, false)) {
            if (p.is_static != statics || kSkipProps.count(p.name) || !seen.insert(p.name).second) continue;
            rows.push_back(prop_row(p, o));
            if (rows.size() >= 500) break;
        }
        return rows;
    }

    json method_rows(void* k, bool statics)
    {
        json rows = json::array();
        for (void* c = k; c; c = m_api.class_get_parent(c)) {
            if (c != k && (statics || engine_class(c))) break;
            for (void* m : methods_of(c)) {
                uint32_t iflags = 0;
                uint32_t mf = m_api.method_get_flags(m, &iflags);
                if (((mf & METHOD_STATIC) != 0) != statics || (mf & METHOD_SPECIAL) || safe(m_api.method_get_name(m)).find('<') != std::string::npos) continue;
                rows.push_back(method_row(m));
            }
        }
        return rows;
    }

    json class_page(void* k)
    {
        json sections = json::array();
        if (is_a(k, unity_class("Object"))) {
            json rows = json::array();
            try {
                for (uintptr_t x : instances(k, 100)) rows.push_back(link_row(obj_title(x), "instance", x));
            } catch (const std::exception& e) {
                rows.push_back(member("(none)", "", e.what()));
            }
            sections.push_back(section("Live instances", rows));
        }
        sections.push_back(section("Static fields", members_of(k, 0, true)));
        json layout = json::array();
        for (auto& f : fields_of(k)) {
            if (f.is_static || f.name.find('<') != std::string::npos) continue;
            json r = member(f.name, f.type_name, nullptr);
            r["offset"] = util::hex(f.offset);
            add_choices(r, f.type);
            layout.push_back(r);
        }
        sections.push_back(section("Instance fields", layout));
        sections.push_back(section("Static methods", method_rows(k, true)));
        sections.push_back(section("Methods", method_rows(k, false)));
        json out = { { "title", full_name(k) }, { "type", "class" }, { "address", util::hex((uintptr_t)k) }, { "sections", sections } };
        if (is_enum(k)) {
            json vals = json::array();
            for (auto& [n, v] : enum_values(k)) vals.push_back(member(n, "value", v));
            out["sections"] = json::array({ section("Values", vals) });
        }
        return out;
    }

    json object_page(uintptr_t o)
    {
        void* k = class_of(o);
        json sections = json::array();
        void* goc = unity_class("GameObject");
        if (goc && is_a(k, goc)) {
            void* oc = unity_class("Object");
            json info = json::array();
            info.push_back(member("name", "String", obj_name((void*)o), "field", oc && find_method(oc, "set_name", 1)));
            info.push_back(member("active", "Boolean", go_bool(o, "get_activeSelf"), "field", find_method(goc, "SetActive", 1) != nullptr));
            if (void* m = find_method(goc, "get_layer", 0)) {
                void* r = invoke(m, (void*)o, nullptr);
                info.push_back(member("layer", "Int32", r ? json(val_at<int32_t>((uintptr_t)m_api.object_unbox(r))) : json(), "field", find_method(goc, "set_layer", 1) != nullptr));
            }
            if (void* m = find_method(goc, "get_tag", 0)) {
                json tag;
                try { tag = managed_string((uintptr_t)invoke(m, (void*)o, nullptr)); } catch (const std::exception&) {}
                info.push_back(member("tag", "String", tag));
            }
            sections.push_back(section("GameObject", info));
            void* tr = call_obj(goc, "get_transform", (void*)o);
            if (tr) {
                json tf = json::array();
                void* tk = class_of((uintptr_t)tr);
                for (const char* p : { "position", "localPosition", "localEulerAngles", "localScale" })
                    if (auto pr = prop_named(tk, p)) tf.push_back(member(p, "Vector3", prop_value(*pr, (uintptr_t)tr), "field", pr->set != nullptr));
                sections.push_back(section("Transform", tf));
            }
            json comps = json::array();
            if (void* gc = find_method(goc, "GetComponents", 1); gc && unity_class("Component") && m_api.type_get_object) {
                void* t = m_api.type_get_object(m_api.class_get_type(unity_class("Component")));
                void* args[1] = { t };
                if (void* arr = invoke(gc, (void*)o, args)) {
                    size_t n = m_api.array_length ? m_api.array_length(arr) : (size_t)val_at<uintptr_t>((uintptr_t)arr + 3 * P);
                    for (size_t i = 0; i < n && i < 200; i++)
                        if (uintptr_t c = ptr_at((uintptr_t)arr + 4 * P + i * P)) comps.push_back(link_row(class_label(class_of(c)), "component", c));
                }
            } else {
                comps.push_back(member("(not available)", "", "GetComponents is not in this game. Open a component from its class page instead."));
            }
            sections.push_back(section("Components", comps));
            json kids = json::array();
            for (void* c : children_of(tr))
                if (void* cg = call_obj(unity_class("Component"), "get_gameObject", c)) kids.push_back(link_row(obj_name(cg), "GameObject", (uintptr_t)cg));
            sections.push_back(section("Children", kids));
            return { { "title", obj_name((void*)o) }, { "type", "GameObject" }, { "address", obj_id(o) }, { "sections", sections } };
        }
        json fields = members_of(k, o, false);
        if (void* cc = unity_class("Component"); cc && is_a(k, cc))
            if (void* go = call_obj(cc, "get_gameObject", (void*)o)) fields.insert(fields.begin(), link_row("gameObject", "GameObject", (uintptr_t)go));
        // Arrays list their items.
        std::string tn = full_name(k);
        if (tn.size() > 2 && tn.substr(tn.size() - 2) == "[]" && m_api.class_get_element_class && m_api.class_get_type) {
            void* ek = m_api.class_get_element_class(k);
            void* et = ek ? m_api.class_get_type(ek) : nullptr;
            size_t esize = et ? (value_type(et) ? value_size(et) : P) : 0;
            json items = json::array();
            size_t n = m_api.array_length ? m_api.array_length((void*)o) : (size_t)val_at<uintptr_t>(o + 3 * P);
            for (size_t i = 0; et && esize && i < n && i < 200; i++) {
                json v = value_of(et, o + 4 * P + i * esize);
                items.push_back(linkify(member("[" + std::to_string(i) + "]", friendly(et), v)));
            }
            sections.push_back(section(std::format("Items ({})", n), items));
        }
        sections.push_back(section("Fields", fields));
        sections.push_back(section("Methods", method_rows(k, false)));
        return { { "title", obj_title(o) }, { "type", full_name(k) }, { "address", util::hex(o) }, { "sections", sections } };
    }

    json set_member(void* k, uintptr_t o, const std::string& name, const json& v)
    {
        if (auto f = field_named(k, name)) {
            if (f->flags & FIELD_LITERAL) throw std::runtime_error(name + " is a constant");
            if (!f->is_static && !o) throw std::runtime_error("open a live object to change " + name);
            if (!write_field(*f, f->is_static ? 0 : o, v)) throw std::runtime_error("the write failed");
            return { { "value", f->is_static ? value_of(f->type, 0, &*f) : value_of(f->type, o + f->offset) } };
        }
        if (auto p = prop_named(k, name)) {
            if (!p->set) throw std::runtime_error(name + " can only be read");
            if (!p->is_static && !o) throw std::runtime_error("open a live object to change " + name);
            invoke_args(p->set, p->is_static ? nullptr : (void*)o, json::array({ v }));
            return { { "value", p->get ? prop_value(*p, o) : json() } };
        }
        // Unity strips property records it thinks are unused, but the setter may still be there.
        if (void* sm = find_method(k, "set_" + name, 1)) {
            if (!is_static(sm) && !o) throw std::runtime_error("open a live object to change " + name);
            invoke_args(sm, is_static(sm) ? nullptr : (void*)o, json::array({ v }));
            void* gm = find_method(k, "get_" + name, 0);
            return { { "value", gm ? returned(gm, invoke(gm, is_static(gm) ? nullptr : (void*)o, nullptr)) : json() } };
        }
        throw std::runtime_error("no editable member named " + name);
    }

    // ---- features -----------------------------------------------------------

    static json expand(const json& ref) { return expand_binding(ref, "unity"); }

    void* find_class(const json& b)
    {
        load_images();
        std::string asmn = b.value("assembly", ""), ns = b.value("ns", ""), cn = b.value("class", "");
        // Nested classes are saved as Outer.Inner.
        std::string leaf = cn.substr(cn.rfind('.') == std::string::npos ? 0 : cn.rfind('.') + 1);
        for (void* img : m_images) {
            std::string in = safe(m_api.image_get_name(img));
            if (!asmn.empty() && in != asmn && in != asmn + ".dll") continue;
            if (void* k = class_named(img, ns, cn)) return k;
            if (leaf != cn)
                for (void* k : classes_of(img))
                    if (safe(m_api.class_get_name(k)) == leaf && class_label(k) == cn && safe(m_api.class_get_namespace(k)) == ns) return k;
        }
        return nullptr;
    }

    // A hand made feature records params 0 without asking the game. When the name has one method, that is it.
    void* only_method(void* k, const std::string& name)
    {
        for (void* c = k; c; c = m_api.class_get_parent(c)) {
            std::vector<void*> hits;
            for (void* m : methods_of(c))
                if (safe(m_api.method_get_name(m)) == name && !(m_api.method_is_generic && m_api.method_is_generic(m))) hits.push_back(m);
            if (!hits.empty()) return hits.size() == 1 ? hits[0] : nullptr;
        }
        return nullptr;
    }

    static std::string no_method(const json& ref)
    {
        std::string out = "method " + ref.value("method", "");
        if (ref.contains("signature")) out += " with the saved signature";
        else if (ref.contains("params")) out += " with " + std::to_string(ref.value("params", 0)) + " argument(s)";
        return out + " not found. If the game changed it, pick it again in the Explorer";
    }

    // bound: the ref came from mod_offsets.json, which is taken at its word.
    void* method_for(const json& ref, int argc, bool bound)
    {
        void* k = find_class(ref);
        if (!k) return nullptr;
        std::string name = ref.value("method", "");
        // A saved signature names one overload. Calling another would be wrong.
        if (ref.contains("signature")) return find_method(k, name, -1, ref["signature"]);
        if (ref.contains("params")) {
            if (void* m = find_method(k, name, ref.value("params", 0))) return m;
            return !bound && ref.value("params", 0) == 0 ? only_method(k, name) : nullptr;
        }
        if (argc >= 0)
            if (void* m = find_method(k, name, argc)) return m;
        return find_method(k, name, -1);
    }

    // A field read or write that needs no game code: static, or an instance we already know.
    std::optional<std::pair<Field, uintptr_t>> fast_field(const json& ref)
    {
        if (!ref.contains("field") || ref.contains("_seerOwner") ||
            ref.value("instance", "first") != "first") return std::nullopt;
        void* k = find_class(ref);
        if (!k) return std::nullopt;
        auto f = field_named(k, ref.value("field", ""));
        if (!f) return std::nullopt;
        if (f->is_static) return std::make_pair(*f, (uintptr_t)0);
        if (ref.contains("address")) return std::make_pair(*f, (uintptr_t)jnum(ref, "address", 0));
        uintptr_t o = cached_instance(k);
        if (!o) return std::nullopt;
        return std::make_pair(*f, o);
    }

    // The last instance of k, only while its source still holds it and Unity has not destroyed it.
    uintptr_t cached_instance(void* k)
    {
        auto it = m_inst_cache.find(k);
        if (it == m_inst_cache.end()) return 0;
        auto [o, field] = it->second;
        void* kk = nullptr;
        if (field ? static_object(field, k) == o
                  : guarded([&] { kk = m_api.object_get_class((void*)o); }).ok && kk == k && alive(o))
            return o;
        m_inst_cache.erase(it);
        return 0;
    }

    json read_ref_main(const json& ref)
    {
        void* k = find_class(ref);
        if (!k) return nullptr;
        if (ref.contains("property")) {
            auto p = prop_named(k, ref.value("property", ""));
            if (!p || !p->get) return nullptr;
            uintptr_t o = p->is_static ? 0 : instance_for(ref, k);
            if (!p->is_static && !o) return nullptr;
            void* r = invoke(p->get, (void*)o, nullptr);
            return returned(p->get, r);
        }
        // Read primitive vector elements on the main thread. Never retain an interior pointer.
        CollectionStep step;
        if (!step.parse(ref.value("field", ""))) return nullptr;
        if (!step.selector.empty()) return nullptr;
        if (step.index >= 0) {
            auto field = field_named(k, step.member);
            if (!field || m_api.type_get_type(field->type) != T_SZARRAY ||
                !m_api.class_get_element_class || !m_api.class_get_type || !m_api.array_length) return nullptr;
            uintptr_t array = 0;
            if (field->is_static) {
                if (!m_api.field_static_get_value ||
                    !guarded([&] { m_api.field_static_get_value(field->f, &array); }).ok) return nullptr;
            } else {
                auto owner = instance_for(ref, k);
                if (!owner) return nullptr;
                array = val_at<uintptr_t>(owner + field->offset);
            }
            if (!array || !alive(array)) return nullptr;
            auto element = m_api.class_get_element_class(class_of(array));
            auto type = element ? m_api.class_get_type(element) : nullptr;
            auto stride = type ? kPrimSize(m_api.type_get_type(type)) : 0;
            if (!stride || size_t(step.index) > (UINTPTR_MAX - array - 4 * P) / stride ||
                uint32_t(step.index) >= m_api.array_length((void*)array)) return nullptr;
            return value_of(type, array + 4 * P + size_t(step.index) * stride);
        }
        auto f = field_named(k, ref.value("field", ""));
        if (!f) return nullptr;
        if (f->is_static) return value_of(f->type, 0, &*f);
        uintptr_t o = instance_for(ref, k);
        return o ? value_of(f->type, o + f->offset) : json();
    }

    bool reference_type(void* type)
    {
        if (!type) return false;
        auto kind = m_api.type_get_type(type);
        return kind == T_CLASS || kind == T_OBJECT || kind == T_SZARRAY ||
            (kind == T_GENERICINST && m_api.class_from_type && m_api.class_is_valuetype &&
             m_api.class_from_type(type) && !value_type(type));
    }

    // Inspect only known BCL layouts. Never use hash-bucket order as an identity.
    std::string collection_key(const Field& f, uintptr_t at)
    {
        if (f.tenum == T_STRING) {
            auto str = ptr_at(at);
            auto n = str ? val_at<int32_t>(str + 2 * P, -1) : -1;
            if (n < 0 || n > 120) return {};
            auto text = managed_string(str);
            if (!text.is_string()) return {};
            std::string token = "s";
            for (unsigned char b : text.get<std::string>()) token += std::format("{:02x}", b);
            return token.size() <= 512 ? token : "";
        }
        if (f.tenum < 0x04 || f.tenum > 0x0b) return {};
        auto v = value_of(f.type, at);
        return v.is_number_integer() ? v.dump() : "";
    }

    using Members = std::vector<std::pair<std::string, uintptr_t>>;
    Members keyed_objects(uintptr_t o)
    {
        auto k = class_of(o);
        auto label = safe(m_api.class_get_name(k));
        bool map = label == "Dictionary`2";
        if ((!map && label != "HashSet`1") || safe(m_api.class_get_namespace(k)) != "System.Collections.Generic" ||
            !m_api.array_length || !m_api.class_get_element_class || !m_api.class_is_valuetype || !m_api.class_array_element_size) return {};
        auto storage = field_named(k, map ? "_entries" : "_slots");
        if (!storage) storage = field_named(k, map ? "entries" : "m_slots");
        auto version = field_named(k, "_version");
        if (!version) version = field_named(k, map ? "version" : "m_version");
        if (!storage || storage->is_static || storage->tenum != T_SZARRAY ||
            !version || version->is_static || version->tenum != 0x08) return {};
        auto stamp = mem::read<int32_t>(o + version->offset);
        auto array = ptr_at(o + storage->offset);
        if (!array || !stamp) return {};
        auto ek = m_api.class_get_element_class(class_of(array));
        if (!ek || !m_api.class_is_valuetype(ek)) return {};
        auto stride = m_api.class_array_element_size(ek);  // takes the element class, not the array class
        auto n = m_api.array_length((void*)array);
        if (!n || n > 4096 || stride < 8 || stride > 1024 || n > (UINTPTR_MAX - array - 4 * P) / stride) return {};
        auto hash = field_named(ek, "hashCode"), val = field_named(ek, "value"), key = field_named(ek, "key");
        auto fits = [&](const Field& f, size_t bytes) {
            return !f.is_static && f.offset >= 2 * P && bytes && f.offset - 2 * P + bytes <= size_t(stride);
        };
        if (!hash || hash->tenum != 0x08 || !fits(*hash, 4) || !val || !reference_type(val->type) ||
            !fits(*val, P) || (map && (!key || !fits(*key, key->tenum == T_STRING ? P : kPrimSize(key->tenum))))) return {};
        Members out;
        std::unordered_set<std::string> unique;
        for (uint32_t i = 0; i < n; ++i) {
            auto base = array + 2 * P + size_t(i) * stride; // value-type field offsets include the boxed header
            if (val_at<int32_t>(base + hash->offset, -1) < 0) continue;
            auto item = ptr_at(base + val->offset);
            if (!item || !alive(item)) continue;
            std::string id;
            if (map) id = collection_key(*key, base + key->offset);
            else {
                auto cls = class_of(item);
                for (auto name : {"Id", "id", "ID", "_id", "<Id>k__BackingField"}) {
                    auto identity = field_named(cls, name);
                    if (!identity || identity->is_static) continue;
                    id = collection_key(*identity, item + identity->offset);
                    break;
                }
            }
            if (id.empty()) continue;
            if (!unique.insert(id).second) return {};
            out.emplace_back((map ? "key:" : "id:") + id, item);
        }
        if (ptr_at(o + storage->offset) != array || mem::read<int32_t>(o + version->offset) != stamp) return {};
        return out;
    }

    json nested_values()
    {
        json out = json::array();
        if (!m_api.field_static_get_value || !m_api.array_length || !m_api.class_get_element_class || !m_api.class_get_type) return out;
        struct Node { uintptr_t obj; std::string path; int depth; };
        std::vector<Node> queue;
        std::unordered_set<uintptr_t> seen;
        auto enqueue = [&](uintptr_t obj, std::string path, int depth) {
            if (obj && depth <= 8 && queue.size() < 512 && seen.insert(obj).second)
                queue.push_back({obj, std::move(path), depth});
        };
        auto relevant = [](const std::string& name) {
            auto lower = util::lower(name);
            for (auto word : {"player","hero","world","state","party","character","stats","inventory","instance","session","manager","combat","roster"})
                if (lower.find(word) != std::string::npos) return true;
            return false;
        };
        auto start = GetTickCount64();
        int budget = 4096;
        for (auto i : image_order()) {
            if (engine_image(safe(m_api.image_get_name(m_images[i])))) continue;
            for (auto k : classes_of(m_images[i])) {
                if (queue.size() >= 96 || GetTickCount64() - start > 150) break;
                auto label = class_label(k);
                if ((!relevant(label) && label != "Globals" && label != "GM") || label.find_first_of("`+<") != std::string::npos) continue;
                auto ns = safe(m_api.class_get_namespace(k));
                for (auto& f : fields_of(k, false)) {
                    if (!f.is_static || (f.flags & FIELD_LITERAL) || !reference_type(f.type) || (!relevant(f.name) && f.name != "Core" && f.name != "<Core>k__BackingField")) continue;
                    uintptr_t o = 0;
                    if (guarded([&] { m_api.field_static_get_value(f.f, &o); }).ok)
                        enqueue(o, "static:" + (ns.empty() ? "" : ns + ".") + label + "::" + f.name, 1);
                }
            }
            if (queue.size() >= 96 || GetTickCount64() - start > 150) break;
        }
        for (size_t i = 0; i < queue.size() && budget > 0 && out.size() < 64 && GetTickCount64() - start < 500; ++i) {
            auto [o, path, depth] = queue[i];
            if (!alive(o)) continue;
            auto k = class_of(o);
            auto ns = safe(m_api.class_get_namespace(k)), label = safe(m_api.class_get_name(k));
            if (ns == "System.Collections.Generic" && (label == "Dictionary`2" || label == "HashSet`1")) {
                for (auto& [id, child] : keyed_objects(o)) {
                    if (--budget <= 0 || queue.size() >= 512) break;
                    enqueue(child, path + "[" + id + "]", depth + 1);
                }
                continue;
            }
            if (label.ends_with("[]") || (ns == "System.Collections.Generic" && label == "List`1")) {
                auto array = o;
                uint32_t count = 32;
                if (!label.ends_with("[]")) {
                    auto items = field_named(k, "_items"), size = field_named(k, "_size");
                    if (!items || items->is_static || items->tenum != T_SZARRAY || !size || size->is_static || size->tenum != 8) continue;
                    array = ptr_at(o + items->offset);
                    auto n = val_at<int32_t>(o + size->offset, -1);
                    if (!array || n <= 0) continue;
                    count = std::min(count, uint32_t(n));
                }
                auto element = m_api.class_get_element_class(class_of(array));
                if (!element || !reference_type(m_api.class_get_type(element))) continue;
                count = std::min(count, m_api.array_length((void*)array));
                for (uint32_t j = 0; j < count; ++j)
                    enqueue(ptr_at(array + (4 + j) * P), path + "[" + std::to_string(j) + "]", depth + 1);
                continue;
            }
            if (ns.starts_with("System") || ns.starts_with("UnityEngine") || label.find('`') != std::string::npos) continue;
            for (auto& f : fields_of(k)) {
                if (--budget <= 0 || out.size() >= 64) break;
                if (f.is_static) continue;
                if (reference_type(f.type) && relevant(f.name)) {
                    enqueue(ptr_at(o + f.offset), path + "." + f.name, depth + 1);
                    continue;
                }
                if (depth < 2 || !kPrimSize(f.tenum) || (f.flags & FIELD_INITONLY)) continue;
                auto lower = util::lower(f.name);
                bool hit = lower == "hp" || lower == "mp";
                for (auto word : {"health","stamina","mana","energy","currenthp","maxhp","gold","coins","speed","damage","armor","shield","ammo"})
                    if (lower.find(word) != std::string::npos) hit = true;
                if (!hit) continue;
                json ref = {{"ns",ns},{"class",class_label(k)},{"field",f.name},{"instance",path},{"type",f.type_name}};
                if (instance_for(ref, k) != o || !value_of(f.type, o + f.offset).is_number()) continue;
                out.push_back({{"category","nested"},{"owner",path.substr(path.find("::")+2)},{"member",f.name},
                    {"label",f.name},{"type",f.type_name},{"kind","field"},{"action",false},{"score",100},
                    {"classId",cls_id(k)},{"live",true},{"ref",ref},{"usable",true},{"reason",""},{"target",obj_title(o)}});
            }
        }
        return out;
    }

    uintptr_t instance_for(const json& ref, void* k)
    {
        if (ref.contains("address")) return (uintptr_t)jnum(ref, "address", 0);
        const auto selector = ref.value("instance", "first");
        uintptr_t o = 0;
        if (selector.starts_with("named:")) {
            for (auto x : instances(k, 1024, true)) {
                if (obj_name((void*)x) != selector.substr(6)) continue;
                if (o) return 0;
                o = x;
            }
        } else if (selector.starts_with("static:")) {
            auto name = selector.substr(7);
            auto sep = name.find("::");
            auto root = k;
            if (sep != std::string::npos) {
                auto type = name.substr(0, sep);
                // Outer.Inner looks like Namespace.Class, so try each split from the right.
                root = nullptr;
                for (auto dot = type.rfind('.'); !root && dot != std::string::npos; dot = dot ? type.rfind('.', dot - 1) : std::string::npos)
                    root = find_class({ { "ns", type.substr(0, dot) }, { "class", type.substr(dot + 1) } });
                if (!root) root = find_class({ { "ns", "" }, { "class", type } });
                name.erase(0, sep + 2);
            }
            if (!root) return 0;
            size_t start = 0;
            for (int depth = 0; ; ++depth) {
                if (depth >= 12) return 0;
                auto end = name.find('.', start);
                CollectionStep step;
                if (!step.parse(name.substr(start, end - start))) return 0;
                void* type = nullptr;
                if (auto f = field_named(root, step.member)) {
                    if (f->is_static != (depth == 0) || !reference_type(f->type)) return 0;
                    type = f->type;
                    if (f->is_static) {
                        uintptr_t value = 0;
                        if (!m_api.field_static_get_value || !guarded([&] { m_api.field_static_get_value(f->f, &value); }).ok) return 0;
                        o = value;
                    } else {
                        o = val_at<uintptr_t>(o + f->offset);
                    }
                } else {
                    auto prop = prop_named(root, step.member);
                    if (!prop || !prop->get || prop->is_static != (depth == 0) ||
                        m_api.method_get_param_count(prop->get) || !reference_type(prop->type)) return 0;
                    type = prop->type;
                    o = (uintptr_t)invoke(prop->get, (void*)o, nullptr);
                }
                if (!o || !alive(o)) return 0;
                root = class_of(o);
                if (!step.selector.empty()) {
                    uintptr_t selected = 0;
                    for (const auto& [id, item] : keyed_objects(o))
                        if (id == step.selector) { selected = item; break; }
                    if (!selected || !alive(selected)) return 0;
                    o = selected;
                    root = class_of(o);
                } else if (step.index >= 0) {
                    if (m_api.type_get_type(type) == T_SZARRAY) {
                        if (!m_api.class_get_element_class || !m_api.class_get_type || !m_api.array_length) return 0;
                        auto element = m_api.class_get_element_class(root);
                        if (!element || !reference_type(m_api.class_get_type(element)) ||
                            (uint32_t)step.index >= m_api.array_length((void*)o)) return 0;
                        o = val_at<uintptr_t>(o + 4 * P + size_t(step.index) * P);
                    } else {
                        auto item = find_method(root, "get_Item", 1);
                        if (!item || is_static(item) || !m_api.method_get_param ||
                            m_api.type_get_type(m_api.method_get_param(item, 0)) != 0x08 ||
                            !reference_type(m_api.method_get_return_type(item))) return 0;
                        o = (uintptr_t)invoke_args(item, (void*)o, json::array({step.index}));
                    }
                    if (!o || !alive(o)) return 0;
                    root = class_of(o);
                }
                if (end == std::string::npos) break;
                start = end + 1;
            }
            if (!is_a(root, k)) return 0;
        } else if (selector == "first" || selector.empty()) {
            o = find_instance(k, true);
        }
        return o && (!ref.contains("_seerOwner") || ref.at("_seerOwner") == obj_id(o)) ? o : 0;
    }

    // Static fields in the game's own classes that hold an object, by the field's class.
    // Built once: the game's classes do not change while it runs.
    std::unordered_map<void*, std::vector<void*>> m_holders;
    bool m_holders_built = false;

    void build_holders()
    {
        if (m_holders_built) return;
        m_holders_built = true;
        size_t n = 0;
        for (size_t i : image_order()) {
            if (engine_image(safe(m_api.image_get_name(m_images[i])))) continue;
            for (void* c : classes_of(m_images[i])) {
                if (++n > 20000) return;
                if (safe(m_api.class_get_name(c)).find('`') != std::string::npos) continue;  // open generics have no static storage
                void* it = nullptr;
                while (void* f = m_api.class_get_fields(c, &it)) {
                    int fl = m_api.field_get_flags(f);
                    if (!(fl & FIELD_STATIC) || (fl & FIELD_LITERAL)) continue;
                    void* t = m_api.field_get_type(f);
                    if (m_api.type_get_type(t) != T_CLASS || !m_api.class_from_type) continue;
                    if (void* fk = m_api.class_from_type(t)) m_holders[fk].push_back(f);
                }
            }
        }
    }

    // The object in a static field, if it is a live k.
    uintptr_t static_object(void* f, void* k)
    {
        uintptr_t v = 0;
        if (!m_api.field_static_get_value || !guarded([&] { m_api.field_static_get_value(f, &v); }).ok || !v) return 0;
        void* vk = nullptr;
        if (!guarded([&] { vk = m_api.object_get_class((void*)v); }).ok || !vk || !is_a(vk, k)) return 0;
        return alive(v) ? v : 0;
    }

    // A destroyed Unity object stays in memory until collected. Its native pointer is then null.
    bool alive(uintptr_t o)
    {
        void* uo = unity_class("Object");
        void* k = nullptr;
        if (!uo || !guarded([&] { k = m_api.object_get_class((void*)o); }).ok || !k || !is_a(k, uo)) return true;
        return ptr_at(o + 2 * P) != 0;  // UnityEngine.Object.m_CachedPtr
    }

    // Where a game keeps its one live object of a class: a singleton field or property
    // on the class or its bases, Unity's object list, or a static field in another game class.
    uintptr_t find_instance(void* k, bool use_cache)
    {
        if (use_cache)
            if (uintptr_t o = cached_instance(k)) return o;
        uintptr_t hit = 0;
        void* source = nullptr;
        bool from_getter = false;  // only the getter knows when it changes, so ask it every time
        // Could a field or property of type t hold a k?
        auto may_hold = [&](void* t) {
            if (!t || m_api.type_get_type(t) != T_CLASS || !m_api.class_from_type) return false;
            void* fk = m_api.class_from_type(t);
            return fk && is_a(k, fk);
        };
        for (auto& f : fields_of(k))
            if (f.is_static && !(f.flags & FIELD_LITERAL) && may_hold(f.type) && (hit = static_object(f.f, k))) {
                source = f.f;
                break;
            }
        if (!hit)
            for (auto& p : props_of(k, false))
                if (p.is_static && p.get && may_hold(p.type)) {
                    try {
                        if (void* r = invoke(p.get, nullptr, nullptr)) {
                            void* rk = m_api.object_get_class(r);
                            if (rk && is_a(rk, k) && alive((uintptr_t)r)) { hit = (uintptr_t)r; from_getter = true; break; }
                        }
                    } catch (const std::exception&) {}
                }
        if (!hit && is_a(k, unity_class("Object"))) {
            try {
                auto list = instances(k, 1);
                if (!list.empty()) hit = list[0];
            } catch (const std::exception&) {}
        }
        if (!hit) {
            build_holders();
            for (void* c = k; c && !hit; c = m_api.class_get_parent(c))
                if (auto it = m_holders.find(c); it != m_holders.end())
                    for (void* f : it->second)
                        if ((hit = static_object(f, k))) { source = f; break; }
        }
        if (hit && !from_getter) m_inst_cache[k] = { hit, source };
        return hit;
    }

    void bind(const std::string& name, const json& b)
    {
        targets::Target t;
        t.name = name;
        t.section = "unity";
        t.module = "GameAssembly.dll";
        void* k = find_class(b);
        if (!k) {
            t.reason = "class " + b.value("class", "") + " not found";
            targets::report(t);
            return;
        }
        json entry = b;
        std::string kind = b.contains("field") ? "field" : b.contains("property") ? "property" : "method";
        std::string want = b.value(kind, "");
        std::vector<std::string> names;
        std::optional<Field> hitf;
        std::optional<Prop> hitp;
        void* hitm = nullptr;
        auto lookup = [&](const std::string& n) {
            if (kind == "field") hitf = field_named(k, n);
            else if (kind == "property") hitp = prop_named(k, n);
            else hitm = find_method(k, n, b.contains("params") ? b.value("params", 0) : -1, b.value("signature", json()));
        };
        lookup(want);
        const auto expected = b.value("type", "");
        if (!expected.empty() && ((hitf && hitf->type_name != expected && prim_name(*hitf) != expected) ||
                                  (hitp && friendly(hitp->type) != expected))) {
            t.reason = "Type mismatch for " + want;
            targets::report(t);
            return;
        }
        if (kind == "field") {
            for (auto& f : fields_of(k))
                if (b.value("type", "").empty() || f.type_name == b.value("type", "") || prim_name(f) == b.value("type", "")) names.push_back(f.name);
        } else if (kind == "property") {
            for (auto& p : props_of(k, false)) if (expected.empty() || friendly(p.type) == expected) names.push_back(p.name);
        } else {
            for (void* m : methods_of(k)) names.push_back(safe(m_api.method_get_name(m)));
        }
        if (hitf || hitp || hitm) {
            t.status = targets::Status::Ok;
            t.via = "il2cpp metadata";
        } else if (std::string guess = closest(want, names); !guess.empty()) {
            t.status = targets::Status::Pending;  // a similar name is one clue, so the user decides
            t.reason = "renamed: " + want + " -> " + guess;
            t.via = "closest name";
            entry[kind] = guess;
            lookup(guess);
            if (!hitf && !hitp && !hitm) {
                t.status = targets::Status::Broken;
                t.reason = "No compatible signature for " + want;
                targets::report(t);
                return;
            }
            targets::Candidate c;
            c.note = t.reason;
            c.votes = 1;
            c.strong = true;
            c.entry = entry;
            t.candidates.push_back(c);
        } else {
            t.reason = want + " not found on " + full_name(k);
        }
        auto base = scan::module("GameAssembly.dll");
        if (hitf) {
            t.extra = { { "offset", util::hex(hitf->offset) }, { "type", hitf->type_name }, { "static", hitf->is_static } };
            t.rva = static_cast<uint32_t>(hitf->offset);
        }
        if (hitp) t.extra = { { "type", friendly(hitp->type) }, { "static", hitp->is_static } };
        if (hitm) {
            uintptr_t code = ptr_at((uintptr_t)hitm);
            t.address = code;
            t.rva = base && code > base->base ? static_cast<uint32_t>(code - base->base) : 0;
            t.extra = { { "params", m_api.method_get_param_count(hitm) } };
        }
        if (t.status != targets::Status::Pending && (hitf || hitp || hitm)) t.extra["entry"] = entry;
        targets::report(t);
    }

    static std::string prim_name(const Field& f)
    {
        auto it = kPrim.find(f.tenum);
        return it == kPrim.end() ? "" : it->second;
    }
};

}

std::unique_ptr<Engine> make_unity_il2cpp(void* mod) { return std::make_unique<Il2cppEngine>(static_cast<HMODULE>(mod)); }

}
