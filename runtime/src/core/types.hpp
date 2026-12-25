#pragma once
// The game's types in one form. Every engine reports its types through Engine::types(),
// and every dump format is written from them, so a format never needs to know the engine.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "loathe/json.hpp"

namespace loathe::types {

// Type names are as the game's own language writes them: "List<Item>" in C#, "TArray<AActor*>" in Unreal.
struct Param
{
    std::string type, name;
    int64_t offset = -1;  // inside the call's parameter block (Unreal), -1 when there is none
    int64_t size = 0;
    bool out = false;     // the function writes it
    bool returns = false; // the return value, for engines that pass it in the parameter block
    json extra;           // as in Type
};

struct Field
{
    std::string type, name, access;  // access: public, private, protected, internal or ""
    int64_t offset = -1;             // -1 when the engine does not say
    int64_t size = 0;                // one element, 0 when unknown
    int64_t count = 1;               // more than 1 for a fixed array
    uint32_t mask = 0;               // a bool that shares its byte with others
    bool is_static = false, is_const = false;
    std::string value;               // a constant's value, as source text
    json extra;
};

struct Property
{
    std::string type, name, access;
    bool get = false, set = false, is_static = false;
};

struct Method
{
    std::string ret, name, access;
    std::vector<Param> params;
    int64_t rva = -1;                // from the module in Type::native, -1 when there is no native code
    bool is_static = false, is_virtual = false, is_abstract = false, constructor = false;
    std::vector<std::string> flags;  // the engine's own words: Native, BlueprintCallable, Exec, Net
    std::string signature;           // a C prototype for disassemblers, "" when the engine has none
    json extra;
};

struct EnumValue
{
    std::string name;
    json value;  // a whole number, exact for every 64-bit type
};

struct Type
{
    std::string kind = "class";  // class, struct, interface, enum or delegate
    std::string module;          // the assembly, package or script file it comes from
    std::string ns, name;        // name has no namespace. A nested type is "Outer.Inner"
    std::string path;            // the engine's full name when it differs, such as /Script/Engine.Actor
    std::string native;          // the program file that rva counts from, such as GameAssembly.dll
    std::string base;            // full name of the parent, "" for none
    std::string underlying;      // an enum's number type
    std::vector<std::string> interfaces;
    int64_t size = -1, align = 0;
    std::vector<Field> fields;
    std::vector<Property> properties;
    std::vector<Method> methods;
    std::vector<std::pair<std::string, std::string>> events;  // type, name
    std::vector<EnumValue> values;
    std::vector<std::string> notes;  // members that could not be read, and why
    // Facts only one engine has. It goes into types.jsonl as it is, so use plain names. Null when unused.
    json extra;

    std::string full() const { return ns.empty() ? name : ns + "." + name; }
};

// Takes one type at a time, so a game with 50,000 types never sits in memory twice.
using Sink = std::function<void(const Type&)>;

// One line of types.jsonl. Empty, false and unknown entries are left out.
json to_json(const Type& type);
// The inverse, for types that arrive as JSON. Throws on a value of the wrong kind.
Type from_json(const json& j);
}
