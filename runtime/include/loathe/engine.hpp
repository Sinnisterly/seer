#pragma once
// Every game engine adapter (Unity, Unreal, Godot, native) exposes the same
// explorer API so the dashboard does not care which one it is talking to.
#include <memory>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe {

class Engine
{
public:
    virtual ~Engine() = default;
    virtual std::string id() const = 0;       // unity, unreal, godot, native
    virtual std::string label() const = 0;    // "Unity (Mono)"
    virtual bool ready() const { return true; }
    virtual json info() const { return json::object(); }

    // Explorer. Arguments and results are JSON so the server can pass them through.
    virtual json tree(const json& args) = 0;        // {parent?} -> {nodes:[{id,name,kind,children,active}]}
    virtual json inspect(const json& args) = 0;     // {id} -> {title,type,address,sections:[...]}
    virtual json set(const json& args) = 0;         // {id,member,value}
    virtual json invoke(const json& args) = 0;      // {id,member,args}
    virtual json classes(const json& args) = 0;     // {filter} -> {classes:[...]}
    virtual json class_info(const json& args) = 0;  // {id} -> {fields,methods}

    // Engine bindings from mod_offsets.json (its own section), with repair.
    virtual void resolve_bindings() {}
    // Class layouts for repair dumps.
    virtual json layout_dump() { return json::object(); }
    // Read or write a bound value for user features. ref is the feature target.
    virtual json read_ref(const json& ref) { return nullptr; }
    virtual bool write_ref(const json& ref, const json& value) { return false; }
    virtual json call_ref(const json& ref, const json& args) { return nullptr; }
    virtual bool skip_method(const json& ref, bool on) { return false; }
};

namespace engines {
void start();  // detects engines for this game and starts them
Engine* get(const std::string& id);
std::vector<Engine*> all();
void stop();
}

}
