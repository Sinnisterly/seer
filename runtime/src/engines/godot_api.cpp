#include "engines/godot_api.hpp"

#include "loathe/guard.hpp"
#include "loathe/memory.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>

namespace loathe::engines::godot {

namespace {

struct CallError { int32_t error, argument, expected; };
struct VersionInfo { uint32_t major, minor, patch; const char* text; };

struct Api
{
    void (*get_godot_version)(VersionInfo*);
    void (*variant_new_nil)(void*);
    void (*variant_construct)(int, void*, const void* const*, int32_t, CallError*);
    void (*variant_new_copy)(void*, const void*);
    void (*variant_destroy)(void*);
    int32_t (*variant_get_type)(const void*);
    void (*variant_call)(void*, const void*, const void* const*, int64_t, void*, CallError*);
    void (*variant_get_indexed)(const void*, int64_t, void*, uint8_t*, uint8_t*);
    void (*variant_set_indexed)(void*, int64_t, const void*, uint8_t*, uint8_t*);
    void (*variant_get_keyed)(const void*, const void*, void*, uint8_t*);
    void (*variant_set_keyed)(void*, const void*, const void*, uint8_t*);
    void (*variant_get_named)(const void*, const void*, void*, uint8_t*);
    void (*variant_set_named)(void*, const void*, const void*, uint8_t*);
    void (*variant_stringify)(const void*, void*);
    void (*string_new_with_utf8_chars_and_len)(void*, const char*, int64_t);
    int64_t (*string_to_utf8_chars)(const void*, char*, int64_t);
    void (*(*get_variant_from_type_constructor)(int32_t))(void*, void*);
    void (*(*get_variant_to_type_constructor)(int32_t))(void*, void*);
    void (*(*variant_get_ptr_destructor)(int32_t))(void*);
    void (*(*variant_get_ptr_constructor)(int32_t, int32_t))(void*, const void* const*);
    void* (*global_get_singleton)(const void*);
    void* (*object_get_instance_from_id)(uint64_t);
};
Api g{};

// A Godot String, StringName or NodePath: one pointer each.
struct Text
{
    void* p = nullptr;
    Type type;
    explicit Text(const std::string& s, Type t = StringName) : type(t)
    {
        if (t == String) { g.string_new_with_utf8_chars_and_len(&p, s.data(), (int64_t)s.size()); return; }
        Text str(s, String);
        const void* args[] = { &str.p };
        g.variant_get_ptr_constructor(t, 2)(&p, args);  // constructor 2 takes a String
    }
    ~Text() { if (auto d = g.variant_get_ptr_destructor(type)) d(&p); }
    Text(const Text&) = delete;
    Text& operator=(const Text&) = delete;
};

bool is_name(const std::string& s)
{
    return s.size() > 5 && s.find('_') != std::string::npos && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789") == std::string::npos;
}

uint32_t u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

// Every instruction in [a, b) that loads an address, in order: (where, address).
// With img, also code addresses loaded through a pointer (some builds, 4.3 for one, do that).
std::vector<std::pair<uintptr_t, uintptr_t>> loads(uintptr_t a, uintptr_t b, const Image* img = nullptr)
{
    std::vector<std::pair<uintptr_t, uintptr_t>> out;
    std::vector<uint8_t> buf(b - a);
    if (!mem::read(a, buf.data(), buf.size())) return out;
    const uint8_t* p = buf.data();
    for (size_t i = 0; i + 8 <= buf.size(); i++) {
        if constexpr (sizeof(void*) == 8) {
            if ((p[i] == 0x48 || p[i] == 0x4C) && p[i + 1] == 0x8D && (p[i + 2] & 0xC7) == 0x05)  // lea r64, [rip+x]
                out.push_back({ a + i, a + i + 7 + (int32_t)u32(p + i + 3) });
            uintptr_t f = 0;
            if (img && (p[i] == 0x48 || p[i] == 0x4C) && p[i + 1] == 0x8B && (p[i + 2] & 0xC7) == 0x05  // mov r64, [rip+x]
                && mem::read(a + i + 7 + (int32_t)u32(p + i + 3), &f, sizeof f) && img->in_code(f))
                out.push_back({ a + i, f });
        } else {
            if (p[i] == 0xC7 && p[i + 1] == 0x04 && p[i + 2] == 0x24) out.push_back({ a + i, u32(p + i + 3) });        // mov [esp], x
            else if (p[i] == 0xC7 && p[i + 1] == 0x44 && p[i + 2] == 0x24) out.push_back({ a + i, u32(p + i + 4) });   // mov [esp+n], x
            else if (p[i] == 0x68 || (p[i] & 0xF8) == 0xB8) out.push_back({ a + i, u32(p + i + 1) });                   // push x, mov r32, x
        }
    }
    return out;
}

}

bool find_api(const Image& img, Version& version)
{
    const std::map<std::string, void**> want = {
#define F(n) { #n, reinterpret_cast<void**>(&g.n) }
        F(get_godot_version), F(variant_new_nil), F(variant_construct), F(variant_new_copy), F(variant_destroy), F(variant_get_type), F(variant_call),
        F(variant_get_indexed), F(variant_set_indexed), F(variant_get_keyed), F(variant_set_keyed), F(variant_get_named),
        F(variant_set_named), F(variant_stringify), F(string_new_with_utf8_chars_and_len), F(string_to_utf8_chars),
        F(get_variant_from_type_constructor), F(get_variant_to_type_constructor), F(variant_get_ptr_destructor),
        F(variant_get_ptr_constructor), F(global_get_singleton), F(object_get_instance_from_id),
#undef F
    };
    g = {};
    auto names = img.find_string("global_get_singleton", false);
    if (names.empty()) return false;

    // One name's load instruction shows where the setup code is. The other names are loaded around it.
    constexpr uintptr_t kStep = 1 << 20, kNear = 1 << 17;
    for (auto& r : img.code()) {
        for (uintptr_t a = r.begin; a < r.end; a += kStep) {
            for (auto& [at, target] : loads(a, std::min(r.end, a + kStep + 16))) {
                if (std::find(names.begin(), names.end(), target) == names.end()) continue;
                auto near = loads(std::max(r.begin, at - std::min(at - r.begin, kNear)), std::min(r.end, at + kNear), &img);
                Api found{};
                std::swap(found, g);
                size_t n = 0;
                for (size_t i = 0; i + 1 < near.size(); i++) {
                    auto t = near[i].second;
                    if (!img.contains(t) || img.in_code(t)) continue;
                    auto it = want.find(mem::read_cstr(t, 64));
                    if (it == want.end() || *it->second) continue;
                    // The function is the next code address loaded after its name, and before the next name.
                    for (size_t k = i + 1; k < near.size() && near[k].first - near[i].first < 96; k++) {
                        uintptr_t f = near[k].second;
                        if (img.in_code(f)) { *it->second = reinterpret_cast<void*>(f); n++; break; }
                        if (img.contains(f) && is_name(mem::read_cstr(f, 64))) break;
                    }
                }
                VersionInfo v{};
                if (n == want.size() && guarded([&] { g.get_godot_version(&v); }).ok && v.major == 4 && v.minor < 100) {
                    version = { v.major, v.minor, v.patch };
                    return true;
                }
                g = {};
            }
        }
    }
    return false;
}

Var::Var() { g.variant_new_nil(m_v); }
Var::Var(const Var& o) { g.variant_new_copy(m_v, o.m_v); }
Var& Var::operator=(const Var& o)
{
    if (this != &o) {
        g.variant_destroy(m_v);
        g.variant_new_copy(m_v, o.m_v);
    }
    return *this;
}
Var::~Var() { g.variant_destroy(m_v); }

namespace {
Var wrap(Type t, void* value)
{
    Var v;
    // A nil Variant owns nothing, so it can be built over.
    g.get_variant_from_type_constructor(t)(&v, value);
    return v;
}
}

Var Var::of(bool v) { uint8_t b = v; return wrap(Bool, &b); }
Var Var::of(int64_t v) { return wrap(Int, &v); }
Var Var::of(double v) { return wrap(Float, &v); }
Var Var::of(const std::string& v, Type as) { Text t(v, as); return wrap(as, &t.p); }
Var Var::object(void* o) { return o ? wrap(Object, &o) : Var(); }
Var Var::singleton(const char* name) { Text n(name); return object(g.global_get_singleton(&n.p)); }
Var Var::instance(uint64_t id) { return object(g.object_get_instance_from_id(id)); }

Type Var::type() const { return (Type)g.variant_get_type(m_v); }

void* Var::object() const
{
    if (type() != Object) return nullptr;
    // A freed object leaves its id behind, so look the id up instead of trusting the pointer.
    void* o = nullptr;
    g.get_variant_to_type_constructor(Object)(&o, const_cast<uint8_t*>(m_v));
    return o;
}

Var Var::call(const char* method, std::initializer_list<Var> args) const { return call(std::string(method), std::vector<Var>(args)); }

Var Var::call(const std::string& method, const std::vector<Var>& args) const
{
    Text name(method);
    std::vector<const void*> ptrs;
    for (auto& a : args) ptrs.push_back(a.m_v);
    Var out;
    CallError err{};
    auto r = guarded([&] { g.variant_call(const_cast<uint8_t*>(m_v), &name.p, ptrs.data(), (int64_t)ptrs.size(), out.m_v, &err); });
    if (!r.ok) throw std::runtime_error("The game's code crashed while running " + method + ", and Seer caught it.");
    switch (err.error) {
        case 0: return out;
        case 1: throw std::runtime_error("There is no method called " + method + " here.");
        case 2: {
            WrongArgument e(method + ": argument " + std::to_string(err.argument + 1) + " must be " + type_name(err.expected) + ".");
            e.index = err.argument;
            e.expected = err.expected;
            throw e;
        }
        case 3: case 4: throw std::runtime_error(method + " takes " + std::to_string(err.expected) + (err.expected == 1 ? " argument." : " arguments."));
        case 5: throw std::runtime_error("This object is gone.");
        default: throw std::runtime_error("Godot refused to run " + method + ".");
    }
}

Var Var::at(int64_t i) const { Var o; uint8_t ok = 0, oob = 0; g.variant_get_indexed(m_v, i, o.m_v, &ok, &oob); return ok && !oob ? o : Var(); }
Var Var::key(const Var& k) const { Var o; uint8_t ok = 0; g.variant_get_keyed(m_v, k.m_v, o.m_v, &ok); return ok ? o : Var(); }
Var Var::named(const std::string& n) const { Text t(n); Var o; uint8_t ok = 0; g.variant_get_named(m_v, &t.p, o.m_v, &ok); return ok ? o : Var(); }
bool Var::set_at(int64_t i, const Var& v) { uint8_t ok = 0, oob = 0; g.variant_set_indexed(m_v, i, v.m_v, &ok, &oob); return ok && !oob; }
bool Var::set_key(const Var& k, const Var& v) { uint8_t ok = 0; g.variant_set_keyed(m_v, k.m_v, v.m_v, &ok); return ok; }
bool Var::set_named(const std::string& n, const Var& v) { Text t(n); uint8_t ok = 0; g.variant_set_named(m_v, &t.p, v.m_v, &ok); return ok; }

int64_t Var::i64() const
{
    switch (type()) {
        case Int: { int64_t v = 0; g.get_variant_to_type_constructor(Int)(&v, const_cast<uint8_t*>(m_v)); return v; }
        case Float: return (int64_t)num();
        case Bool: return truth();
        default: return 0;
    }
}
double Var::num() const
{
    if (type() != Float) return (double)i64();
    double v = 0;
    g.get_variant_to_type_constructor(Float)(&v, const_cast<uint8_t*>(m_v));
    return v;
}
bool Var::truth() const
{
    if (type() != Bool) return type() == Int ? i64() != 0 : type() == Float ? num() != 0 : false;
    uint8_t v = 0;
    g.get_variant_to_type_constructor(Bool)(&v, const_cast<uint8_t*>(m_v));
    return v != 0;
}

std::string Var::str() const
{
    Text s("", String);
    g.variant_get_ptr_destructor(String)(&s.p);
    s.p = nullptr;
    g.variant_stringify(m_v, &s.p);
    int64_t n = g.string_to_utf8_chars(&s.p, nullptr, 0);
    std::string out((size_t)std::max<int64_t>(n, 0), '\0');
    if (n > 0) g.string_to_utf8_chars(&s.p, out.data(), n);
    return out;
}

const char* type_name(int t)
{
    static const char* names[] = { "Variant", "bool", "int64", "double", "String", "Vector2", "Vector2i", "Rect2", "Rect2i", "Vector3",
        "Vector3i", "Transform2D", "Vector4", "Vector4i", "Plane", "Quaternion", "AABB", "Basis", "Transform3D", "Projection", "Color",
        "StringName", "NodePath", "RID", "Object", "Callable", "Signal", "Dictionary", "Array", "PackedByteArray", "PackedInt32Array",
        "PackedInt64Array", "PackedFloat32Array", "PackedFloat64Array", "PackedStringArray", "PackedVector2Array", "PackedVector3Array",
        "PackedColorArray", "PackedVector4Array" };
    return t >= 0 && t < (int)std::size(names) ? names[t] : "Variant";
}

namespace {
// The numbers a vector-like value is made of. Empty for everything else.
const std::vector<std::string>& parts(int t)
{
    static const std::vector<std::string> xy{ "x", "y" }, xyz{ "x", "y", "z" }, xyzw{ "x", "y", "z", "w" }, rgba{ "r", "g", "b", "a" }, none;
    switch (t) {
        case Vector2: case Vector2i: return xy;
        case Vector3: case Vector3i: return xyz;
        case Vector4: case Vector4i: case Quaternion: return xyzw;
        case Color: return rgba;
        default: return none;
    }
}

json number(double d) { return std::isfinite(d) ? json(d) : json(d != d ? "nan" : d > 0 ? "inf" : "-inf"); }
}

json to_json(const Var& v)
{
    switch (v.type()) {
        case Nil: return nullptr;
        case Bool: return v.truth();
        case Int: return v.i64();
        case Float: return number(v.num());
        case Object: if (!v) return nullptr; break;
        default: break;
    }
    if (auto& p = parts(v.type()); !p.empty()) {
        std::string s;
        for (auto& n : p) s += (s.empty() ? "" : ", ") + v.named(n).str();
        return s;
    }
    std::string s = v.str();
    if (s.size() > 400) {
        size_t cut = 400;
        while (cut && ((uint8_t)s[cut] & 0xC0) == 0x80) cut--;  // not in the middle of a character
        s = s.substr(0, cut) + "...";
    }
    return s;
}

Var Var::blank(int type)
{
    Var out;
    CallError err{};
    g.variant_construct(type, out.m_v, nullptr, 0, &err);
    return out;
}

Var from_json(const json& v, int type)
{
    // A row picked from a list.
    if (v.is_object() && v.contains("object") && v["object"].is_number_integer()) return Var::instance(v["object"].get<uint64_t>());
    if (!parts((Type)type).empty()) return from_json(v, Var::blank(type));
    const std::string s = v.is_string() ? util::trim(v.get<std::string>()) : v.is_null() ? "" : v.dump();
    auto bad = [&]() -> std::runtime_error { return std::runtime_error("\"" + s + "\" is not a " + (type == Bool ? "true or false value" : "number") + "."); };
    auto real = [&](const std::string& t) {
        size_t used = 0;
        double d = 0;
        try { d = std::stod(t, &used); } catch (...) { throw bad(); }
        if (used != t.size() || !std::isfinite(d)) throw bad();
        return d;
    };
    switch (type) {
        case Bool:
            if (v.is_boolean()) return Var::of(v.get<bool>());
            if (v.is_number()) return Var::of(v.get<double>() != 0);
            if (util::lower(s) == "true") return Var::of(true);
            if (util::lower(s) == "false") return Var::of(false);
            return Var::of(real(s) != 0);
        case Int: {
            if (v.is_number_integer()) return Var::of(v.get<int64_t>());
            if (v.is_boolean()) return Var::of((int64_t)v.get<bool>());
            int64_t n = 0;
            size_t used = 0;
            try { n = std::stoll(s, &used); } catch (...) { used = 0; }
            if (used && used == s.size()) return Var::of(n);
            double d = real(s);
            if (std::abs(d) >= 9.2e18) throw bad();
            return Var::of((int64_t)d);
        }
        case Float: return Var::of(v.is_boolean() ? (double)v.get<bool>() : real(s));
        case String: case StringName: case NodePath: return Var::of(v.is_string() ? v.get<std::string>() : s, (Type)type);
        case Nil:  // an untyped argument: take the value for what it looks like
            if (v.is_null()) return Var();
            if (v.is_boolean()) return Var::of(v.get<bool>());
            if (v.is_number_integer()) return Var::of(v.get<int64_t>());
            if (v.is_number()) return Var::of(v.get<double>());
            if (s == "true" || s == "false") return Var::of(s == "true");
            for (int t : { Int, Float }) {
                try {
                    if (t == Int && s.find_first_not_of("+-0123456789") != std::string::npos) continue;
                    return from_json(v, t);
                } catch (const std::runtime_error&) {}
            }
            return Var::of(v.get<std::string>());
        default: throw std::runtime_error(std::string("A ") + type_name(type) + " value can not be typed in here.");
    }
}

Var from_json(const json& v, const Var& like)
{
    auto& p = parts(like.type());
    if (p.empty()) return from_json(v, like.type());
    std::string s = v.is_string() ? v.get<std::string>() : v.dump();
    std::erase_if(s, [](char c) { return c == '(' || c == ')' || c == '[' || c == ']'; });
    auto nums = util::split(s, ',');
    if (nums.size() != p.size()) throw std::runtime_error("Type " + std::to_string(p.size()) + " numbers with commas between them.");
    Var out = like;
    for (size_t i = 0; i < p.size(); i++)
        if (!out.set_named(p[i], from_json(json(nums[i]), Float)) && !out.set_named(p[i], from_json(json(nums[i]), Int)))
            throw std::runtime_error("Godot refused the value.");
    return out;
}

}
