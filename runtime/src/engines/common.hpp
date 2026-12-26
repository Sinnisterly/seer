#pragma once
// Small helpers shared by the engine adapters.
#include "core/internal.hpp"
#include "core/types.hpp"
#include "core/unity_close.hpp"
#include "loathe/image.hpp"
#include "loathe/json.hpp"
#include "loathe/memory.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <string>
#include <vector>

namespace loathe::engines {

// Feeds a managed bridge's "types" pages to the sink. page(from) is one bridge call, so
// other requests and the game get their turn between pages.
template <class Page>
void read_type_pages(Page&& page, const types::Sink& sink)
{
    for (int64_t from = 0; from >= 0;) {
        if (detail::shutting_down() || detail::unity_closing()) throw std::runtime_error("the game is closing");
        const json reply = page(from);
        for (auto& j : reply.at("types")) {
            types::Type t;
            try {
                t = types::from_json(j);
            } catch (const json::exception&) {
                t = {};
                t.name = j.is_object() && j.contains("name") && j["name"].is_string() ? j["name"].get<std::string>() : "?";
                t.notes.push_back("could not read this type: the bridge sent an unexpected value");
            }
            sink(t);
        }
        const int64_t next = reply.value("next", int64_t{ -1 });
        from = next > from ? next : -1;  // a page that does not advance would loop forever
    }
}

inline json node(const std::string& id, const std::string& name, const std::string& kind, int children, const std::string& note = "", bool active = true)
{
    return { { "id", id }, { "name", name }, { "kind", kind }, { "children", children }, { "note", note }, { "active", active } };
}

inline json member(const std::string& name, const std::string& type, json value, const std::string& kind = "field", bool editable = false)
{
    return { { "name", name }, { "type", type }, { "value", std::move(value) }, { "kind", kind }, { "editable", editable } };
}

inline json section(const std::string& name, json members)
{
    return { { "name", name }, { "members", std::move(members) } };
}

// "0x1A" or 26 from json, with a fallback.
inline int64_t jnum(const json& j, const char* key, int64_t fallback)
{
    if (!j.is_object() || !j.contains(key)) return fallback;
    const json& v = j[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_string())
        if (auto n = util::parse_hex(v.get<std::string>())) return static_cast<int64_t>(*n);
    return fallback;
}

inline uintptr_t ptr_at(uintptr_t a) { return a ? mem::read_ptr(a).value_or(0) : 0; }

template <class T> T val_at(uintptr_t a, T fallback = T{}) { return mem::read<T>(a).value_or(fallback); }

// Where a function goes: its direct calls, and the jumps that leave it (tail calls).
inline std::vector<uintptr_t> calls_from(const Image& img, uintptr_t func)
{
    std::vector<uintptr_t> out;
    const auto end = img.func_end(func);
    if (!end) return out;
    for (auto& [target, is_call] : img.branches(func, *end))
        if (img.in_code(target) && (is_call || target < func || target >= *end) && std::find(out.begin(), out.end(), target) == out.end())
            out.push_back(target);
    return out;
}

// The loaded module that holds an address.
inline std::optional<scan::Module> module_at(uintptr_t a)
{
    for (auto& m : scan::modules())
        if (a >= m.base && a - m.base < m.size) return m;
    return std::nullopt;
}

// "Game.exe+0x1E40", or the plain address outside every module.
inline std::string place(uintptr_t a)
{
    const auto m = module_at(a);
    return m ? m->name + "+" + util::hex(a - m->base) : util::hex(a);
}

template <class T> json read_json(uintptr_t addr)
{
    auto v = mem::read<T>(addr);
    if (!v) return nullptr;
    if constexpr (std::is_same_v<T, bool>) return *v;
    else return json(*v);
}

// Reads a primitive of a named type at addr. Returns null when unreadable or unknown.
inline json read_typed(uintptr_t addr, const std::string& type)
{
    auto t = util::lower(type);
    if (t == "bool" || t == "boolean") {
        auto v = mem::read<uint8_t>(addr);
        return v ? json(*v != 0) : json();
    }
    if (t == "int8" || t == "sbyte") return read_json<int8_t>(addr);
    if (t == "uint8" || t == "byte") return read_json<uint8_t>(addr);
    if (t == "int16" || t == "short") return read_json<int16_t>(addr);
    if (t == "uint16" || t == "ushort" || t == "char") return read_json<uint16_t>(addr);
    if (t == "int32" || t == "int" || t == "enum") return read_json<int32_t>(addr);
    if (t == "uint32" || t == "uint") return read_json<uint32_t>(addr);
    if (t == "int64" || t == "long") return read_json<int64_t>(addr);
    if (t == "uint64" || t == "ulong") return read_json<uint64_t>(addr);
    if (t == "float" || t == "single") return read_json<float>(addr);
    if (t == "double") return read_json<double>(addr);
    if (t == "ptr" || t == "pointer" || t == "object") {
        auto v = mem::read_ptr(addr);
        return v ? json(util::hex(*v)) : json();
    }
    return nullptr;
}

// Writes a primitive of a named type. Returns false for unknown types or bad memory.
inline bool write_typed(uintptr_t addr, const std::string& type, const json& v)
{
    auto t = util::lower(type);
    auto num = [&]() -> double {
        if (v.is_boolean()) return v.get<bool>() ? 1 : 0;
        if (v.is_number()) return v.get<double>();
        if (v.is_string()) {
            auto s = v.get<std::string>();
            if (s == "true") return 1;
            if (s == "false") return 0;
            return std::stod(s);
        }
        throw std::runtime_error("expected a number");
    };
    if (t == "bool" || t == "boolean") return mem::write<uint8_t>(addr, num() != 0);
    if (t == "int8" || t == "sbyte") return mem::write<int8_t>(addr, (int8_t)num());
    if (t == "uint8" || t == "byte") return mem::write<uint8_t>(addr, (uint8_t)num());
    if (t == "int16" || t == "short") return mem::write<int16_t>(addr, (int16_t)num());
    if (t == "uint16" || t == "ushort" || t == "char") return mem::write<uint16_t>(addr, (uint16_t)num());
    if (t == "int32" || t == "int" || t == "enum") return mem::write<int32_t>(addr, (int32_t)num());
    if (t == "uint32" || t == "uint") return mem::write<uint32_t>(addr, (uint32_t)num());
    // 64-bit integers must not pass through a double.
    if (t == "int64" || t == "long")
        return mem::write<int64_t>(addr, v.is_number_integer() ? v.get<int64_t>() : v.is_string() ? std::stoll(v.get<std::string>()) : (int64_t)num());
    if (t == "uint64" || t == "ulong")
        return mem::write<uint64_t>(addr, v.is_number_integer() ? v.get<uint64_t>() : v.is_string() ? std::stoull(v.get<std::string>()) : (uint64_t)num());
    if (t == "float" || t == "single") return mem::write<float>(addr, (float)num());
    if (t == "double") return mem::write<double>(addr, num());
    return false;
}

// Raw qword view of an object, for finding fields by hand in engines we cannot reflect.
inline json raw_rows(uintptr_t addr, size_t bytes)
{
    json rows = json::array();
    for (size_t off = 0; off < bytes; off += sizeof(uintptr_t)) {
        auto v = mem::read<uintptr_t>(addr + off);
        json r = member(util::hex(off), "raw", v ? json(util::hex(*v)) : json("??"));
        r["offset"] = util::hex(off);
        r["address"] = util::hex(addr + off);
        rows.push_back(r);
    }
    return rows;
}

// Pairs that read as alike but do the opposite job.
inline bool opposite(const std::string& a, const std::string& b)
{
    auto swapped = [](const std::string& x, const std::string& y) {
        if (x.starts_with("get") && y.starts_with("set")) return true;
        return x.find("max") != std::string::npos && x.find("min") == std::string::npos &&
               y.find("min") != std::string::npos && y.find("max") == std::string::npos;
    };
    return swapped(a, b) || swapped(b, a);
}

// Picks the closest name for a renamed member. Empty when nothing is close enough
// or when two names are equally close. A long shared prefix counts as close.
template <class Names> std::string closest(const std::string& want, const Names& names)
{
    std::string best;
    size_t best_d = SIZE_MAX;
    bool tie = false;
    auto lw = util::lower(want);
    std::vector<std::string> seen;
    for (const auto& n : names) {
        if (std::find(seen.begin(), seen.end(), n) != seen.end()) continue;
        seen.push_back(n);
        auto ln = util::lower(n);
        // A one letter (obfuscated) name is inside almost any other, and nobody would approve it.
        if ((ln.size() < 2 && lw.size() > 1) || opposite(lw, ln)) continue;
        size_t d = util::edit_distance(lw, ln);
        if (ln.find(lw) != std::string::npos || lw.find(ln) != std::string::npos) d = std::min<size_t>(d, 1);
        size_t p = 0;
        while (p < lw.size() && p < ln.size() && lw[p] == ln[p]) p++;
        if (p >= std::max<size_t>(4, std::min(lw.size(), ln.size()) / 2)) d = std::min<size_t>(d, 2);
        if (d < best_d) best_d = d, best = n, tie = false;
        else if (d == best_d) tie = true;
    }
    size_t limit = std::max<size_t>(2, want.size() / 3);
    return best_d <= limit && !tie ? best : std::string();
}

// A feature ref may name an entry of the "unity" section ({"binding":"Player.Health"}).
// Merges that entry in, using the healed member name when a repair renamed it.
inline json expand_binding(const json& ref, const std::string& section_name)
{
    if (!ref.contains("binding") || !ref["binding"].is_string()) return ref;
    std::string name = ref["binding"].get<std::string>();
    json sec = targets::section(section_name);
    json out = sec.contains(name) && sec[name].is_object() ? sec[name] : json::object();
    if (auto t = targets::get(name); t && t->extra.contains("entry"))
        for (auto& [k, v] : t->extra["entry"].items()) out[k] = v;
    for (auto& [k, v] : ref.items())
        if (k != "binding") out[k] = v;
    return out;
}

}
