#include "self/il2cpp_writers.hpp"
#include "self/metadata_layout.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <unordered_map>

namespace loathe::self {

std::string c_name(std::string_view name)
{
    static const std::set<std::string_view> reserved = {
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern", "float", "for", "goto",
        "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch",
        "typedef", "union", "unsigned", "void", "volatile", "while", "bool", "true", "false", "class", "new", "delete", "this",
        "template", "operator", "private", "public", "protected", "namespace", "virtual", "near", "far", "asm",
        "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t", "int64_t", "uint64_t", "Il2CppClass", "MethodInfo",
    };
    // Microsoft's compiler keeps these with one or two underscores in front, so theirs goes at the end.
    static const std::set<std::string_view> microsoft = {
        "int8", "int16", "int32", "int64", "leave", "try", "except", "finally", "asm", "based", "cdecl", "stdcall", "fastcall", "thiscall",
        "vectorcall", "clrcall", "declspec", "event", "hook", "unhook", "raise", "if_exists", "if_not_exists", "inline", "forceinline",
        "interface", "super", "uuidof", "noop", "assume", "alignof", "restrict", "ptr32", "ptr64", "unaligned", "w64", "typeof",
    };
    std::string out;
    for (char c : name) out += isalnum((unsigned char)c) || c == '_' ? c : '_';
    if (out.empty() || isdigit((unsigned char)out[0]) || reserved.count(out)) out.insert(0, "_");
    if (out[0] == '_' && microsoft.count(std::string_view(out).substr(out.starts_with("__") ? 2 : 1))) out += '_';
    return out;
}

namespace {

std::string dumped(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

struct Member
{
    std::string type, name;
    int64_t offset, size;
};

struct Layout
{
    std::string name, base, underlying, full;
    bool value = false, open_generic = false;
    int64_t size = -1;
    std::vector<Member> fields, statics;
    std::vector<std::pair<std::string, int64_t>> values;  // enums only
    int64_t c_size = -1;  // of the emitted struct, -1 until written
};

class Il2cppWriter : public Writer
{
public:
    Il2cppWriter(const std::filesystem::path& dump, const json& facts) : m_dump(dump), m_facts(facts), m_script(dump, "il2cpp/script.json")
    {
        m_script.write("{\"ScriptMethod\": [");
    }

    void add(const types::Type& t) override
    {
        for (auto& m : t.methods) {
            if (m.rva < 0) continue;
            m_script.write((m_addresses.empty() ? "\n" : ",\n") +
                           dumped({ { "Address", m.rva }, { "Name", t.full() + "$$" + m.name }, { "Signature", m.signature } }));
            m_addresses.push_back(m.rva);
        }
        for (auto& m : t.methods) {
            values_in(m.signature);
        }
        const json& x = t.extra;
        if (!x.is_object() || !x.contains("c_name")) return;
        Layout l;
        l.name = x["c_name"];
        l.base = x.value("c_base", "");
        l.full = t.full();
        l.value = t.kind == "struct";
        l.open_generic = t.name.find('`') != std::string::npos;
        l.size = t.size;
        if (t.kind == "enum") {
            l.underlying = x.value("c_underlying", "int32_t");
            l.c_size = t.size > 0 ? t.size : 4;
            for (auto& v : t.values)
                if (v.value.is_number_integer() && v.value >= INT32_MIN && v.value <= INT32_MAX) l.values.push_back({ v.name, v.value.get<int64_t>() });
        }
        for (auto& f : t.fields) {
            if (f.is_const || f.offset < 0) continue;
            // Without a C type the field is still listed, as plain bytes.
            Member m{ f.extra.is_object() ? f.extra.value("c_type", "") : "", f.name, f.offset, f.size };
            values_in(m.type);
            (f.is_static ? l.statics : l.fields).push_back(std::move(m));
        }
        m_by_name[l.name] = m_types.size();
        m_types.push_back(std::move(l));
    }

    void finish(Written& out) override
    {
        script(out);
        header(out);
        try {
            strings(out);
        } catch (const std::exception& e) {
            out.notes.push_back(std::string("stringliteral.json was not written: ") + e.what());
        }
    }

private:
    std::filesystem::path m_dump;
    json m_facts;
    Stream m_script;
    std::vector<int64_t> m_addresses;
    std::vector<Layout> m_types;
    std::unordered_map<std::string, size_t> m_by_name;
    std::set<int64_t> m_values;  // sizes of the Il2CppValue_N stand-ins in use

    void values_in(const std::string& text)
    {
        for (size_t at = text.find("Il2CppValue_"); at != std::string::npos; at = text.find("Il2CppValue_", at + 1))
            m_values.insert(std::strtoll(text.c_str() + at + 12, nullptr, 10));
    }

    void script(Written& out)
    {
        std::sort(m_addresses.begin(), m_addresses.end());
        m_addresses.erase(std::unique(m_addresses.begin(), m_addresses.end()), m_addresses.end());
        m_script.write("],\n\"Addresses\": " + dumped(json(m_addresses)));
        for (const char* key : { "ScriptString", "ScriptMetadata", "ScriptMetadataMethod" }) {
            m_script.write(std::format(",\n\"{}\": [", key));
            const json list = m_facts.value(key, json::array());
            for (size_t i = 0; i < list.size(); i++) m_script.write((i ? ",\n" : "\n") + dumped(list[i]));
            m_script.write("]");
        }
        m_script.write("}\n");
        m_script.finish(out);
    }

    // ---- il2cpp.h -----------------------------------------------------------

    // The size of a member written as this C type, or -1 to write plain bytes.
    int64_t size_of(Stream& h, const std::string& type, std::set<std::string>& open)
    {
        if (type.ends_with('*')) return sizeof(void*);
        if (type == "bool" || type == "int8_t" || type == "uint8_t") return 1;
        if (type == "int16_t" || type == "uint16_t") return 2;
        if (type == "int32_t" || type == "uint32_t" || type == "float") return 4;
        if (type == "int64_t" || type == "uint64_t" || type == "double") return 8;
        if (type.starts_with("Il2CppValue_")) return std::strtoll(type.c_str() + 12, nullptr, 10);
        if (!type.ends_with("_o")) return -1;
        auto it = m_by_name.find(type.substr(0, type.size() - 2));
        if (it == m_by_name.end()) return -1;
        Layout& l = m_types[it->second];
        if (!l.underlying.empty()) return l.c_size;
        if (!l.value) return -1;
        // Written where first needed. A struct that holds itself cannot be real, so it stays bytes.
        if (l.c_size < 0 && open.insert(l.name).second) l.c_size = body(h, l.name + "_o", l.fields, 0, l.size, open, l.full);
        return l.c_size;
    }

    // One struct with explicit padding, so no compiler's alignment rules matter. Returns its size.
    int64_t body(Stream& h, const std::string& name, std::vector<Member> members, int64_t at, int64_t total,
                 std::set<std::string>& open, const std::string& note)
    {
        std::stable_sort(members.begin(), members.end(), [](const Member& a, const Member& b) { return a.offset < b.offset; });
        // Embedded structs are written first, so size them before this struct starts.
        std::vector<int64_t> sizes;
        for (auto& m : members) sizes.push_back(size_of(h, m.type, open));
        std::string s = std::format("// {}\nstruct {}\n{{\n", note, name);
        if (at) s += "    Il2CppClass* klass;\n    void* monitor;\n";
        std::set<std::string> used = { "klass", "monitor" };
        const int64_t start = at;
        auto pad = [&](int64_t to) {
            if (to > at) s += std::format("    uint8_t _pad_{:X}[0x{:X}];\n", at, to - at);
        };
        for (size_t i = 0; i < members.size(); i++) {
            const Member& m = members[i];
            std::string n = c_name(m.name);
            if (m.offset < at || m.size <= 0 || m.size > 0x100000) {
                s += std::format("    // {} at 0x{:X} is left out: {}\n", n, m.offset, m.size <= 0 ? "its size is unknown" : "it overlaps another field");
                continue;
            }
            while (!used.insert(n).second) n += std::format("_{:X}", m.offset);
            pad(m.offset);
            if (sizes[i] == m.size) s += std::format("    {} {};  // 0x{:X}\n", m.type, n, m.offset);
            else s += std::format("    uint8_t {}[0x{:X}];  // 0x{:X}\n", n, m.size, m.offset);
            at = m.offset + m.size;
        }
        if (total > at && total - start < 0x1000000) {
            pad(total);
            at = total;
        }
        if (!at) s += "    uint8_t _empty[1];\n", at = 1;
        h.write(s + "};\n\n");
        return at;
    }

    void header(Written& out)
    {
        Stream h(m_dump, "il2cpp/il2cpp.h");
        h.write("// C structs for this game build, made by Seer from the running game's field offsets.\n"
                "// In your own C project, build with /std:c11 or later.\n"
                "#ifdef __STDC_VERSION__\n#include <stdbool.h>\n#endif\n"
                "typedef signed char int8_t;\ntypedef unsigned char uint8_t;\ntypedef short int16_t;\ntypedef unsigned short uint16_t;\n"
                "typedef int int32_t;\ntypedef unsigned int uint32_t;\ntypedef long long int64_t;\ntypedef unsigned long long uint64_t;\n\n"
                "typedef struct Il2CppClass Il2CppClass;\ntypedef struct MethodInfo MethodInfo;\n"
                "typedef struct Il2CppObject_o Il2CppObject_o;\ntypedef struct Il2CppString_o Il2CppString_o;\ntypedef struct Il2CppArray_o Il2CppArray_o;\n\n"
                "#pragma pack(push, 1)\n\n"
                "struct Il2CppObject_o { Il2CppClass* klass; void* monitor; };\n"
                "struct Il2CppString_o { Il2CppClass* klass; void* monitor; int32_t length; uint16_t chars[1]; };\n");
        h.write(std::format("struct Il2CppArray_o {{ Il2CppClass* klass; void* monitor; void* bounds; {} max_length; }};\n\n",
                            sizeof(void*) == 8 ? "uint64_t" : "uint32_t"));
        for (int64_t n : m_values)
            if (n > 0 && n < 0x100000) h.write(std::format("typedef struct Il2CppValue_{0} {{ uint8_t bytes[{0}]; }} Il2CppValue_{0};\n", n));
        for (auto& l : m_types) {
            if (!l.underlying.empty()) {
                h.write(std::format("// {}\ntypedef {} {}_o;\n", l.full, l.underlying, l.name));
                std::set<std::string> used;
                std::string values;
                for (auto& [n, v] : l.values) {
                    std::string one = l.name + "__" + c_name(n);
                    // -2147483648 is not an int in C.
                    if (used.insert(one).second) values += std::format("    {} = {},\n", one, v == INT32_MIN ? "(-2147483647 - 1)" : std::to_string(v));
                }
                if (!values.empty()) h.write("enum\n{\n" + values + "};\n");
                continue;
            }
            h.write(std::format("typedef struct {0}_o {0}_o;\n", l.name));
            if (!l.statics.empty()) h.write(std::format("typedef struct {0}_StaticFields {0}_StaticFields;\n", l.name));
        }
        h.write("\n");
        std::set<std::string> open;
        for (auto& l : m_types) {
            if (!l.underlying.empty()) continue;
            // An open generic type has no offsets of its own.
            if (l.value) size_of(h, l.name + "_o", open);
            else {
                std::vector<Member> all;
                const Layout* c = &l;
                for (int depth = 0; c && depth < 64; depth++) {
                    if (!c->open_generic) all.insert(all.end(), c->fields.begin(), c->fields.end());
                    auto it = m_by_name.find(c->base);
                    c = it == m_by_name.end() ? nullptr : &m_types[it->second];
                }
                body(h, l.name + "_o", std::move(all), 2 * sizeof(void*), l.open_generic ? -1 : l.size, open, l.full);
            }
            if (!l.statics.empty()) body(h, l.name + "_StaticFields", l.statics, 0, -1, open, l.full + ", static fields");
        }
        h.write("#pragma pack(pop)\n");
        h.finish(out);
    }

    // ---- stringliteral.json -------------------------------------------------

    void strings(Written& out)
    {
        const auto exe = paths::exe_path();
        const auto src = exe.parent_path() / (exe.stem().wstring() + L"_Data") / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat";
        std::error_code ec;
        const auto length = std::filesystem::file_size(src, ec);
        if (ec) throw std::runtime_error("global-metadata.dat was not found in the game's data folder.");
        if (length > 512ull * 1024 * 1024) throw std::runtime_error("global-metadata.dat is larger than 512 MB.");
        std::string data(static_cast<size_t>(length), 0), how;
        std::ifstream in(src, std::ios::binary);
        if (!in.read(data.data(), static_cast<std::streamsize>(data.size()))) throw std::runtime_error("global-metadata.dat could not be read.");
        data = metadata::restore(std::move(data), how);
        if (data.empty()) throw std::runtime_error("global-metadata.dat is encrypted or changed in a way Seer cannot undo.");

        std::unordered_map<std::string, int64_t> loaded;
        for (auto& s : m_facts.value("ScriptString", json::array())) loaded.emplace(s.value("Value", ""), s.value("Address", int64_t(0)));
        Stream file(m_dump, "il2cpp/stringliteral.json");
        file.write("[");
        bool first = true;
        metadata::string_literals(data, [&](std::string_view value) {
            json one = { { "value", std::string(value) } };
            if (auto it = loaded.find(std::string(value)); it != loaded.end()) one["address"] = util::hex(static_cast<uintptr_t>(it->second));
            file.write((first ? "\n" : ",\n") + dumped(one));
            first = false;
        });
        file.write("]\n");
        file.finish(out);
    }
};

}

std::unique_ptr<Writer> make_il2cpp_writer(const std::filesystem::path& dump, const json& facts)
{
    return std::make_unique<Il2cppWriter>(dump, facts);
}

}
