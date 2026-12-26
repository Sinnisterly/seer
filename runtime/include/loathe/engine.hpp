#pragma once
// Every game engine adapter (Unity, Unreal, Godot, native) exposes the same
// explorer API so the dashboard does not care which one it is talking to.
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe {

namespace world { struct Camera; }

namespace types {
struct Type;  // src/core/types.hpp
using Sink = std::function<void(const Type&)>;
}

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
    // {types:[{module,ns,name,path?,count}], partial, note}: the classes with an object in the game right
    // now, each object counted for its own class. Null when Seer cannot tell in this kind of game.
    virtual json live_types(const json&) { return nullptr; }
    virtual json class_info(const json& args) = 0;  // {id} -> {fields,methods}

    // Engine bindings from mod_offsets.json (its own section), with repair.
    virtual void resolve_bindings() {}
    // Class layouts for repair dumps.
    virtual json layout_dump() { return json::object(); }
    // Read or write a bound value for user features. ref is the feature target.
    virtual json read_ref(const json& /*ref*/) { return nullptr; }
    virtual bool write_ref(const json& /*ref*/, const json& /*value*/) { return false; }
    virtual json call_ref(const json& /*ref*/, const json& /*args*/) { return nullptr; }
    virtual bool skip_method(const json& /*ref*/, bool /*on*/) { return false; }
    // Many reads at once (Discover keeps its values live). Default: one by one.
    virtual json read_refs(const json& refs)
    {
        json out = json::array();
        for (auto& r : refs) out.push_back(read_ref(r));
        return out;
    }
    // The live object a class member belongs to, so the Explorer can open it. {id, member} -> {id, name, live, note?}
    virtual json locate(const json& /*args*/) { return nullptr; }

    // Self-finding. Returning null means "use the generic version", which works from classes().
    // Call tracing (self/trace.cpp). {functions:[{id,member}]} or {id (a class)}, with limit ->
    // [{key, title, id?, type?, member, address, shares_code?, why?, params?, self?, stack?, moves?,
    // pointer?}]. address is code, or with pointer the pointer to swap. why: it must not be watched.
    // Null when this engine cannot trace.
    virtual json trace_targets(const json& /*args*/) { return nullptr; }
    virtual std::string method_at(uintptr_t /*address*/) { return ""; }  // whose code a return address is in
    virtual std::string object_name(uintptr_t /*address*/) { return ""; }  // "" unless it is a live object

    // Which code uses a class or one of its members. {id, member?, dir?} -> {ready:false, done, total} while the game's
    // code is being read, then {ready:true, rows:[{how,id,member,title,type,via?}], more, note?}. Null when unsupported.
    // how: writes, reads, maybe, calls or creates. dir "from" lists what a method itself uses.
    virtual json used_by(const json& /*args*/) { return nullptr; }

    // explorer.code: the code of a type or member. See self/code.hpp for the reply.
    virtual json code(const json& /*args*/) { return nullptr; }
    virtual std::string class_id(const json& /*type*/) { return ""; }  // the live id of a type from the saved list, "" when the game does not have it
    virtual json search(const json& /*args*/) { return nullptr; }    // {query} -> {results:[{group,id,title,subtitle,kind,member?}]}
    virtual json discover(const json& /*args*/) { return nullptr; }  // -> {categories:[{id,label,hint,items:[...]}]}
    // What the game says about itself at runtime: {version, versionFrom, product, company, graphics}. Null if unknown.
    virtual json info() { return nullptr; }
    // Every type the game has, one at a time. False when this engine has no type list.
    virtual bool types(const types::Sink&) { return false; }
    // Where this engine's dump files go inside the dump folder.
    virtual std::string dump_folder() const { return id(); }
    // Facts about the whole program that dump formats need, such as global offsets.
    virtual json dump_facts() { return json::object(); }
    // Writes what does not fit the type list, such as an object listing, after types() is done.
    // Returns {files:[...], notes:[...]}, or null when it has nothing.
    virtual json dump(const std::filesystem::path& /*dir*/) { return nullptr; }
    // In-game menu drawn by the engine itself (Unity IMGUI). {op:"update", menu} or {op:"poll"}.
    // Returns null when this engine cannot draw one.
    virtual json menu(const json& /*args*/) { return nullptr; }
    // A session-only identity for a live managed target. Empty means absent, null means unsupported.
    virtual json ref_owner(const json&) { return nullptr; }
    // The world layer (loathe/world.hpp). False or null is "not supported"; a {note} answer is a
    // plain reason for the player. All are called off the game thread; the engine hops to it itself.
    virtual bool world_camera(world::Camera&) { return false; }
    // {groups} -> {things:[{key,group,pos,height,health?,health_max?,name}], note?}. The object list is
    // refreshed at most twice a second; positions are read on every call. At most 200 things.
    virtual json world_things(const json& /*groups*/) { return nullptr; }
    // -> {pos?:[x,y,z], map, flat?, units_per_meter, up?:[x,y,z], note?, look?}
    virtual json world_player() { return nullptr; }
    virtual bool world_move(const double /*pos*/[3], std::string& why) { why = "This game does not let Seer move the player."; return false; }
    // Turn the view toward a point. smooth: 1 jumps there, higher is slower. look: {yaw ref, pitch ref} or null.
    virtual bool world_look(const double /*point*/[3], double /*smooth*/, const json& /*look*/, std::string& why) { why = "This game does not let Seer aim."; return false; }
    // How many other players are connected (bots not counted), -1 when this engine cannot tell.
    virtual int world_others() { return -1; }
    // Names of the base classes of a class ref, nearest first.
    virtual json class_bases(const json& /*ref*/) { return json::array(); }
    // Every row of a game list: {source} -> {rows:[{name,value,icon?}], note?}. value may be {object:key};
    // a feature then targets that object with ref.instance = "object:<key>".
    virtual json rows(const json& /*args*/) { return nullptr; }
    // {source, value} -> {png: base64} at most 128x128, or {note}.
    virtual json picture(const json& /*args*/) { return nullptr; }
    // For scripts. {id as inspect() takes it} -> [the class's full name, then every base class].
    // Null when unknown, and then scripts may not touch it.
    virtual json script_chain(const json& /*args*/) { return nullptr; }
    // {name, limit} -> {type: id of the class page or "", objects:[{id,name}]}. Null when there is no such class.
    virtual json script_find(const json& /*args*/) { return nullptr; }
    // "Find a value" in the game's objects. op: status, begin, step, next, results, set, reset. step works
    // for a few milliseconds and answers status plus {done}. set answers {id, member} for set().
    // Null when this engine cannot.
    virtual json fields(const std::string& /*op*/, const json& /*args*/) { return nullptr; }
};

namespace engines {
void start();  // detects engines for this game and starts them
Engine* primary();  // the game engine if there is one, else native
Engine* get(const std::string& id);
std::vector<Engine*> all();
void stop();
void add(std::unique_ptr<Engine>);  // for tests: a stand-in engine, without start()
}

}
