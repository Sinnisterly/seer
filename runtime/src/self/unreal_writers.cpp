#include "self/unreal_writers.hpp"
#include "engines/unreal_sdk.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace loathe::self {
namespace {
namespace sdk = loathe::engines::unreal_sdk;
using std::int64_t;

constexpr int64_t kMaxStruct = 16 * 1024 * 1024, kMaxParams = 0xFFFF;

// Only what the formats need: the whole types::Type of 50,000 types would be several times larger.
struct CType
{
    std::string kind, ref;  // the engine's property class, and the struct, enum or class it names
    int64_t size = 0;
    std::vector<CType> args;
};
struct Member
{
    std::string name, engine, text;  // text: the type as the game writes it
    CType type;
    int64_t offset = -1, size = 0, count = 1, byte = 0;
    uint32_t mask = 0;
    bool out = false, returns = false;
    std::string declared;  // the member the SDK declares for it, "" when it has none
    // A bool that is one bit of a byte it may share.
    bool bit() const { return type.kind == "BoolProperty" && mask && mask != 0xFF; }
};
struct Func
{
    std::string name, engine, ret, signature;
    std::vector<Member> params;
    std::vector<std::string> flags;
    int64_t rva = -1, params_size = -1;
    bool is_static = false;
};
struct Rec
{
    std::string kind, name, engine, module, path, base, underlying, id;
    int64_t size = -1, align = 0;
    std::vector<Member> fields;
    std::vector<Func> funcs;
    std::vector<std::pair<std::string, json>> values;
    // worked out in finish()
    int parent = -1;
    std::vector<bool> broken;  // fields that would make a type contain itself
    int64_t data_end = 0;      // where the reflected data ends

    bool is_enum() const { return kind == "enum"; }
    bool sized() const { return !is_enum() && size > 0 && size <= kMaxStruct; }
    int64_t full_size() const { return align > 1 && align <= 4096 ? (size + align - 1) / align * align : size; }
};

struct Cpp
{
    std::string text;
    int64_t size = 0;
    bool object = false;  // a class type, passed by const reference
};

std::string text_of(const json& o, const char* key)
{
    if (!o.is_object()) return {};
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}
int64_t number_of(const json& o, const char* key, int64_t fallback = -1)
{
    if (!o.is_object()) return fallback;
    const auto it = o.find(key);
    return it != o.end() && it->is_number_integer() ? it->get<int64_t>() : fallback;
}

CType ctype(const json& d, int64_t size, int depth = 0)
{
    CType t;
    t.kind = text_of(d, "property");
    t.size = number_of(d, "size", size);
    for (const char* key : { "struct", "enum", "class" })
        if (auto v = text_of(d, key); !v.empty()) { t.ref = v; break; }
    if (depth < 8 && d.is_object())
        for (const char* key : { "inner", "key", "value" })
            if (auto it = d.find(key); it != d.end()) t.args.push_back(ctype(*it, 0, depth + 1));
    return t;
}

std::string one_line(std::string s)
{
    for (char& c : s)
        if (c == '\\' || static_cast<unsigned char>(c) < 32) c = ' ';
    return s;
}

// Keywords, and macros from windows.h that would rewrite a member of the same name.
const std::unordered_set<std::string>& reserved_words()
{
    static const std::unordered_set<std::string> words = [] {
        std::unordered_set<std::string> out;
        const std::string all = "alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t char16_t char32_t class compl concept "
            "const consteval constexpr constinit const_cast continue co_await co_return co_yield decltype default delete do double dynamic_cast else enum "
            "explicit export extern false float for friend goto if inline int long mutable namespace new noexcept not not_eq nullptr operator or or_eq "
            "private protected public register reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch "
            "template this thread_local throw true try typedef typeid typename union unsigned using virtual void volatile wchar_t while xor xor_eq "
            "TRUE FALSE NULL IGNORE ERROR DELETE IN OUT OPTIONAL CALLBACK CONST VOID near far min max interface small hyper DOMAIN OVERFLOW UNDERFLOW "
            "TEXT INFINITE PASSCRED STRICT assert offsetof errno stdin stdout stderr NAN INFINITY";
        for (size_t at = 0; at < all.size();) {
            const auto end = std::min(all.find(' ', at), all.size());
            out.insert(all.substr(at, end - at));
            at = end + 1;
        }
        return out;
    }();
    return words;
}

std::string safe(const std::string& raw)
{
    std::string s = sdk::identifier(raw);
    if (s[0] >= '0' && s[0] <= '9') s = "_" + s;
    if (reserved_words().contains(s)) s += "_";
    return s;
}

std::string claim(std::unordered_set<std::string>& taken, const std::string& raw) { return sdk::unique(taken, safe(raw)); }

std::string csv(std::string s)
{
    // A spreadsheet must not read a name from the game as a formula.
    if (!s.empty() && std::string_view("=+-@").find(s[0]) != std::string_view::npos) s = "'" + s;
    std::string out = "\"";
    for (char c : one_line(s)) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

std::string dumped(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// A C++ string literal of a name from the game.
std::string literal(const std::string& s)
{
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += static_cast<char>(c);
        else if (c < 32) out += std::format("\\{:03o}", c);
        else out += static_cast<char>(c);
    }
    return out + "\"";
}

class UnrealWriter : public Writer
{
public:
    UnrealWriter(std::filesystem::path dump, json facts, Formats formats)
        : m_dump(std::move(dump)), m_facts(std::move(facts)), m_formats(std::move(formats))
    {
        m_layout = m_facts.value("layout", json::object());
        m_ptr = number_of(m_facts, "pointer_size", sizeof(void*)) == 4 ? 4 : 8;
        m_module = text_of(m_facts, "module");
        m_ue3 = text_of(m_layout, "layout") == "ue3";
    }

    void add(const types::Type& t) override
    {
        if (t.kind == "delegate") return;
        Rec r;
        r.kind = t.kind, r.name = t.name, r.module = t.module.empty() ? "Unknown" : t.module, r.path = t.path, r.base = t.base;
        r.underlying = t.underlying, r.size = t.size, r.align = t.align;
        r.engine = text_of(t.extra, "name");
        if (r.engine.empty()) r.engine = t.name;
        for (const auto& f : t.fields) {
            if (f.is_static) continue;
            Member m = member(f.name, f.type, f.extra, f.offset, f.size, f.count);
            m.mask = f.mask;
            r.fields.push_back(std::move(m));
        }
        for (const auto& f : t.methods) {
            Func fn;
            fn.name = f.name, fn.ret = f.ret, fn.flags = f.flags, fn.rva = f.rva, fn.is_static = f.is_static, fn.signature = f.signature;
            fn.engine = text_of(f.extra, "name");
            if (fn.engine.empty()) fn.engine = f.name;
            fn.params_size = number_of(f.extra, "params_size");
            for (const auto& p : f.params) {
                Member m = member(p.name, p.type, p.extra, p.offset, p.size, number_of(p.extra, "count", 1));
                m.out = p.out, m.returns = p.returns;
                m.mask = static_cast<uint32_t>(number_of(p.extra, "mask", 0));
                fn.params.push_back(std::move(m));
            }
            r.funcs.push_back(std::move(fn));
        }
        for (const auto& v : t.values) r.values.push_back({ v.name, v.value });
        m_recs.push_back(std::move(r));
    }

    void finish(Written& out) override
    {
        prepare();
        // The SDK goes first: it decides the C++ member names the offsets use.
        const std::pair<const char*, void (UnrealWriter::*)(Written&)> formats[] = {
            { "sdk", &UnrealWriter::write_sdk }, { "offsets", &UnrealWriter::write_offsets },
            { "ida", &UnrealWriter::write_ida }, { "usmap", &UnrealWriter::write_usmap } };
        for (const auto& [name, write] : formats) {
            if (!m_formats.contains(name)) continue;
            try {
                (this->*write)(out);
            } catch (const std::exception& e) {
                out.notes.push_back(std::string("Problem: ") + e.what());
            }
        }
    }

private:
    std::filesystem::path m_dump;
    json m_facts, m_layout;
    Formats m_formats;
    std::vector<Rec> m_recs;
    std::unordered_map<std::string, int> m_by_name;
    std::vector<int> m_order;  // every struct and class, what it contains before itself
    std::unordered_set<std::string> m_ids;
    std::string m_module;
    int64_t m_ptr = 8, m_name_size = 8, m_text = 0, m_delegate = 0, m_multicast = 0, m_sparse = 0;
    bool m_ue3 = false;

    static Member member(const std::string& name, const std::string& type, const json& extra, int64_t offset, int64_t size, int64_t count)
    {
        Member m;
        m.name = name, m.text = type, m.offset = offset, m.size = size, m.count = count;
        m.engine = text_of(extra, "name");
        if (m.engine.empty()) m.engine = name;
        m.type = ctype(extra, size);
        m.byte = number_of(extra, "byte", 0);
        return m;
    }

    const Rec* named(const std::string& name) const
    {
        const auto it = m_by_name.find(name);
        return it == m_by_name.end() ? nullptr : &m_recs[it->second];
    }
    const Rec* parent_of(const Rec* r) const { return r->parent >= 0 ? &m_recs[r->parent] : nullptr; }

    // Sizes of the types the SDK declares once, taken from the first field of each kind.
    void shared_size(const CType& t)
    {
        if (t.size > 0 && t.size <= 256) {
            auto first = [&](int64_t& v) { if (!v) v = t.size; };
            if (t.kind == "TextProperty") first(m_text);
            else if (t.kind == "DelegateProperty") first(m_delegate);
            else if (t.kind == "MulticastDelegateProperty" || t.kind == "MulticastInlineDelegateProperty") first(m_multicast);
            else if (t.kind == "MulticastSparseDelegateProperty") first(m_sparse);
        }
        for (const auto& a : t.args) shared_size(a);
    }

    void prepare()
    {
        // Names the SDK uses itself.
        m_ids = { "TArray", "FString", "FName", "TSubclassOf", "TWeakObjectPtr", "TScriptInterface", "TSoftObjectPtr",
            "TSoftClassPtr", "TLazyObjectPtr", "TMap", "TSet", "TFieldPath", "FText", "FScriptDelegate", "FMulticastScriptDelegate",
            "FMulticastSparseDelegate", "Unresolved", "Init", "Read", "ModuleBase", "ProcessEvent", "FindObject", "FindObjectByPath", "FindFirst",
            "GetWorld", "IsA", "Cached", "ObjectCount", "ObjectByIndex", "ClassOf", "OuterOf", "SuperOf", "NameOf", "PathOf", "PathIs",
            "FindClass", "FindFunction", "FindDefault", "NameText", "ToUtf8", "PointerSize", "facts", "layout", "std", "seer_sdk",
            "StaticClass", "GetDefaultObj", "Params", "GObjects", "GNames", "GWorld", "ProcessEventIndex" };
        for (size_t i = 0; i < m_recs.size(); ++i) {
            auto& r = m_recs[i];
            r.id = claim(m_ids, r.name);
            m_by_name.try_emplace(r.name, static_cast<int>(i));
            for (const auto& f : r.fields) shared_size(f.type);
            for (const auto& fn : r.funcs)
                for (const auto& p : fn.params) shared_size(p.type);
        }
        m_name_size = number_of(m_layout, "FName.Size", 0);
        if (m_name_size < 4 || m_name_size > 32) m_name_size = 8;
        for (auto& r : m_recs) {
            r.broken.assign(r.fields.size(), false);
            if (r.is_enum() || r.base.empty()) continue;
            const auto it = m_by_name.find(r.base);
            if (it == m_by_name.end()) continue;
            const Rec& b = m_recs[it->second];
            if (b.sized() && r.sized() && b.full_size() <= r.full_size()) r.parent = it->second;
        }
        sort_types();
    }

    // Depth first without recursion, since a broken list can chain thousands of types.
    void sort_types()
    {
        std::vector<char> state(m_recs.size(), 0);  // 1 on the stack, 2 placed
        struct Frame { int rec; size_t next; };
        for (size_t root = 0; root < m_recs.size(); ++root) {
            if (state[root] || m_recs[root].is_enum()) continue;
            std::vector<Frame> stack{ { static_cast<int>(root), 0 } };
            state[root] = 1;
            while (!stack.empty()) {
                const auto [at, next] = stack.back();
                Rec& r = m_recs[at];
                if (next > r.fields.size()) {
                    state[at] = 2;
                    m_order.push_back(at);
                    stack.pop_back();
                    continue;
                }
                ++stack.back().next;
                int dep = next == 0 ? r.parent : -1;
                if (next > 0 && r.fields[next - 1].type.kind == "StructProperty")
                    if (auto it = m_by_name.find(r.fields[next - 1].type.ref); it != m_by_name.end() && m_recs[it->second].sized())
                        dep = it->second;
                if (dep < 0) continue;
                if (state[dep] == 1) {
                    if (next == 0) r.parent = -1;
                    else r.broken[next - 1] = true;
                } else if (!state[dep]) {
                    state[dep] = 1;
                    stack.push_back({ dep, 0 });
                }
            }
        }
    }

    // ---- C++ types ----------------------------------------------------------

    std::string class_name(const std::string& ref, const char* otherwise) const
    {
        const Rec* r = named(ref);
        return r && !r->is_enum() ? r->id : otherwise;
    }

    static int64_t enum_bytes(const Rec& e)
    {
        if (e.underlying.ends_with("8")) return 1;
        if (e.underlying.ends_with("16")) return 2;
        if (e.underlying.ends_with("32")) return 4;
        if (e.underlying.ends_with("64")) return 8;
        for (const auto& [_, v] : e.values)
            if (v.is_number_integer() && (v.get<int64_t>() < 0 || v.get<int64_t>() > 255)) return 4;
        return 1;
    }

    std::optional<Cpp> cpp(const CType& t, int64_t size) const
    {
        static const std::map<std::string, Cpp> plain{
            { "Int8Property", { "std::int8_t", 1 } }, { "Int16Property", { "std::int16_t", 2 } }, { "IntProperty", { "std::int32_t", 4 } },
            { "Int64Property", { "std::int64_t", 8 } }, { "UInt16Property", { "std::uint16_t", 2 } }, { "UInt32Property", { "std::uint32_t", 4 } },
            { "UInt64Property", { "std::uint64_t", 8 } }, { "FloatProperty", { "float", 4 } }, { "DoubleProperty", { "double", 8 } },
            { "BoolProperty", { "bool", 1 } } };
        const auto& k = t.kind;
        if (auto it = plain.find(k); it != plain.end()) return it->second;
        const bool sizes = size > 0 && size <= kMaxStruct;
        auto shared = [&](const char* name, int64_t known) -> std::optional<Cpp> {
            if (!known) return std::nullopt;
            return Cpp{ name, known, true };
        };
        auto opaque = [&](const std::string& head) -> std::optional<Cpp> {
            if (!sizes) return std::nullopt;
            return Cpp{ std::format("{}, 0x{:X}>", head, size), size, true };
        };
        if (k == "ByteProperty" || k == "EnumProperty") {
            const Rec* e = named(t.ref);
            if (e && e->is_enum()) return Cpp{ e->id, enum_bytes(*e) };
            if (k == "ByteProperty") return Cpp{ "std::uint8_t", 1 };
            return std::nullopt;
        }
        if (k == "NameProperty") return Cpp{ "FName", m_name_size };
        if (k == "StrProperty") return Cpp{ "FString", m_ptr + 8, true };
        if (k == "TextProperty") return shared("FText", m_text);
        if (k == "DelegateProperty") return shared("FScriptDelegate", m_delegate);
        if (k == "MulticastDelegateProperty" || k == "MulticastInlineDelegateProperty") return shared("FMulticastScriptDelegate", m_multicast);
        if (k == "MulticastSparseDelegateProperty") return shared("FMulticastSparseDelegate", m_sparse);
        if (k == "StructProperty") {
            const Rec* r = named(t.ref);
            if (!r || !r->sized()) return std::nullopt;
            return Cpp{ r->id, r->full_size(), true };
        }
        if (k == "ObjectProperty" || k == "ObjectPtrProperty" || k == "ComponentProperty")
            return Cpp{ class_name(t.ref, "void") + "*", m_ptr };
        if (k == "ClassProperty") {
            const auto meta = class_name(t.ref, "");
            if (meta.empty() || meta == "UObject") return Cpp{ "UClass*", m_ptr };
            return Cpp{ "TSubclassOf<" + meta + ">", m_ptr, true };
        }
        if (k == "WeakObjectProperty") return Cpp{ "TWeakObjectPtr<" + class_name(t.ref, "void") + ">", 8, true };
        if (k == "InterfaceProperty") return Cpp{ "TScriptInterface<" + class_name(t.ref, "void") + ">", 2 * m_ptr, true };
        if (k == "SoftObjectProperty" || k == "AssetObjectProperty") return opaque("TSoftObjectPtr<" + class_name(t.ref, "void"));
        if (k == "SoftClassProperty" || k == "AssetClassProperty") return opaque("TSoftClassPtr<" + class_name(t.ref, "void"));
        if (k == "LazyObjectProperty") return opaque("TLazyObjectPtr<" + class_name(t.ref, "void"));
        if (k == "FieldPathProperty") return opaque("TFieldPath<void");
        auto argument = [&](size_t i) -> std::string {
            if (i >= t.args.size()) return "Unresolved";
            const auto a = cpp(t.args[i], t.args[i].size);
            return a ? a->text : "Unresolved";
        };
        if (k == "ArrayProperty") {
            std::string inner = "Unresolved", stride;
            if (!t.args.empty())
                if (const auto a = cpp(t.args[0], t.args[0].size)) {
                    const int64_t apart = t.args[0].size;
                    inner = a->text;
                    if (apart > a->size && apart <= kMaxStruct) stride = std::format(", 0x{:X}", apart);
                    else if (apart > 0 && apart < a->size) inner = "Unresolved";
                }
            return Cpp{ "TArray<" + inner + stride + ">", m_ptr + 8, true };
        }
        if (k == "SetProperty") return opaque("TSet<" + argument(0));
        if (k == "MapProperty") return opaque("TMap<" + argument(0) + ", " + argument(1));
        return std::nullopt;
    }

    // ---- SDK ----------------------------------------------------------------

    void save(const std::string& name, const std::string& text, Written& out)
    {
        Stream file(m_dump, "unreal/" + name);
        file.write(text);
        file.finish(out);
    }

    std::string facts_header() const
    {
        std::vector<std::string> missing;
        for (const auto& m : m_facts.value("missing", json::array()))
            if (m.is_string()) missing.push_back(m.get<std::string>());
        const auto names = text_of(m_layout, "names"), objects = text_of(m_layout, "objects");
        const int name_kind = names == "pool" ? 0 : names == "chunked" ? 1 : names == "array" ? 2 : -1;
        const int object_kind = objects == "chunked" ? 0 : objects == "flat" ? 1 : objects == "array" ? 2 : -1;
        bool names_ok = name_kind >= 0, objects_ok = object_kind >= 0;
        std::string body;
        // A needed number that is missing turns its whole group off: never guess.
        auto value = [&](const char* id, const char* key, bool& group, bool needed, int64_t fallback) {
            const int64_t v = number_of(m_layout, key, INT64_MIN);
            if (v == INT64_MIN && needed) group = false, missing.push_back(std::string("Not found: ") + key);
            body += std::format("constexpr std::int64_t {} = {};\n", id, v == INT64_MIN ? fallback : v);
        };
        value("ObjectClass", "UObject.Class", objects_ok, true, 0);
        value("ObjectName", "UObject.Name", objects_ok, true, 0);
        value("ObjectOuter", "UObject.Outer", objects_ok, true, 0);
        value("ObjObjects", "FUObjectArray.ObjObjects", objects_ok, object_kind < 2, 0);
        value("ChunksOffset", "FUObjectArray.Objects", objects_ok, false, 0);
        value("NumOffset", "FUObjectArray.Num", objects_ok, object_kind == 0, 0);
        value("ChunkSize", "FUObjectArray.ChunkSize", objects_ok, object_kind == 0, 1);
        value("ItemSize", "FUObjectItem.Size", objects_ok, object_kind == 0 || object_kind == 1, 0);
        value("ItemObject", "FUObjectItem.Object", objects_ok, false, 0);
        value("SuperStruct", "UStruct.SuperStruct", objects_ok, false, -1);
        value("PoolBlocks", "FNamePool.Blocks", names_ok, name_kind == 0, 0);
        value("PoolStride", "FNamePool.Stride", names_ok, name_kind == 0, 2);
        value("PoolText", "FNamePool.Text", names_ok, name_kind == 0, 2);
        value("PoolLengthShift", "FNamePool.LengthShift", names_ok, name_kind == 0, 6);
        value("NamesPerChunk", "TNameEntryArray.ChunkSize", names_ok, name_kind == 1, 1);
        value("NameEntryText", "FNameEntry.Name", names_ok, name_kind > 0, 0);
        bool unused = true;
        value("NameNumber", "FName.Number", unused, false, 4);

        const auto event = m_facts.value("ProcessEvent", json::object());
        std::string out = "#pragma once\n// What Seer found in this game. Addresses count from the program file's start (RVA), -1 is unknown.\n";
        for (const auto& m : missing) out += "// " + one_line(m) + "\n";
        out += "#include <cstdint>\n\nnamespace seer_sdk::facts {\n";
        out += "constexpr const char* Module = " + literal(m_module) + ";\n";
        out += std::format("constexpr std::int64_t GObjects = {};\nconstexpr std::int64_t GNames = {};\nconstexpr std::int64_t GWorld = {};\n",
                           objects_ok ? number_of(m_facts, "GObjects") : -1, names_ok ? number_of(m_facts, "GNames") : -1, number_of(m_facts, "GWorld"));
        out += std::format("constexpr int ProcessEventIndex = {};\n", number_of(event, "index"));
        out += std::format("constexpr bool Unreal3 = {};\n", m_ue3);
        out += std::format("constexpr int NameKind = {};  // 0 name pool, 1 chunked array, 2 array\n", name_kind);
        out += std::format("constexpr int ObjectKind = {};  // 0 chunked, 1 flat, 2 array\n", object_kind);
        out += std::format("constexpr bool NamesIsPointer = {};\n", m_layout.value("GNamesIsPointer", false));
        out += std::format("constexpr int NameSize = {};\n", m_name_size);
        return out + body + "}\n";
    }

    std::string basic_header() const
    {
        std::string out = sdk::basic_types;
        out += sdk::basic_objects;
        auto shared = [&](const char* name, int64_t size) {
            if (size) out += std::format("struct {} {{ unsigned char opaque[0x{:X}]; }};\n", name, size);
        };
        shared("FText", m_text);
        shared("FScriptDelegate", m_delegate);
        shared("FMulticastScriptDelegate", m_multicast);
        shared("FMulticastSparseDelegate", m_sparse);
        return out + "}\n";
    }

    std::string enum_text(const Rec& e) const
    {
        const bool is_signed = e.underlying.starts_with("int") || std::any_of(e.values.begin(), e.values.end(), [](const auto& v) {
            return v.second.is_number_integer() && !v.second.is_number_unsigned() && v.second.template get<int64_t>() < 0;
        });
        const int bits = static_cast<int>(enum_bytes(e)) * 8;
        std::string out = std::format("enum class {} : std::{}int{}_t {{\n", e.id, is_signed ? "" : "u", bits);
        std::unordered_set<std::string> taken;
        for (const auto& [raw, v] : e.values) {
            if (!v.is_number_integer()) continue;
            // The engine's own MAX entry can be one past what the type holds.
            if (bits < 64 && (is_signed ? v.get<int64_t>() >= (int64_t(1) << (bits - 1)) : v.get<uint64_t>() >= (uint64_t(1) << bits))) continue;
            const auto at = raw.rfind("::");
            out += std::format("    {} = {},\n", claim(taken, at == std::string::npos ? raw : raw.substr(at + 2)), v.dump());
        }
        return out + "};\n";
    }

    // A member named like a type would hide that type for everything after it. The type
    // names are looked up where they are: copying them per type would be quadratic.
    std::string claim_member(std::unordered_set<std::string>& taken, const std::string& raw) const
    {
        const std::string base = safe(raw);
        std::string name = base;
        for (int n = 2; m_ids.contains(name) || !taken.insert(name).second; ++n) name = base + "_" + std::to_string(n);
        return name;
    }

    struct Counts { size_t structs = 0, callable = 0, listed = 0; };

    void define(int at, std::string& out, std::string& functions, Counts& counts)
    {
        Rec& r = m_recs[at];
        const bool a_class = r.kind == "class" || r.kind == "interface";
        const Rec* parent = parent_of(&r);
        ++counts.structs;
        out += std::format("// {} {}\n", a_class ? "Class" : "Struct", one_line(r.path));
        if (!r.sized()) out += std::format("struct {} {{  // the engine gives no usable size\n", r.id);
        else out += std::format("struct {}{} {{\n", r.id, parent ? " : " + parent->id : "");
        std::unordered_set<std::string> taken{ r.id, "GetName", "GetFullName" };
        std::string checks;
        if (r.sized()) lay_out(r, parent, taken, out, checks);
        if (a_class) {
            if (r.id == "UObject") {
                out += "    std::string GetName() const { return seer_sdk::NameOf(this); }\n";
                out += "    std::string GetFullName() const { return seer_sdk::PathOf(this); }\n";
                out += "    bool IsA(const void* cls) const { return seer_sdk::IsA(this, cls); }\n";
            }
            out += std::format("    static UClass* StaticClass();\n    static {}* GetDefaultObj();\n", r.id);
            functions += std::format("inline UClass* {0}::StaticClass()\n{{\n    static seer_sdk::Cached seer_class;\n"
                "    return reinterpret_cast<UClass*>(seer_sdk::FindClass(seer_class, {1}));\n}}\n", r.id, literal(r.path.empty() ? r.engine : r.path));
            functions += std::format("inline {0}* {0}::GetDefaultObj()\n{{\n    static seer_sdk::Cached seer_default;\n"
                "    return reinterpret_cast<{0}*>(seer_sdk::FindDefault(seer_default, StaticClass(), {1}));\n}}\n", r.id, literal("Default__" + r.engine));
            for (const auto& f : r.funcs) {
                std::string why;
                if (function(r, f, taken, out, functions, why)) ++counts.callable;
                else {
                    ++counts.listed;
                    out += std::format("    // {}: not generated, {}.\n", one_line(f.engine), why);
                }
            }
        }
        out += "};\n" + checks + "\n";
    }

    // Members at their offsets, with explicit padding.
    void lay_out(Rec& r, const Rec* parent, std::unordered_set<std::string>& taken, std::string& out, std::string& checks)
    {
        struct Slot
        {
            int64_t offset, bytes, count;
            std::string type, name;
            std::vector<std::pair<int, std::string>> bits;  // bit number, member
        };
        const int64_t size = r.full_size(), start = parent ? parent->full_size() : 0, used = parent ? parent->data_end : 0;
        std::vector<Slot> slots;
        std::map<int64_t, size_t> bytes_of_bits;
        r.data_end = used;
        for (size_t i = 0; i < r.fields.size(); ++i) {
            Member& f = r.fields[i];
            auto skip = [&](const char* why) { out += std::format("    // 0x{:04X} {}: {}\n", std::max<int64_t>(f.offset, 0), one_line(f.text + " " + f.engine), why); };
            if (f.offset < 0 || f.size <= 0 || f.size > size || f.count <= 0 || f.count > size) { skip("unknown offset or size"); continue; }
            if (f.bit()) {
                // A bit past the first byte belongs to the byte that holds it.
                uint32_t mask = f.mask;
                int number = 0;
                while (!(mask & 1)) mask >>= 1, ++number;
                const int64_t offset = f.offset + f.byte + number / 8;
                number %= 8;
                if (mask != 1 || offset >= size) { skip("unusual bool layout"); continue; }
                r.data_end = std::max(r.data_end, offset + 1);
                const auto [it, fresh] = bytes_of_bits.try_emplace(offset, slots.size());
                if (fresh) slots.push_back({ offset, 1, 1, "std::uint8_t", "", {} });
                auto& bits = slots[it->second].bits;
                if (std::any_of(bits.begin(), bits.end(), [&](const auto& b) { return b.first == number; })) { skip("shares its bit with another field"); continue; }
                const auto name = claim_member(taken, f.name);
                f.declared = name;
                bits.push_back({ number, name });
                continue;
            }
            const int64_t bytes = f.size * f.count;
            if (f.offset + bytes > size) { skip("reaches past the end of the type"); continue; }
            r.data_end = std::max(r.data_end, f.offset + bytes);
            const auto type = cpp(f.type, f.size);
            if (r.broken[i]) { skip("this would make the type contain itself"); continue; }
            if (!type || type->size <= 0 || type->size > f.size || (type->size < f.size && f.count > 1)) { skip("type not verified"); continue; }
            const auto name = claim_member(taken, f.name);
            f.declared = name;
            slots.push_back({ f.offset, type->size * f.count, f.count, type->text, name, {} });
        }
        std::stable_sort(slots.begin(), slots.end(), [](const Slot& a, const Slot& b) { return a.offset < b.offset; });
        int64_t cursor = start;
        std::string accessors;
        std::unordered_set<std::string> dropped;  // listed only as comments
        auto pad = [&](int64_t to) {
            if (to > cursor) out += std::format("    std::uint8_t pad_{:04X}[0x{:X}];\n", cursor, to - cursor);
            cursor = std::max(cursor, to);
        };
        for (const auto& s : slots) {
            if (s.offset < cursor) {
                // The engine can put a field in the unused end of the parent, where C++ can
                // not declare a member. It gets a function instead.
                if (s.offset < start && s.offset >= used) {
                    if (s.bits.empty()) {
                        accessors += std::format("    {0}{1} {2}() {{ return {3}reinterpret_cast<{0}*>(reinterpret_cast<char*>(this) + 0x{4:X}); }}\n",
                                                 s.type, s.count > 1 ? "*" : "&", s.name, s.count > 1 ? "" : "*", s.offset);
                    }
                    for (const auto& [number, name] : s.bits) {
                        accessors += std::format("    bool {0}() const {{ return (reinterpret_cast<const std::uint8_t*>(this)[0x{1:X}] & 0x{2:02X}) != 0; }}\n",
                                                 name, s.offset, 1 << number);
                        accessors += std::format("    void set_{0}(bool on) {{ auto& b = reinterpret_cast<std::uint8_t*>(this)[0x{1:X}]; "
                                                 "b = static_cast<std::uint8_t>(on ? b | 0x{2:02X} : b & ~0x{2:02X}); }}\n", name, s.offset, 1 << number);
                    }
                } else {
                    if (s.bits.empty()) out += std::format("    // 0x{:04X} {} {}: overlaps another field\n", s.offset, s.type, s.name);
                    for (const auto& [_, name] : s.bits) out += std::format("    // 0x{:04X} bool {}: overlaps another field\n", s.offset, name);
                    dropped.insert(s.name);
                    for (const auto& [_, name] : s.bits) dropped.insert(name);
                }
                continue;
            }
            pad(s.offset);
            if (s.bits.empty()) {
                out += std::format("    {} {}{}; // 0x{:04X}\n", s.type, s.name, s.count > 1 ? std::format("[{}]", s.count) : "", s.offset);
                checks += std::format("static_assert(offsetof({}, {}) == 0x{:X});\n", r.id, s.name, s.offset);
            } else {
                std::string names[8];
                for (const auto& [number, name] : s.bits) names[number] = name;
                for (int n = 0; n < 8; ++n)
                    out += names[n].empty() ? std::string("    std::uint8_t : 1;\n") : std::format("    std::uint8_t {} : 1; // 0x{:04X} bit {}\n", names[n], s.offset, n);
            }
            cursor = s.offset + s.bytes;
        }
        pad(size);
        for (auto& f : r.fields)
            if (dropped.contains(f.declared)) f.declared.clear();
        out += accessors;
        checks += std::format("static_assert(sizeof({}) == 0x{:X});\n", r.id, size);
    }

    // A method that fills the parameter block and calls ProcessEvent.
    bool function(const Rec& r, const Func& f, std::unordered_set<std::string>& taken, std::string& decls, std::string& defs, std::string& why) const
    {
        if (f.ret.empty()) return why = "its parameters could not be verified", false;
        if (f.params_size > kMaxParams) return why = "its parameters look wrong", false;
        std::vector<const Member*> order;
        for (const auto& p : f.params) order.push_back(&p);
        std::stable_sort(order.begin(), order.end(), [](const Member* a, const Member* b) { return a->offset < b->offset; });
        std::unordered_set<std::string> names{ r.id };
        std::string fields, checks, args, before, after, result = "void", returned;
        int64_t cursor = 0;
        for (const Member* p : order) {
            const std::string what = one_line(p->engine);
            if (p->offset < cursor || p->size <= 0 || p->size > kMaxParams) return why = "parameter " + what + " has no usable offset", false;
            if (p->count != 1) return why = "parameter " + what + " is a fixed array", false;
            const bool flag = p->type.kind == "BoolProperty" && (p->size > 1 || p->bit());
            auto type = cpp(p->type, p->size);
            if (flag && (p->size == 1 || p->size == 2 || p->size == 4)) type = Cpp{ "bool", p->size };
            if (!type || type->size != p->size) return why = "the type of " + what + " (" + one_line(p->text) + ") is not verified", false;
            const uint64_t mask = uint64_t(p->mask ? p->mask : 1) << (8 * std::clamp<int64_t>(p->byte, 0, 3));
            const auto name = claim_member(names, p->name);
            if (p->offset > cursor) fields += std::format("        std::uint8_t pad_{:04X}[0x{:X}];\n", cursor, p->offset - cursor);
            fields += std::format("        {} {};\n", flag ? std::format("std::uint{}_t", p->size * 8) : type->text, name);
            checks += std::format("    static_assert(offsetof(Params, {}) == 0x{:X});\n", name, p->offset);
            cursor = p->offset + p->size;
            const std::string read = flag ? std::format("(seer_p.{} & 0x{:X}u) != 0", name, mask) : "seer_p." + name;
            if (p->returns) {
                result = type->text, returned = read;
                continue;
            }
            if (!args.empty()) args += ", ";
            args += p->out ? type->text + "& " : type->object ? "const " + type->text + "& " : type->text + " ";
            args += name;
            before += flag ? std::format("    seer_p.{0} = {0} ? 0x{1:X}u : 0u;\n", name, mask)
                           : std::format("    std::memcpy(&seer_p.{0}, &{0}, sizeof(seer_p.{0}));\n", name);
            if (p->out) after += flag ? std::format("    {} = {};\n", name, read) : std::format("    std::memcpy(&{0}, &seer_p.{0}, sizeof({0}));\n", name);
        }
        const int64_t total = f.params_size >= 0 ? f.params_size : cursor;
        if (total < cursor) return why = "its parameters look wrong", false;
        if (total > cursor) fields += std::format("        std::uint8_t pad_{:04X}[0x{:X}];\n", cursor, total - cursor);
        const auto name = claim_member(taken, f.name);
        decls += std::format("    {}{} {}({});\n", f.is_static ? "static " : "", result, name, args);
        std::string body = std::format("inline {} {}::{}({})\n{{\n", result, r.id, name, args);
        if (total > 0) {
            body += "    struct Params {\n" + fields + "    };\n" + checks;
            body += std::format("    static_assert(sizeof(Params) == 0x{:X});\n    alignas(16) Params seer_p{{}};\n", total);
        }
        body += before;
        body += std::format("    static seer_sdk::Cached seer_function;\n    void* seer_f = seer_sdk::FindFunction(seer_function, StaticClass(), {});\n", literal(f.engine));
        body += std::format("    seer_sdk::ProcessEvent({}, seer_f, {});\n", f.is_static ? "GetDefaultObj()" : "this", total > 0 ? "&seer_p" : "nullptr");
        body += after;
        if (result != "void") body += "    return " + returned + ";\n";
        defs += body + "}\n";
        return true;
    }

    // Packages that need each other (a cycle) share one header.
    static std::vector<std::vector<int>> package_groups(const std::vector<std::set<int>>& uses)
    {
        const int n = static_cast<int>(uses.size());
        std::vector<int> index(n, -1), low(n), stack;
        std::vector<bool> open(n);
        std::vector<std::vector<int>> groups;
        int next = 0;
        std::function<void(int)> visit = [&](int v) {
            index[v] = low[v] = next++;
            stack.push_back(v), open[v] = true;
            for (int w : uses[v]) {
                if (index[w] < 0) visit(w), low[v] = std::min(low[v], low[w]);
                else if (open[w]) low[v] = std::min(low[v], index[w]);
            }
            if (low[v] != index[v]) return;
            groups.emplace_back();
            for (int w = -1; w != v;) w = stack.back(), stack.pop_back(), open[w] = false, groups.back().push_back(w);
        };
        for (int v = 0; v < n; ++v)
            if (index[v] < 0) visit(v);
        return groups;  // what a group uses comes before it
    }

    void write_sdk(Written& out)
    {
        std::vector<std::string> packages;
        std::unordered_map<std::string, int> package_of;
        std::vector<int> rec_package(m_recs.size(), -1);
        for (int at : m_order) {
            const auto [it, fresh] = package_of.try_emplace(m_recs[at].module, static_cast<int>(packages.size()));
            if (fresh) packages.push_back(m_recs[at].module);
            rec_package[at] = it->second;
        }
        std::vector<std::set<int>> uses(packages.size());
        for (int at : m_order) {
            const Rec& r = m_recs[at];
            auto use = [&](int dep) {
                if (dep >= 0 && rec_package[dep] >= 0 && rec_package[dep] != rec_package[at]) uses[rec_package[at]].insert(rec_package[dep]);
            };
            use(r.parent);
            for (size_t i = 0; i < r.fields.size(); ++i)
                if (!r.broken[i] && r.fields[i].type.kind == "StructProperty")
                    if (auto it = m_by_name.find(r.fields[i].type.ref); it != m_by_name.end()) use(it->second);
        }
        const auto groups = package_groups(uses);
        std::vector<int> group_of(packages.size());
        std::vector<std::string> files;
        std::unordered_set<std::string> file_names{ "types", "sdk", "basic", "facts" };
        for (size_t g = 0; g < groups.size(); ++g) {
            for (int p : groups[g]) group_of[p] = static_cast<int>(g);
            const std::string base = "Pkg_" + sdk::identifier(packages[*std::min_element(groups[g].begin(), groups[g].end())]);
            std::string name = base;
            for (int i = 2; !file_names.insert(util::lower(name)).second; ++i) name = base + "_" + std::to_string(i);
            files.push_back(name);
        }
        std::vector<std::vector<int>> members(groups.size());
        for (int at : m_order) members[group_of[rec_package[at]]].push_back(at);

        std::string types = "#pragma once\n// Enums, and every type's name before any of them is defined.\n#include \"Basic.hpp\"\n\nnamespace seer_sdk {\n";
        for (const auto& r : m_recs)
            if (!r.is_enum() && r.id != "UObject" && r.id != "UClass") types += "struct " + r.id + ";\n";
        for (const auto& r : m_recs)
            if (r.is_enum()) types += std::format("// {}\n", one_line(r.path)) + enum_text(r);
        const bool world = number_of(m_facts, "GWorld") >= 0;
        if (world) {
            const Rec* w = named("UWorld");
            const std::string id = w && !w->is_enum() ? w->id : "UWorld";
            if (!w) types += "struct UWorld;\n";
            types += std::format("// The current world, or null before Init.\ninline {0}* GetWorld() {{ return ModuleBase() ? *reinterpret_cast<{0}**>(ModuleBase() + "
                                 "static_cast<std::uintptr_t>(facts::GWorld)) : nullptr; }}\n", id);
        }
        types += "}\n";

        const std::string open = "#if defined(__clang__)\n#pragma clang diagnostic ignored \"-Winvalid-offsetof\"\n#endif\nnamespace seer_sdk {\n#pragma pack(push, 1)\n";
        const std::string close = "#pragma pack(pop)\n}\n";
        std::string umbrella = "#pragma once\n// The whole SDK. Include this file, then call seer_sdk::Init() once. See ../example.cpp.\n"
                               "// Game functions must be called on the game thread.\n#include \"Types.hpp\"\n";
        std::string calls;
        Counts counts;
        for (size_t g = 0; g < groups.size(); ++g) {
            std::string text = "#pragma once\n#include \"Types.hpp\"\n";
            std::set<int> needs;
            for (int p : groups[g])
                for (int q : uses[p])
                    if (group_of[q] != static_cast<int>(g)) needs.insert(group_of[q]);
            for (int q : needs) text += "#include \"" + files[q] + ".hpp\"\n";
            std::string body, functions;
            for (int at : members[g]) define(at, body, functions, counts);
            save("sdk/" + files[g] + ".hpp", text + open + body + close, out);
            umbrella += "#include \"" + files[g] + ".hpp\"\n";
            if (!functions.empty()) {
                save("sdk/" + files[g] + "_functions.hpp", "#pragma once\n// Included by SDK.hpp, after every type.\n" + open + functions + close, out);
                calls += "#include \"" + files[g] + "_functions.hpp\"\n";
            }
        }
        save("sdk/Facts.hpp", facts_header(), out);
        save("sdk/Basic.hpp", basic_header(), out);
        save("sdk/Types.hpp", types, out);
        save("sdk/SDK.hpp", umbrella + calls, out);
        save("example.cpp", example(world), out);
        out.notes.push_back(std::format("C++ SDK: {} classes and structs, {} functions you can call, {} listed only as comments. Include unreal/sdk/SDK.hpp.",
                                        counts.structs, counts.callable, counts.listed));
    }

    // The nearest matching member on a class or its parents.
    const Member* find_field(const Rec* r, const std::function<bool(const Member&)>& match, const Rec*& owner) const
    {
        for (int i = 0; r && i < 64; ++i, r = parent_of(r))
            for (const auto& f : r->fields)
                if (!f.declared.empty() && match(f)) return owner = r, &f;
        return nullptr;
    }

    // How code reaches a member: by name, or through its function when it sits in the parent's end.
    std::string access(const Rec& r, const Member& f) const
    {
        const Rec* parent = parent_of(&r);
        const int64_t offset = f.offset + (f.bit() ? f.byte : 0);
        return f.declared + (parent && offset < parent->full_size() ? "()" : "");
    }

    // Uses only members this game's SDK really has, so the file always compiles.
    std::string example(bool world) const
    {
        std::string body;
        const Rec* controller = named("APlayerController");
        const Rec* owner = nullptr;
        const Member* pawn = controller ? find_field(controller, [](const Member& f) { return f.engine == "Pawn" && f.count == 1 && f.type.kind.starts_with("Object"); }, owner) : nullptr;
        const Rec* pawn_class = pawn ? named(pawn->type.ref) : nullptr;
        if (pawn_class && !pawn_class->is_enum()) {
            body += std::format("    // The player's controller, then the pawn it controls.\n"
                                "    auto* controller = seer_sdk::FindFirst<seer_sdk::{}>();\n    if (!controller) return;\n", controller->id);
            body += std::format("    auto* pawn = controller->{};\n    if (!pawn) return;\n", access(*owner, *pawn));
            auto number = [](const Member& f) { return f.count == 1 && (f.type.kind == "FloatProperty" || f.type.kind == "IntProperty" || f.type.kind == "DoubleProperty"); };
            const Rec* at = nullptr;
            const Member* field = find_field(pawn_class, [&](const Member& f) { return number(f) && f.engine.find("Health") != std::string::npos; }, at);
            if (!field) field = find_field(pawn_class, number, at);
            if (field) body += std::format("\n    // Read a field.\n    auto value = pawn->{};\n    (void)value;\n", access(*at, *field));
            for (const Rec* c = pawn_class; c; c = parent_of(c)) {
                const auto call = std::find_if(c->funcs.begin(), c->funcs.end(), [&](const Func& f) {
                    return (f.engine == "K2_GetActorLocation" || f.engine == "GetActorLocation") && !f.is_static && !f.ret.empty() &&
                           f.params.size() == 1 && f.params[0].returns && cpp(f.params[0].type, f.params[0].size);
                });
                if (call == c->funcs.end()) continue;
                body += std::format("\n    // Call a game function.\n    auto location = pawn->{}();\n    (void)location;\n", safe(call->name));
                break;
            }
        } else {
            body += "    // This game's SDK has no PlayerController.Pawn. Find your class in the headers, then:\n"
                    "    //   auto* thing = seer_sdk::FindFirst<seer_sdk::AActor>();\n";
        }
        std::string out = "// How to use the SDK. Add this to your mod's DLL.\n"
                          "//\n"
                          "// Call RunOnGameThread() on the game thread, for example from a hook on a function\n"
                          "// the game calls every frame. Calling game functions from your own thread crashes\n"
                          "// the game sooner or later.\n"
                          "#include \"sdk/SDK.hpp\"\n\n"
                          "void RunOnGameThread()\n{\n"
                          "    static const bool ready = seer_sdk::Init();\n"
                          "    if (!ready) return;\n";
        if (world) out += "    if (!seer_sdk::GetWorld()) return;  // still loading\n";
        return out + "\n" + body + "}\n";
    }

    // ---- offsets ------------------------------------------------------------

    void write_offsets(Written& out)
    {
        Stream table(m_dump, "unreal/offsets.json"), header(m_dump, "unreal/offsets.hpp"), list(m_dump, "unreal/functions.csv");
        json head = json::object();
        for (const char* key : { "engine_version", "module", "image_base", "pointer_size", "GObjects", "GNames", "GWorld", "ProcessEvent", "layout", "missing" })
            if (m_facts.contains(key)) head[key] = m_facts[key];
        std::string open = dumped(head);
        open.pop_back();
        table.write(open + (head.empty() ? "" : ",") + "\n\"classes\":{");

        header.write("#pragma once\n// Offsets for " + one_line(m_module) + ". Global addresses count from the start of that file (RVA).\n"
                     "#include <cstddef>\n#include <cstdint>\n\nnamespace seer_offsets {\n");
        for (const char* key : { "GObjects", "GNames", "GWorld" })
            if (number_of(m_facts, key) >= 0) header.write(std::format("constexpr std::uintptr_t {} = 0x{:X};\n", key, number_of(m_facts, key)));
        const auto event = m_facts.value("ProcessEvent", json::object());
        if (number_of(event, "index") >= 0) header.write(std::format("constexpr int ProcessEventIndex = {};\n", number_of(event, "index")));
        if (number_of(event, "rva") >= 0) header.write(std::format("constexpr std::uintptr_t ProcessEvent = 0x{:X};\n", number_of(event, "rva")));
        header.write("namespace layout {\n");
        std::unordered_set<std::string> constants;
        for (const auto& [key, v] : m_layout.items())
            if (v.is_number_integer()) header.write(std::format("constexpr std::int64_t {} = {};\n", claim(constants, key), v.get<int64_t>()));
        header.write("}\n");

        list.write("class,function,flags,address,params,return\r\n");
        bool first = true;
        for (const auto& r : m_recs) {
            for (const auto& f : r.funcs) {
                std::string flags, params;
                for (const auto& flag : f.flags) flags += (flags.empty() ? "" : " ") + flag;
                for (const auto& p : f.params)
                    if (!p.returns) params += (params.empty() ? "" : "; ") + std::string(p.out ? "out " : "") + p.text + " " + p.engine;
                const auto address = f.rva >= 0 ? std::format("{}+0x{:X}", m_module, f.rva) : std::string();
                list.write(csv(r.name) + "," + csv(f.engine) + "," + csv(flags) + "," + csv(address) + "," + csv(params) + "," + csv(f.ret) + "\r\n");
            }
            if (r.is_enum()) continue;
            json fields = json::object();
            std::string block;
            std::unordered_set<std::string> taken;
            for (const auto& f : r.fields) {
                if (f.offset < 0) continue;
                const int64_t offset = f.offset + (f.bit() ? f.byte : 0);
                const auto name = sdk::unique(taken, f.declared.empty() ? safe(f.name) : f.declared);
                const auto key = fields.contains(f.engine) ? name : f.engine;  // a repeated name keeps both
                block += std::format("constexpr std::size_t {} = 0x{:X};\n", name, offset);
                if (f.bit()) {
                    block += std::format("constexpr unsigned {} = 0x{:X};\n", sdk::unique(taken, name + "_mask"), f.mask);
                    fields[key] = { { "offset", offset }, { "mask", f.mask } };
                } else fields[key] = offset;
            }
            if (!block.empty()) header.write("namespace " + r.id + " {\n" + block + "}\n");
            json entry = { { "path", r.path }, { "fields", std::move(fields) } };
            if (r.size >= 0) entry["size"] = r.size;
            table.write(std::string(first ? "\n" : ",\n") + dumped(r.name) + ":" + dumped(entry));
            first = false;
        }
        table.write("\n}}\n");
        header.write("}\n");
        table.finish(out);
        header.finish(out);
        list.finish(out);
    }

    // ---- disassemblers ------------------------------------------------------

    void write_ida(Written& out)
    {
        // Il2CppDumper's script.json layout, so its ida.py and ghidra.py read it too.
        // "Addresses" stays empty: that script ends each function at the next address,
        // which is wrong for code that is not packed together.
        Stream script(m_dump, "unreal/script.json"), idc(m_dump, "unreal/names.idc");
        script.write("{\"ScriptMethod\":[");
        idc.write("// IDA (also IDA Free): File > Script file. Names the game's native functions.\n#include <idc.idc>\n\n"
                  "static seer(ea, name) {\n    add_func(ea);\n    set_name(ea, name, 0x800);  // SN_FORCE: number a repeated name\n}\n");
        size_t count = 0, part = 0;
        auto name = [&](int64_t rva, const std::string& label, const std::string& signature) {
            script.write(std::string(count ? ",\n" : "\n") + dumped({ { "Address", rva }, { "Name", label }, { "Signature", signature } }));
            // IDC limits how big one function can be.
            if (count % 500 == 0) {
                if (count) idc.write("}\n");
                idc.write(std::format("\nstatic seer_{}(base) {{\n", part++));
            }
            idc.write(std::format("    seer(base + 0x{:X}, {});\n", rva, dumped(label)));
            ++count;
        };
        const auto event = m_facts.value("ProcessEvent", json::object());
        if (number_of(event, "rva") >= 0)
            name(number_of(event, "rva"), "UObject$$ProcessEvent", "void UObject__ProcessEvent(void* object, void* function, void* params);");
        for (const auto& r : m_recs)
            for (const auto& f : r.funcs)
                if (f.rva >= 0)
                    name(f.rva, r.name + "$$" + sdk::identifier(f.engine),
                         !f.signature.empty() ? f.signature
                         : "void " + safe(r.name) + "__" + sdk::identifier(f.engine) + "(void* context, void* stack, void* result);");
        script.write("\n],\n\"Addresses\":[]}\n");
        if (count) idc.write("}\n");
        idc.write("\nstatic main() {\n    auto base = get_imagebase();\n");
        for (size_t i = 0; i < part; ++i) idc.write(std::format("    seer_{}(base);\n", i));
        idc.write("}\n");
        script.finish(out);
        idc.finish(out);
        save("names.py",
             "# Ghidra: Window > Script Manager, then run this file. Names the game's native\n"
             "# functions from script.json beside it. In IDA, use names.idc instead.\n"
             "# @category Seer\n"
             "import json, os\n"
             "from ghidra.program.model.symbol import SourceType\n\n"
             "here = os.path.dirname(os.path.abspath(str(getSourceFile())))\n"
             "with open(os.path.join(here, \"script.json\")) as f:\n"
             "    data = json.load(f)\n"
             "base = currentProgram.getImageBase()\n"
             "for row in data[\"ScriptMethod\"]:\n"
             "    address = base.add(row[\"Address\"])\n"
             "    name = str(row[\"Name\"]).replace(\" \", \"_\")\n"
             "    function = getFunctionAt(address) or createFunction(address, name)\n"
             "    if function:\n"
             "        function.setName(name, SourceType.USER_DEFINED)\n"
             "    else:\n"
             "        createLabel(address, name, True)\n",
             out);
    }

    // ---- mappings -----------------------------------------------------------

    // .usmap: uncompressed, format version 4 (explicit enum values).
    void write_usmap(Written& out)
    {
        if (m_ue3) return void(out.notes.push_back("No .usmap: that format is for Unreal 4 and 5."));
        std::vector<std::string> names;
        std::unordered_map<std::string, int32_t> index;
        auto name = [&](const std::string& s) {
            const auto [it, fresh] = index.try_emplace(s.substr(0, 1024), static_cast<int32_t>(names.size()));
            if (fresh) names.push_back(it->first);
            return it->second;
        };
        auto put = [](std::string& to, auto v) { to.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
        static const std::vector<std::string> kinds{ "ByteProperty", "BoolProperty", "IntProperty", "FloatProperty", "ObjectProperty", "NameProperty",
            "DelegateProperty", "DoubleProperty", "ArrayProperty", "StructProperty", "StrProperty", "TextProperty", "InterfaceProperty",
            "MulticastDelegateProperty", "WeakObjectProperty", "LazyObjectProperty", "AssetObjectProperty", "SoftObjectProperty",
            "UInt64Property", "UInt32Property", "UInt16Property", "Int64Property", "Int16Property", "Int8Property", "MapProperty",
            "SetProperty", "EnumProperty", "FieldPathProperty", "OptionalProperty", "Utf8StrProperty", "AnsiStrProperty" };
        // Kinds that are read from packages the same way as another.
        static const std::map<std::string, std::string> same{ { "ObjectPtrProperty", "ObjectProperty" }, { "ClassProperty", "ObjectProperty" },
            { "ComponentProperty", "ObjectProperty" }, { "SoftClassProperty", "SoftObjectProperty" }, { "AssetClassProperty", "AssetObjectProperty" },
            { "MulticastInlineDelegateProperty", "MulticastDelegateProperty" }, { "MulticastSparseDelegateProperty", "MulticastDelegateProperty" } };
        auto id_of = [&](const std::string& kind) {
            const auto it = std::find(kinds.begin(), kinds.end(), kind);
            return it == kinds.end() ? -1 : static_cast<int>(it - kinds.begin());
        };
        std::function<bool(std::string&, const CType&)> type = [&](std::string& to, const CType& t) {
            const auto alias = same.find(t.kind);
            const std::string& kind = alias == same.end() ? t.kind : alias->second;
            const Rec* r = named(t.ref);
            // A byte that holds an enum is written as the enum it is.
            const bool as_enum = kind == "EnumProperty" || (kind == "ByteProperty" && r && r->is_enum());
            const int id = id_of(as_enum ? "EnumProperty" : kind);
            if (id < 0) return false;
            put(to, static_cast<uint8_t>(id));
            if (as_enum) {
                const int inner = t.args.empty() ? 0 : id_of(t.args[0].kind);
                if (!r || inner < 0) return false;
                put(to, static_cast<uint8_t>(inner));
                put(to, name(r->engine));
            } else if (kind == "StructProperty") {
                if (t.ref.empty() || t.ref == "Unresolved") return false;
                put(to, name(r ? r->engine : t.ref));
            } else if (kind == "ArrayProperty" || kind == "SetProperty" || kind == "OptionalProperty") {
                return !t.args.empty() && type(to, t.args[0]);
            } else if (kind == "MapProperty") {
                return t.args.size() > 1 && type(to, t.args[0]) && type(to, t.args[1]);
            }
            return true;
        };
        std::string enums, structs;
        uint32_t enum_count = 0, struct_count = 0, left_out = 0;
        std::unordered_set<std::string> enum_seen, struct_seen;
        for (const auto& r : m_recs) {
            if (r.is_enum()) {
                if (!enum_seen.insert(r.engine).second) continue;
                std::string values;
                uint16_t n = 0;
                for (const auto& [raw, v] : r.values) {
                    if (!v.is_number_integer() || n == UINT16_MAX) continue;
                    const auto at = raw.rfind("::");
                    put(values, v.is_number_unsigned() ? v.get<uint64_t>() : static_cast<uint64_t>(v.get<int64_t>()));
                    put(values, name(at == std::string::npos ? raw : raw.substr(at + 2)));
                    ++n;
                }
                put(enums, name(r.engine));
                put(enums, n);
                enums += values;
                ++enum_count;
                continue;
            }
            if (!struct_seen.insert(r.engine).second) continue;
            std::string properties;
            uint16_t slots = 0, written = 0;
            for (const auto& f : r.fields) {
                const auto count = static_cast<uint8_t>(std::clamp<int64_t>(f.count, 1, 255));
                if (slots + count > UINT16_MAX) break;
                std::string one;
                put(one, slots);
                put(one, count);
                put(one, name(f.engine));
                // The slot is counted even when the type can not be written, so later ones keep their place.
                if (type(one, f.type)) properties += one, ++written;
                else ++left_out;
                slots = static_cast<uint16_t>(slots + count);
            }
            const Rec* base = named(r.base);
            put(structs, name(r.engine));
            put(structs, r.base.empty() ? int32_t(-1) : name(base ? base->engine : r.base));
            put(structs, slots);
            put(structs, written);
            structs += properties;
            ++struct_count;
        }
        std::string data;
        put(data, static_cast<uint32_t>(names.size()));
        for (const auto& s : names) {
            put(data, static_cast<uint16_t>(s.size()));
            data += s;
        }
        put(data, enum_count);
        data += enums;
        put(data, struct_count);
        data += structs;
        std::string file;
        put(file, uint16_t(0x30C4));
        put(file, uint8_t(4));  // version
        put(file, int32_t(0));  // no package versions
        put(file, uint8_t(0));  // not compressed
        put(file, static_cast<uint32_t>(data.size()));
        put(file, static_cast<uint32_t>(data.size()));
        save("mappings.usmap", file + data, out);
        if (left_out) out.notes.push_back(std::format("The .usmap leaves out {} properties whose type was not verified.", left_out));
    }
};
}

std::unique_ptr<Writer> unreal_writer(const std::filesystem::path& dump, const json& facts, const Formats& formats)
{
    return std::make_unique<UnrealWriter>(dump, facts.is_object() ? facts : json::object(), formats);
}
}
