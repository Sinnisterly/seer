#include "loathe/symbols.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <map>
#include <mutex>

namespace loathe::symbols {

namespace {
std::mutex g_mutex;
std::map<std::string, Struct, std::less<>> g_structs;

struct TypeRow { Type t; const char* name; size_t size; };
constexpr TypeRow kTypes[] = {
    { Type::I8, "int8", 1 },   { Type::U8, "uint8", 1 },   { Type::I16, "int16", 2 },  { Type::U16, "uint16", 2 },
    { Type::I32, "int32", 4 }, { Type::U32, "uint32", 4 }, { Type::I64, "int64", 8 },  { Type::U64, "uint64", 8 },
    { Type::F32, "float", 4 }, { Type::F64, "double", 8 }, { Type::Bool, "bool", 1 },  { Type::Ptr, "ptr", sizeof(void*) },
    { Type::CStr, "string", 0 }, { Type::WStr, "wstring", 0 }, { Type::Bytes, "bytes", 0 },
};
}

void add(Struct s)
{
    std::lock_guard lock(g_mutex);
    std::string name = s.name;
    g_structs[name] = std::move(s);
}

const Struct* find(std::string_view name)
{
    std::lock_guard lock(g_mutex);
    auto it = g_structs.find(name);
    return it == g_structs.end() ? nullptr : &it->second;
}

std::vector<std::string> names()
{
    std::lock_guard lock(g_mutex);
    std::vector<std::string> out;
    for (auto& [n, s] : g_structs) out.push_back(n);
    return out;
}

void load_from(const json& section)
{
    if (!section.is_object()) return;
    for (auto& [name, def] : section.items()) {
        try {
            if (!def.is_object() || !def.contains("fields") || !def["fields"].is_object()) {
                log::warn("Symbols", "Struct {} has no fields, skipped", name);
                continue;
            }
            Struct s;
            s.name = name;
            s.size = (uint32_t)util::parse_hex(def.value("size", "0")).value_or(0);
            for (auto& [fname, f] : def["fields"].items()) {
                // "health": "0x40 float"  or  {"offset":"0x40","type":"float"}
                std::string off, type;
                uint32_t size = 0;
                if (f.is_string()) {
                    auto parts = util::split(f.get<std::string>(), ' ');
                    off = parts[0];
                    type = parts.size() > 1 ? parts[1] : "int32";
                } else if (f.is_object()) {
                    off = f.value("offset", "");
                    type = f.value("type", "int32");
                    size = f.value("size", 0u);
                }
                auto o = util::parse_hex(off);
                auto t = type_from(type);
                if (!o || !t) {
                    log::warn("Symbols", "Field {}.{} is not valid, skipped", name, fname);
                    continue;
                }
                s.fields.push_back({ fname, (uint32_t)*o, *t, size });
            }
            std::sort(s.fields.begin(), s.fields.end(), [](auto& a, auto& b) { return a.offset < b.offset; });
            add(std::move(s));
        } catch (const std::exception& e) {
            log::warn("Symbols", "Struct {} is not valid, skipped: {}", name, e.what());
        }
    }
}

size_t type_size(Type t)
{
    for (auto& r : kTypes) if (r.t == t) return r.size;
    return 0;
}

const char* type_name(Type t)
{
    for (auto& r : kTypes) if (r.t == t) return r.name;
    return "?";
}

std::optional<Type> type_from(std::string_view name)
{
    std::string n = util::lower(name);
    if (n == "int") n = "int32";
    if (n == "f32") n = "float";
    if (n == "f64") n = "double";
    if (n == "pointer") n = "ptr";
    for (auto& r : kTypes) if (n == r.name) return r.t;
    return std::nullopt;
}

json read_value(uintptr_t addr, Type t, uint32_t size)
{
    switch (t) {
    case Type::I8: if (auto v = mem::read<int8_t>(addr)) return *v; break;
    case Type::U8: if (auto v = mem::read<uint8_t>(addr)) return *v; break;
    case Type::I16: if (auto v = mem::read<int16_t>(addr)) return *v; break;
    case Type::U16: if (auto v = mem::read<uint16_t>(addr)) return *v; break;
    case Type::I32: if (auto v = mem::read<int32_t>(addr)) return *v; break;
    case Type::U32: if (auto v = mem::read<uint32_t>(addr)) return *v; break;
    case Type::I64: if (auto v = mem::read<int64_t>(addr)) return *v; break;
    case Type::U64: if (auto v = mem::read<uint64_t>(addr)) return *v; break;
    case Type::F32: if (auto v = mem::read<float>(addr)) return *v; break;
    case Type::F64: if (auto v = mem::read<double>(addr)) return *v; break;
    case Type::Bool: if (auto v = mem::read<uint8_t>(addr)) return *v != 0; break;
    case Type::Ptr: if (auto v = mem::read<uintptr_t>(addr)) return util::hex(*v); break;
    case Type::CStr: if (mem::readable(addr, 1)) return mem::read_cstr(addr, size ? size : 256); break;
    case Type::WStr: if (mem::readable(addr, 2)) return mem::read_wstr(addr, size ? size : 256); break;
    case Type::Bytes: {
        std::vector<uint8_t> b(size ? size : 16);
        if (mem::read(addr, b.data(), b.size())) return util::hex_bytes(b.data(), b.size());
        break;
    }
    }
    return nullptr;
}

template <class T> static bool put(uintptr_t addr, const json& v)
{
    T x{};
    if (v.is_number()) x = v.get<T>();
    else if (v.is_boolean()) x = static_cast<T>(v.get<bool>());
    else if (v.is_string()) {
        std::string s = v.get<std::string>();
        try {
            if constexpr (std::is_floating_point_v<T>) x = static_cast<T>(std::stod(s));
            else if (s.rfind("0x", 0) == 0 || s.rfind("0X", 0) == 0) x = static_cast<T>(util::parse_hex(s).value_or(0));
            else if constexpr (std::is_unsigned_v<T>) x = static_cast<T>(std::stoull(s));
            else x = static_cast<T>(std::stoll(s));
        } catch (...) {
            return false;
        }
    } else return false;
    return mem::write(addr, x);
}

bool write_value(uintptr_t addr, Type t, const json& value)
{
    switch (t) {
    case Type::I8: return put<int8_t>(addr, value);
    case Type::U8: return put<uint8_t>(addr, value);
    case Type::I16: return put<int16_t>(addr, value);
    case Type::U16: return put<uint16_t>(addr, value);
    case Type::I32: return put<int32_t>(addr, value);
    case Type::U32: return put<uint32_t>(addr, value);
    case Type::I64: return put<int64_t>(addr, value);
    case Type::U64: return put<uint64_t>(addr, value);
    case Type::F32: return put<float>(addr, value);
    case Type::F64: return put<double>(addr, value);
    case Type::Bool: {
        bool b = value.is_boolean() ? value.get<bool>() : (value.is_number() ? value.get<double>() != 0 : value == "true");
        uint8_t x = b ? 1 : 0;
        return mem::write(addr, x);
    }
    case Type::Ptr: return put<uintptr_t>(addr, value);
    case Type::Bytes: {
        if (!value.is_string()) return false;
        std::vector<uint8_t> bytes;
        for (auto& tok : util::split(value.get<std::string>(), ' ')) {
            if (tok.empty()) continue;
            auto b = util::parse_hex(tok);
            if (!b || *b > 0xFF) return false;
            bytes.push_back((uint8_t)*b);
        }
        return !bytes.empty() && mem::write(addr, bytes.data(), bytes.size());
    }
    case Type::CStr: {
        if (!value.is_string()) return false;
        std::string s = value.get<std::string>();
        return mem::write(addr, s.c_str(), s.size() + 1);
    }
    case Type::WStr: {
        if (!value.is_string()) return false;
        std::wstring w = util::widen(value.get<std::string>());
        return mem::write(addr, w.c_str(), (w.size() + 1) * 2);
    }
    }
    return false;
}

}
