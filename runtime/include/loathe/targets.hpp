#pragma once
// Self-healing offsets. Every signature, RVA and engine binding the mod needs is a
// "target". Defaults are compiled into the DLL. mod_offsets.json next to the DLL
// overrides them entry by entry. When a target breaks after a game update the
// resolver tries every anchor, scores the candidates and re-binds live when one
// is clearly right. Nothing is written to mod_offsets.json until the user saves.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe::targets {

enum class Status { Ok, Healed, Pending, Broken };
const char* status_name(Status s);

enum class Policy { Auto, Ask };  // Auto: re-bind on one strong match. Ask: always wait for the user.

struct Candidate
{
    uintptr_t address = 0;
    uint32_t rva = 0;
    int votes = 0;                     // how many anchors agree
    std::vector<std::string> sources;  // which anchors found it
    bool verified = false;             // site.verify matched
    bool strong = false;
    std::string note;                  // e.g. "renamed field: hp -> health"
    json entry;                        // engine bindings: the corrected entry to use if picked
};

struct Target
{
    std::string name;
    std::string section;  // targets, rvas, unity, unreal, godot
    std::string module;
    Status status = Status::Broken;
    uintptr_t address = 0;  // what mods should use
    uint32_t rva = 0;
    std::optional<uint32_t> seen;  // where it was last time (from the json)
    std::string via;               // anchor that found it
    std::string reason;            // why it is broken or pending
    std::vector<Candidate> candidates;
    json extra;                    // engine bindings put field offsets, types and so on here
};

// Loads defaults + mod_offsets.json. Safe to call again to reload.
void load();
void resolve_all();
bool rescan(const std::string& name);  // one target, or all when empty

std::optional<Target> get(const std::string& name);  // a copy: a rescan can replace the entry at any time
uintptr_t address(const std::string& name);  // 0 when broken
std::vector<Target> list();

bool approve(const std::string& name, uint32_t rva, int index = -1);  // accept a candidate (by rva, or by list position)
bool pin(const std::string& section, const std::string& name, const json& entry);

Policy policy();
void set_policy(Policy p);

json document();          // the merged offsets with fresh "seen" values
bool save();              // writes mod_offsets.json
std::filesystem::path dump(const std::string& why);  // writes mod_offsets(<date>).json
bool unsaved();           // repairs or pins not yet saved
uint64_t revision();      // bumps on every change, for the dashboard

// Resolves an anchor-based entry from an engine section (Unreal GObjects, Godot
// SceneTree, ...) with the same healing rules, and records it under that name.
Target resolve_def(const std::string& section, const std::string& name, const json& def);

// Engines report their own bindings (unity, unreal, godot) through this.
void report(const Target& t);

// Engine sections read from the merged document.
json section(const std::string& name);

}
