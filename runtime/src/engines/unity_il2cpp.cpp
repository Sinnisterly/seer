// Unity IL2CPP explorer. Uses the il2cpp_* exports of GameAssembly.dll for
// metadata (assemblies, classes, fields, methods) and reads values straight from
// memory. Calls into Unity's own API (finding live objects) are allowed by Unity
// only on the main thread, so those may be refused; metadata always works.
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "loathe/guard.hpp"
#include "loathe/log.hpp"
#include "loathe/files.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"

#include <windows.h>

#include <format>

#include <filesystem>

#include <map>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace loathe::engines {

namespace {

constexpr size_t P = sizeof(void*);
constexpr int FIELD_STATIC = 0x10, METHOD_STATIC = 0x10;

// Il2CppTypeEnum values we care about.
const std::map<int, std::string> kPrim = {
    { 0x02, "bool" }, { 0x03, "char" }, { 0x04, "int8" }, { 0x05, "uint8" }, { 0x06, "int16" }, { 0x07, "uint16" },
    { 0x08, "int32" }, { 0x09, "uint32" }, { 0x0A, "int64" }, { 0x0B, "uint64" }, { 0x0C, "float" }, { 0x0D, "double" },
};
constexpr int T_STRING = 0x0E, T_CLASS = 0x12, T_OBJECT = 0x1C, T_SZARRAY = 0x1D, T_GENERICINST = 0x15, T_VALUETYPE = 0x11;

struct Api
{
#define F(ret, name, ...) ret (*name)(__VA_ARGS__) = nullptr;
    F(void*, domain_get)
    F(void*, thread_attach, void*)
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
    F(void*, class_from_name, void*, const char*, const char*)
    F(void*, class_get_type, void*)
    F(void*, class_from_type, void*)
    F(const char*, field_get_name, void*)
    F(size_t, field_get_offset, void*)
    F(void*, field_get_type, void*)
    F(int, field_get_flags, void*)
    F(void, field_static_get_value, void*, void*)
    F(void, field_static_set_value, void*, void*)
    F(char*, type_get_name, void*)
    F(int, type_get_type, void*)
    F(void*, type_get_object, void*)
    F(const char*, method_get_name, void*)
    F(uint32_t, method_get_param_count, void*)
    F(void*, method_get_return_type, void*)
    F(uint32_t, method_get_flags, void*, uint32_t*)
    F(void*, runtime_invoke, void*, void*, void**, void**)
    F(void*, object_get_class, void*)
    F(void*, object_unbox, void*)
    F(void, free, void*)
#undef F
};

struct Field
{
    void* f = nullptr;
    std::string name, type;
    int tenum = 0;
    size_t offset = 0;
    bool is_static = false;
};

class Il2cppEngine : public Engine
{
public:
    explicit Il2cppEngine(HMODULE mod) : m_mod(mod)
    {
#define L(name) m_api.name = reinterpret_cast<decltype(m_api.name)>(GetProcAddress(mod, "il2cpp_" #name));
        L(domain_get) L(thread_attach) L(domain_get_assemblies) L(assembly_get_image) L(image_get_name)
        L(image_get_class_count) L(image_get_class) L(class_get_name) L(class_get_namespace) L(class_get_parent)
        L(class_get_fields) L(class_get_methods) L(class_from_name) L(class_get_type) L(class_from_type)
        L(field_get_name) L(field_get_offset) L(field_get_type) L(field_get_flags) L(field_static_get_value)
        L(field_static_set_value) L(type_get_name) L(type_get_type) L(type_get_object) L(method_get_name)
        L(method_get_param_count) L(method_get_return_type) L(method_get_flags) L(runtime_invoke)
        L(object_get_class) L(object_unbox) L(free)
#undef L
        m_ok = m_api.domain_get && m_api.thread_attach && m_api.domain_get_assemblies && m_api.class_get_fields &&
               m_api.field_get_offset && m_api.image_get_class && m_api.runtime_invoke;
        if (!m_ok) log::warn("Unity", "GameAssembly.dll is missing il2cpp exports, the explorer stays off");
    }

    std::string id() const override { return "unity"; }
    std::string label() const override { return "Unity (IL2CPP)"; }
    bool ready() const override { return m_ok && m_api.domain_get() != nullptr; }
    json info() const override { return { { "runtime", "il2cpp" }, { "assemblies", (int)m_images.size() } }; }

    // ---- bindings -----------------------------------------------------------

    void resolve_bindings() override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return;
        load_images();
        json sec = targets::section("unity");
        for (auto& [name, b] : sec.items())
            if (b.is_object()) bind(name, b);
    }

    json layout_dump() override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return json::object();
        json out = json::object();
        json sec = targets::section("unity");
        for (auto& [name, b] : sec.items()) {
            if (!b.is_object()) continue;
            std::string key = b.value("ns", "") + "." + b.value("class", "");
            if (out.contains(key)) continue;
            if (void* k = find_class(b)) {
                json fs = json::array();
                for (auto& f : fields_of(k)) fs.push_back({ { "name", f.name }, { "type", f.type }, { "offset", util::hex(f.offset) }, { "static", f.is_static } });
                out[key] = fs;
            }
        }
        return out;
    }

    // ---- explorer -----------------------------------------------------------

    json tree(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        load_images();
        std::string parent = a.value("parent", "");
        json nodes = json::array();
        if (parent.empty()) {
            for (size_t i = 0; i < m_images.size(); i++)
                nodes.push_back(node("asm:" + std::to_string(i), m_api.image_get_name(m_images[i]), "assembly", (int)m_api.image_get_class_count(m_images[i])));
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
                if (safe(m_api.class_get_namespace(k)) == want) nodes.push_back(node(cls_id(k), m_api.class_get_name(k), "class", 0));
        }
        return { { "nodes", nodes } };
    }

    json inspect(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        std::string id = a.value("id", "");
        if (void* k = cls_from_id(id)) {
            json statics = json::array(), inst = json::array();
            for (auto& f : fields_of(k)) {
                if (f.is_static) {
                    json r = member(f.name, f.type, static_value(f), "field", !prim(f).empty());
                    statics.push_back(r);
                } else {
                    json r = member(f.name, f.type, nullptr);
                    r["offset"] = util::hex(f.offset);
                    inst.push_back(r);
                }
            }
            json methods = json::array();
            methods.push_back(member("__instances", "find live objects", nullptr, "method", true));
            for (void* m : methods_of(k)) methods.push_back(method_row(m));
            return { { "title", full_name(k) }, { "type", "class" }, { "address", util::hex((uintptr_t)k) },
                     { "sections", json::array({ section("Static fields", statics), section("Instance fields", inst), section("Methods", methods) }) } };
        }
        if (uintptr_t o = obj_from_id(id)) {
            void* k = nullptr;
            if (!guarded([&] { k = m_api.object_get_class((void*)o); }).ok || !k) throw std::runtime_error("this object is gone");
            json rows = json::array();
            for (auto& f : fields_of(k)) {
                if (f.is_static) continue;
                json r = member(f.name, f.type, instance_value(o, f), "field", !prim(f).empty());
                r["offset"] = util::hex(f.offset);
                r["address"] = util::hex(o + f.offset);
                rows.push_back(r);
            }
            json methods = json::array();
            for (void* m : methods_of(k)) methods.push_back(method_row(m));
            return { { "title", full_name(k) }, { "type", full_name(k) }, { "address", util::hex(o) },
                     { "sections", json::array({ section("Fields", rows), section("Methods", methods) }) } };
        }
        throw std::runtime_error("pick a class or object");
    }

    json set(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        std::string id = a.value("id", ""), name = a.value("member", "");
        json v = a.value("value", json());
        void* k = cls_from_id(id);
        uintptr_t o = obj_from_id(id);
        if (o) guarded([&] { k = m_api.object_get_class((void*)o); });
        if (!k) throw std::runtime_error("pick a class or object");
        for (auto& f : fields_of(k)) {
            if (f.name != name) continue;
            if (prim(f).empty()) throw std::runtime_error(f.type + " can not be edited here");
            if (f.is_static) {
                uint64_t buf = 0;
                if (!write_typed((uintptr_t)&buf, prim(f), v)) throw std::runtime_error("bad value");
                if (!guarded([&] { m_api.field_static_set_value(f.f, &buf); }).ok) throw std::runtime_error("write failed");
                return { { "value", static_value(f) } };
            }
            if (!o || !write_typed(o + f.offset, prim(f), v)) throw std::runtime_error("write failed");
            return { { "value", instance_value(o, f) } };
        }
        throw std::runtime_error("no such field");
    }

    json invoke(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        std::string id = a.value("id", ""), name = a.value("member", "");
        void* k = cls_from_id(id);
        uintptr_t o = obj_from_id(id);
        if (o) guarded([&] { k = m_api.object_get_class((void*)o); });
        if (!k) throw std::runtime_error("pick a class or object");
        if (name == "__instances") {
            json list = json::array();
            for (uintptr_t x : instances(k, 200)) list.push_back({ { "id", obj_id(x) }, { "name", full_name(k) + " @ " + util::hex(x) } });
            return { { "result", list } };
        }
        for (void* m : methods_of(k)) {
            if (safe(m_api.method_get_name(m)) != name || m_api.method_get_param_count(m) != 0) continue;
            return { { "result", call(m, is_static(m) ? 0 : o) } };
        }
        throw std::runtime_error("no method with that name and no parameters");
    }

    json classes(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        load_images();
        std::string f = util::lower(a.value("filter", ""));
        json out = json::array();
        for (void* img : m_images)
            for (void* k : classes_of(img)) {
                std::string n = m_api.class_get_name(k);
                if (!f.empty() && util::lower(n).find(f) == std::string::npos) continue;
                out.push_back({ { "id", cls_id(k) }, { "name", n }, { "ns", safe(m_api.class_get_namespace(k)) }, { "assembly", m_api.image_get_name(img) } });
                if (out.size() >= 500) return { { "classes", out } };
            }
        return { { "classes", out } };
    }

    json class_info(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need();
        void* k = cls_from_id(a.value("id", ""));
        if (!k) throw std::runtime_error("pick a class");
        json fields = json::array(), methods = json::array(), base = json::array();
        for (auto& f : fields_of(k)) fields.push_back({ { "name", f.name }, { "type", f.type }, { "offset", util::hex(f.offset) }, { "static", f.is_static } });
        for (void* m : methods_of(k)) methods.push_back(method_row(m));
        for (void* p = m_api.class_get_parent(k); p; p = m_api.class_get_parent(p)) base.push_back(full_name(p));
        return { { "name", full_name(k) }, { "base", base }, { "fields", fields }, { "methods", methods } };
    }

    // ---- dumper ---------------------------------------------------------------
    // dump.cs in the usual Il2CppDumper shape: namespaces, classes, fields with
    // offsets, methods with RVAs. methods.csv is the same list for scripts.
    json dump(const std::filesystem::path& dir) override
    {
        std::lock_guard lock(m_mutex);
        if (!m_ok || !attach()) return { { "files", json::array() }, { "notes", { "IL2CPP is not ready, so only the metadata file and native dump ran" } } };
        load_images();
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path root = dir / L"il2cpp";
        fs::create_directories(root, ec);
        HMODULE ga = GetModuleHandleW(L"GameAssembly.dll");
        uintptr_t gbase = reinterpret_cast<uintptr_t>(ga);
        std::string cs = "// Dumped by Seer (loathe-boilerplate). Offsets and RVAs are for this game build only.\n"
                         "// RVA is from GameAssembly.dll.\n\n";
        std::string csv = "assembly,namespace,class,method,rva,params,static\n";
        size_t n_cls = 0, n_m = 0;
        for (void* img : m_images) {
            std::string aname = safe(m_api.image_get_name(img));
            cs += "// Assembly: " + aname + "\n";
            for (void* k : classes_of(img)) {
                std::string ns = safe(m_api.class_get_namespace(k)), cn = safe(m_api.class_get_name(k));
                void* parent = m_api.class_get_parent(k);
                cs += "// Namespace: " + ns + "\nclass " + cn;
                if (parent) cs += " : " + safe(m_api.class_get_name(parent));
                cs += "\n{\n";
                for (auto& f : fields_of(k))
                    cs += std::format("    {}{} {}; // 0x{:X}\n", f.is_static ? "static " : "", f.type, f.name, f.offset);
                for (void* m : methods_of(k)) {
                    uintptr_t code = ptr_at((uintptr_t)m);
                    std::string mn = safe(m_api.method_get_name(m));
                    uint32_t pc = m_api.method_get_param_count(m);
                    std::string rva = code && gbase && code > gbase ? util::hex(code - gbase) : "";
                    cs += std::format("    // RVA: {} \n    {}{} {}({} params);\n", rva.empty() ? "none" : rva, is_static(m) ? "static " : "",
                                      type_name(m_api.method_get_return_type(m)), mn, pc);
                    csv += std::format("{},{},{},{},{},{},{}\n", aname, ns, cn, mn, rva, pc, is_static(m) ? 1 : 0);
                    n_m++;
                }
                cs += "}\n\n";
                n_cls++;
            }
        }
        json out_files = json::array();
        if (files::write_atomic(root / L"dump.cs", cs)) out_files.push_back("il2cpp/dump.cs");
        if (files::write_atomic(root / L"methods.csv", csv)) out_files.push_back("il2cpp/methods.csv");
        return { { "files", out_files }, { "notes", { std::format("{} assemblies, {} classes, {} methods", m_images.size(), n_cls, n_m) } } };
    }

    // ---- user features ------------------------------------------------------
    // ref: {"engine":"unity","class":"PlayerHealth","ns":"","field":"current","instance":"static|first"}
    //  or: {"engine":"unity","binding":"Player.Health"} to use the entry from mod_offsets.json

    json read_ref(const json& r) override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return nullptr;
        json ref = expand(r);
        auto f = field_for(ref);
        if (!f || prim(*f).empty()) return nullptr;
        if (f->is_static) return static_value(*f);
        uintptr_t o = instance_for(ref);
        return o ? instance_value(o, *f) : json();
    }

    bool write_ref(const json& r, const json& v) override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return false;
        json ref = expand(r);
        auto f = field_for(ref);
        if (!f || prim(*f).empty()) return false;
        if (f->is_static) {
            uint64_t buf = 0;
            return write_typed((uintptr_t)&buf, prim(*f), v) && guarded([&] { m_api.field_static_set_value(f->f, &buf); }).ok;
        }
        uintptr_t o = instance_for(ref);
        return o && write_typed(o + f->offset, prim(*f), v);
    }

    json call_ref(const json& r, const json&) override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return nullptr;
        json ref = expand(r);
        void* m = method_for(ref);
        if (!m) return nullptr;
        return call(m, is_static(m) ? 0 : instance_for(ref));
    }

    bool skip_method(const json& r, bool on) override
    {
        std::lock_guard lock(m_mutex);
        if (!attach()) return false;
        json ref = expand(r);
        void* m = method_for(ref);
        if (!m) return false;
        uintptr_t code = ptr_at((uintptr_t)m);  // MethodInfo::methodPointer
        if (!code) return false;
        auto& patch = m_skips[code];
        if (!on) return !patch.applied() || patch.restore();
        if (patch.applied()) return true;
        int rt = 0;
        guarded([&] { rt = m_api.type_get_type(m_api.method_get_return_type(m)); });
        std::vector<uint8_t> bytes = rt == 0x01 ? std::vector<uint8_t>{ 0xC3 } : std::vector<uint8_t>{ 0x31, 0xC0, 0xC3 };  // ret / xor eax,eax; ret
        patch = mem::Patch(code, bytes);
        return patch.apply();
    }

private:
    HMODULE m_mod;
    Api m_api;
    bool m_ok = false;
    std::recursive_mutex m_mutex;
    std::vector<void*> m_images;
    std::unordered_map<uintptr_t, mem::Patch> m_skips;
    std::unordered_map<std::string, uintptr_t> m_inst_cache;

    static std::string safe(const char* s) { return s ? s : ""; }

    bool attach()
    {
        if (!m_ok) return false;
        thread_local bool attached = false;
        if (attached) return true;
        void* d = m_api.domain_get();
        if (!d) return false;
        attached = guarded([&] { m_api.thread_attach(d); }).ok;
        return attached;
    }

    void need()
    {
        if (!attach()) throw std::runtime_error("IL2CPP is not ready yet");
    }

    void load_images()
    {
        if (!m_images.empty()) return;
        size_t n = 0;
        void** asms = m_api.domain_get_assemblies(m_api.domain_get(), &n);
        for (size_t i = 0; asms && i < n; i++)
            if (void* img = m_api.assembly_get_image(asms[i])) m_images.push_back(img);
    }

    std::vector<void*> classes_of(void* img)
    {
        std::vector<void*> out;
        size_t n = m_api.image_get_class_count(img);
        for (size_t i = 0; i < n; i++)
            if (void* k = m_api.image_get_class(img, i)) out.push_back(k);
        return out;
    }

    std::string full_name(void* k)
    {
        std::string ns = safe(m_api.class_get_namespace(k));
        return ns.empty() ? safe(m_api.class_get_name(k)) : ns + "." + safe(m_api.class_get_name(k));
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
        char* n = m_api.type_get_name ? m_api.type_get_name(t) : nullptr;
        std::string s = safe(n);
        if (n && m_api.free) m_api.free(n);
        return s;
    }

    std::vector<Field> fields_of(void* k)
    {
        std::vector<Field> out;
        for (void* c = k; c; c = m_api.class_get_parent(c)) {
            void* it = nullptr;
            while (void* f = m_api.class_get_fields(c, &it)) {
                Field x;
                x.f = f;
                x.name = safe(m_api.field_get_name(f));
                void* t = m_api.field_get_type(f);
                x.type = type_name(t);
                x.tenum = m_api.type_get_type(t);
                x.offset = m_api.field_get_offset(f);
                x.is_static = (m_api.field_get_flags(f) & FIELD_STATIC) != 0;
                out.push_back(x);
            }
        }
        return out;
    }

    std::vector<void*> methods_of(void* k)
    {
        std::vector<void*> out;
        void* it = nullptr;
        while (void* m = m_api.class_get_methods(k, &it)) out.push_back(m);
        return out;
    }

    bool is_static(void* m)
    {
        uint32_t iflags = 0;
        return (m_api.method_get_flags(m, &iflags) & METHOD_STATIC) != 0;
    }

    json method_row(void* m)
    {
        uint32_t pc = m_api.method_get_param_count(m);
        json r = member(safe(m_api.method_get_name(m)), type_name(m_api.method_get_return_type(m)), nullptr, "method", pc == 0);
        r["params"] = pc;
        r["static"] = is_static(m);
        r["address"] = util::hex(ptr_at((uintptr_t)m));
        return r;
    }

    static std::string prim(const Field& f)
    {
        auto it = kPrim.find(f.tenum);
        return it == kPrim.end() ? "" : it->second;
    }

    json managed_string(uintptr_t s)
    {
        if (!s) return nullptr;
        int32_t len = val_at<int32_t>(s + 2 * P, -1);
        if (len < 0 || len > 4096) return nullptr;
        std::wstring w(len, L'\0');
        if (len && !mem::read(s + 2 * P + 4, w.data(), len * 2)) return nullptr;
        return util::narrow(w);
    }

    json value_at(uintptr_t at, const Field& f)
    {
        if (auto p = prim(f); !p.empty()) return read_typed(at, p);
        if (f.tenum == T_STRING) return managed_string(ptr_at(at));
        if (f.tenum == T_CLASS || f.tenum == T_OBJECT || f.tenum == T_GENERICINST || f.tenum == T_SZARRAY) {
            uintptr_t v = ptr_at(at);
            return v ? json(obj_id(v)) : json();
        }
        return "@" + util::hex(at);
    }

    json static_value(const Field& f)
    {
        alignas(16) uint8_t buf[64] = {};
        if (f.tenum == T_VALUETYPE) return "(struct)";
        if (!guarded([&] { m_api.field_static_get_value(f.f, buf); }).ok) return nullptr;
        return value_at((uintptr_t)buf, f);
    }

    json instance_value(uintptr_t o, const Field& f) { return value_at(o + f.offset, f); }

    json call(void* m, uintptr_t obj)
    {
        void* exc = nullptr;
        void* ret = nullptr;
        auto g = guarded([&] { ret = m_api.runtime_invoke(m, (void*)obj, nullptr, &exc); });
        if (!g.ok) throw std::runtime_error("the call crashed: " + exception_name(g.code));
        if (exc) throw std::runtime_error("the method threw a managed exception (Unity API calls need the main thread)");
        if (!ret) return nullptr;
        void* rk = m_api.object_get_class(ret);
        std::string rn = rk ? full_name(rk) : "";
        static const std::map<std::string, std::string> boxed = {
            { "System.Int32", "int32" }, { "System.Single", "float" }, { "System.Boolean", "bool" }, { "System.Double", "double" },
            { "System.Int64", "int64" }, { "System.UInt32", "uint32" }, { "System.Byte", "uint8" },
        };
        if (auto it = boxed.find(rn); it != boxed.end()) return read_typed((uintptr_t)m_api.object_unbox(ret), it->second);
        if (rn == "System.String") return managed_string((uintptr_t)ret);
        return obj_id((uintptr_t)ret);
    }

    // UnityEngine.Object.FindObjectsOfType(Type). Unity may refuse off the main thread.
    std::vector<uintptr_t> instances(void* k, size_t limit)
    {
        std::vector<uintptr_t> out;
        void* uo = nullptr;
        for (void* img : m_images)
            if (safe(m_api.image_get_name(img)).find("UnityEngine.CoreModule") != std::string::npos)
                uo = m_api.class_from_name(img, "UnityEngine", "Object");
        if (!uo) throw std::runtime_error("UnityEngine.CoreModule not found");
        void* find = nullptr;
        for (void* m : methods_of(uo))
            if (safe(m_api.method_get_name(m)) == "FindObjectsOfType" && m_api.method_get_param_count(m) == 1) find = m;
        if (!find) throw std::runtime_error("FindObjectsOfType not found");
        void* type_obj = m_api.type_get_object(m_api.class_get_type(k));
        void* args[1] = { type_obj };
        void* exc = nullptr;
        void* arr = nullptr;
        auto g = guarded([&] { arr = m_api.runtime_invoke(find, nullptr, args, &exc); });
        if (!g.ok) throw std::runtime_error("FindObjectsOfType crashed");
        if (exc) throw std::runtime_error("Unity refused: it only allows this on the main thread");
        if (!arr) return out;
        uintptr_t a = (uintptr_t)arr;
        size_t n = static_cast<size_t>(val_at<uintptr_t>(a + 3 * P));  // klass, monitor, bounds, max_length
        for (size_t i = 0; i < n && i < limit; i++)
            if (uintptr_t o = ptr_at(a + 4 * P + i * P)) out.push_back(o);
        return out;
    }

    static json expand(const json& ref) { return expand_binding(ref, "unity"); }

    void* find_class(const json& b)
    {
        load_images();
        std::string asmn = b.value("assembly", ""), ns = b.value("ns", ""), cn = b.value("class", "");
        for (void* img : m_images) {
            std::string in = safe(m_api.image_get_name(img));
            if (!asmn.empty() && in != asmn && in != asmn + ".dll") continue;
            if (void* k = m_api.class_from_name(img, ns.c_str(), cn.c_str())) return k;
        }
        return nullptr;
    }

    std::optional<Field> field_for(const json& ref)
    {
        void* k = find_class(ref);
        if (!k) return std::nullopt;
        for (auto& f : fields_of(k))
            if (f.name == ref.value("field", "")) return f;
        return std::nullopt;
    }

    void* method_for(const json& ref)
    {
        void* k = find_class(ref);
        if (!k) return nullptr;
        for (void* m : methods_of(k))
            if (safe(m_api.method_get_name(m)) == ref.value("method", "") &&
                (!ref.contains("params") || (int)m_api.method_get_param_count(m) == ref.value("params", 0)))
                return m;
        return nullptr;
    }

    uintptr_t instance_for(const json& ref)
    {
        if (ref.contains("address")) return (uintptr_t)jnum(ref, "address", 0);
        void* k = find_class(ref);
        if (!k) return 0;
        std::string key = full_name(k);
        if (auto it = m_inst_cache.find(key); it != m_inst_cache.end()) {
            void* kk = nullptr;
            if (guarded([&] { kk = m_api.object_get_class((void*)it->second); }).ok && kk == k) return it->second;
            m_inst_cache.erase(it);
        }
        try {
            auto list = instances(k, 1);
            if (list.empty()) return 0;
            m_inst_cache[key] = list[0];
            return list[0];
        } catch (const std::exception&) {
            return 0;
        }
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
        bool is_field = b.contains("field");
        std::string want = b.value(is_field ? "field" : "method", "");
        std::vector<std::string> names;
        std::optional<Field> hitf;
        void* hitm = nullptr;
        if (is_field) {
            for (auto& f : fields_of(k)) {
                if (f.name == want) hitf = f;
                if (b.value("type", "").empty() || prim(f) == b.value("type", "") || f.type == b.value("type", "")) names.push_back(f.name);
            }
        } else {
            for (void* m : methods_of(k)) {
                std::string n = safe(m_api.method_get_name(m));
                if (n == want) hitm = m;
                names.push_back(n);
            }
        }
        if (hitf || hitm) {
            t.status = targets::Status::Ok;
            t.via = "il2cpp metadata";
        } else if (std::string guess = closest(want, names); !guess.empty()) {
            t.status = targets::policy() == targets::Policy::Auto ? targets::Status::Healed : targets::Status::Pending;
            t.reason = "renamed: " + want + " -> " + guess;
            t.via = "closest name";
            entry[is_field ? "field" : "method"] = guess;
            json tmp = entry;
            if (is_field) hitf = field_for(tmp);
            else hitm = method_for(tmp);
            targets::Candidate c;
            c.note = t.reason;
            c.votes = 1;
            c.strong = true;
            t.candidates.push_back(c);
        } else {
            t.reason = want + " not found on " + full_name(k);
        }
        auto base = scan::module("GameAssembly.dll");
        if (hitf) {
            t.extra = { { "offset", util::hex(hitf->offset) }, { "type", hitf->type }, { "static", hitf->is_static } };
            t.rva = static_cast<uint32_t>(hitf->offset);
        }
        if (hitm) {
            uintptr_t code = ptr_at((uintptr_t)hitm);
            t.address = code;
            t.rva = base && code > base->base ? static_cast<uint32_t>(code - base->base) : 0;
            t.extra = { { "params", m_api.method_get_param_count(hitm) } };
        }
        if (t.status != targets::Status::Pending && (hitf || hitm)) t.extra["entry"] = entry;
        targets::report(t);
    }
};

}

std::unique_ptr<Engine> make_unity_il2cpp(void* mod) { return std::make_unique<Il2cppEngine>(static_cast<HMODULE>(mod)); }

}
