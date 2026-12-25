#include "core/types.hpp"

namespace loathe::types {
namespace {
void put(json& j, const char* key, const std::string& v) { if (!v.empty()) j[key] = v; }
void put(json& j, const char* key, bool v) { if (v) j[key] = true; }
void put(json& j, const char* key, const json& v) { if (!v.is_null() && !v.empty()) j[key] = v; }
void place(json& j, int64_t offset, int64_t size)
{
    if (offset >= 0) j["offset"] = offset;
    if (size > 0) j["size"] = size;
}

template <class T, class F>
void list(json& j, const char* key, const std::vector<T>& from, F&& one)
{
    if (from.empty()) return;
    json& out = j[key] = json::array();
    for (auto& v : from) out.push_back(one(v));
}
}

json to_json(const Type& t)
{
    json j = { { "kind", t.kind }, { "name", t.name } };
    put(j, "module", t.module);
    put(j, "namespace", t.ns);
    put(j, "path", t.path);
    put(j, "native", t.native);
    put(j, "base", t.base);
    put(j, "underlying", t.underlying);
    if (t.size >= 0) j["size"] = t.size;
    if (t.align > 0) j["align"] = t.align;
    put(j, "extra", t.extra);
    auto same = [](const std::string& s) { return s; };
    list(j, "interfaces", t.interfaces, same);
    list(j, "notes", t.notes, same);
    list(j, "values", t.values, [](const EnumValue& v) { return json{ { "name", v.name }, { "value", v.value } }; });
    list(j, "events", t.events, [](auto& e) { return json{ { "type", e.first }, { "name", e.second } }; });
    list(j, "fields", t.fields, [](const Field& f) {
        json r = { { "type", f.type }, { "name", f.name } };
        place(r, f.offset, f.size);
        if (f.count > 1) r["count"] = f.count;
        if (f.mask) r["mask"] = f.mask;
        put(r, "access", f.access);
        put(r, "static", f.is_static);
        put(r, "const", f.is_const);
        put(r, "value", f.value);
        put(r, "extra", f.extra);
        return r;
    });
    list(j, "properties", t.properties, [](const Property& p) {
        json r = { { "type", p.type }, { "name", p.name } };
        put(r, "access", p.access);
        put(r, "get", p.get);
        put(r, "set", p.set);
        put(r, "static", p.is_static);
        return r;
    });
    list(j, "methods", t.methods, [&](const Method& m) {
        json r = { { "name", m.name } };
        put(r, "returns", m.ret);
        put(r, "access", m.access);
        if (m.rva >= 0) r["rva"] = m.rva;
        put(r, "static", m.is_static);
        put(r, "virtual", m.is_virtual);
        put(r, "abstract", m.is_abstract);
        put(r, "constructor", m.constructor);
        put(r, "signature", m.signature);
        put(r, "extra", m.extra);
        list(r, "flags", m.flags, same);
        list(r, "params", m.params, [](const Param& p) {
            json q = { { "type", p.type }, { "name", p.name } };
            place(q, p.offset, p.size);
            put(q, "out", p.out);
            put(q, "return", p.returns);
            put(q, "extra", p.extra);
            return q;
        });
        return r;
    });
    return j;
}

Type from_json(const json& j)
{
    // C# sends null for a name that a compiler-made member does not have.
    auto str = [](const json& o, const char* key) { return o.contains(key) && o[key].is_null() ? std::string() : o.value(key, std::string()); };
    auto yes = [](const json& o, const char* key) { return o.value(key, false); };
    auto num = [](const json& o, const char* key, int64_t none) { return o.value(key, none); };
    auto obj = [](const json& o, const char* key) { return o.value(key, json()); };
    auto each = [](const json& o, const char* key, auto&& one) {
        if (auto it = o.find(key); it != o.end())
            for (auto& v : *it) one(v);
    };
    Type t;
    t.kind = j.value("kind", t.kind);
    t.name = j.at("name").get<std::string>();
    t.module = str(j, "module");
    t.ns = str(j, "namespace");
    t.path = str(j, "path");
    t.native = str(j, "native");
    t.base = str(j, "base");
    t.underlying = str(j, "underlying");
    t.size = num(j, "size", -1);
    t.align = num(j, "align", 0);
    t.extra = obj(j, "extra");
    each(j, "interfaces", [&](const json& v) { t.interfaces.push_back(v.get<std::string>()); });
    each(j, "notes", [&](const json& v) { t.notes.push_back(v.get<std::string>()); });
    each(j, "values", [&](const json& v) { t.values.push_back({ str(v, "name"), v.at("value") }); });
    each(j, "events", [&](const json& v) { t.events.emplace_back(str(v, "type"), str(v, "name")); });
    each(j, "fields", [&](const json& v) {
        t.fields.push_back({ .type = str(v, "type"), .name = str(v, "name"), .access = str(v, "access"), .offset = num(v, "offset", -1),
                             .size = num(v, "size", 0), .count = num(v, "count", 1), .mask = v.value("mask", 0u),
                             .is_static = yes(v, "static"), .is_const = yes(v, "const"), .value = str(v, "value"), .extra = obj(v, "extra") });
    });
    each(j, "properties", [&](const json& v) {
        t.properties.push_back({ str(v, "type"), str(v, "name"), str(v, "access"), yes(v, "get"), yes(v, "set"), yes(v, "static") });
    });
    each(j, "methods", [&](const json& v) {
        Method m{ .ret = str(v, "returns"), .name = str(v, "name"), .access = str(v, "access"), .rva = num(v, "rva", -1),
                  .is_static = yes(v, "static"), .is_virtual = yes(v, "virtual"), .is_abstract = yes(v, "abstract"),
                  .constructor = yes(v, "constructor"), .signature = str(v, "signature"), .extra = obj(v, "extra") };
        each(v, "flags", [&](const json& f) { m.flags.push_back(f.get<std::string>()); });
        each(v, "params", [&](const json& p) {
            m.params.push_back({ str(p, "type"), str(p, "name"), num(p, "offset", -1), num(p, "size", 0), yes(p, "out"), yes(p, "return"), obj(p, "extra") });
        });
        t.methods.push_back(std::move(m));
    });
    return t;
}
}
