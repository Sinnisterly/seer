#pragma once
// Godot 4.1 and later carry a C interface for native extensions. The game never hands
// it to us, but its setup code registers every function next to its name, so the
// functions can be found in the exe by those names, in any version and for x86 and x64.
// With it Godot itself lists, reads, writes and calls everything a script can reach.
#include "loathe/image.hpp"
#include "loathe/json.hpp"

#include <stdexcept>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace loathe::engines::godot {

// Variant::Type, unchanged since 4.0 up to PackedColorArray.
enum Type : int {
    Nil, Bool, Int, Float, String, Vector2, Vector2i, Rect2, Rect2i, Vector3, Vector3i, Transform2D, Vector4, Vector4i,
    Plane, Quaternion, AABB, Basis, Transform3D, Projection, Color, StringName, NodePath, RID, Object, Callable, Signal,
    Dictionary, Array, PackedByteArray
};

struct Version { uint32_t major = 0, minor = 0, patch = 0; };

// Finds the interface. False when this exe has none (Godot 3, 4.0, or a build without it).
bool find_api(const Image& img, Version& version);

// A Godot Variant. Only create, use and destroy these on the game's main thread.
// Godot said which type an argument should have been.
struct WrongArgument : std::runtime_error { using runtime_error::runtime_error; int index = 0, expected = 0; };

class Var {
public:
    Var();
    Var(const Var& o);
    Var& operator=(const Var& o);
    ~Var();

    static Var of(bool v);
    static Var of(int64_t v);
    static Var of(double v);
    static Var of(const std::string& v, Type as = String);  // String, StringName or NodePath
    static Var object(void* o);
    static Var blank(int type);  // Vector3(), Color() and so on
    static Var singleton(const char* name);
    static Var instance(uint64_t id);

    Type type() const;
    bool nil() const { return type() == Nil; }
    void* object() const;  // null when it is not a live object
    explicit operator bool() const { return object() != nullptr; }
    bool is_list() const { return type() >= Array; }

    // Calls a method. Throws when Godot refuses the call.
    Var call(const char* method, std::initializer_list<Var> args = {}) const;
    Var call(const std::string& method, const std::vector<Var>& args) const;
    Var at(int64_t i) const;                  // list element
    Var key(const Var& k) const;              // dictionary entry
    Var named(const std::string& n) const;    // part of a built-in value, such as Vector2.x
    bool set_at(int64_t i, const Var& v);
    bool set_key(const Var& k, const Var& v);
    bool set_named(const std::string& n, const Var& v);

    int64_t i64() const;
    double num() const;
    bool truth() const;
    std::string str() const;   // any value as text, the way print() shows it

private:
    alignas(16) uint8_t m_v[64];  // 24 bytes, or 40 in double precision builds
};

const char* type_name(int t);  // the names the dashboard uses: bool, int64, double, String, Vector2...
json to_json(const Var& v);    // numbers and text as they are, everything else as text
// Makes a value of the same type as `like` from what the user typed. Throws when it does not fit.
Var from_json(const json& v, const Var& like);
Var from_json(const json& v, int type);

}
