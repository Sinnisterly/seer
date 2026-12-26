#pragma once
// Dump formats. Each writer gets every type once, in the order the engine reports them, and
// writes its files in finish(). A new format is a new Writer plus a line in writers_for().
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/types.hpp"
#include "loathe/engine.hpp"

namespace loathe::self {

struct Written
{
    json files = json::array();  // paths inside the dump folder: "unreal/types.jsonl"
    json notes = json::array();  // plain sentences for README.txt and the Dumper page
    json changes = json::array();  // one "what changed" result per engine
};

// The formats a dump is asked for: "code" (dump.cs, methods.csv), "ida" (scripts and headers
// for IDA and Ghidra), "sdk" (C++ SDK), "offsets" (offset and function lists), "usmap".
// types.jsonl and the comparison with the last version are always written.
using Formats = std::set<std::string, std::less<>>;

class Writer
{
public:
    virtual ~Writer() = default;
    virtual void add(const types::Type& type) = 0;
    virtual void finish(Written& out) = 0;
};

// A big text file written as it grows. It replaces the old file only when finish() succeeds.
class Stream
{
public:
    Stream(const std::filesystem::path& dump, std::string name);  // name: "unreal/types.jsonl"
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
    void write(std::string_view text) { m_out.write(text.data(), (std::streamsize)text.size()); }
    void finish(Written& out);

private:
    std::filesystem::path m_path, m_part;
    std::string m_name;
    std::ofstream m_out;
};

// The game build a type list came from: key tells builds apart, label is what a person reads.
struct Build
{
    std::string key, label;
};

// The build of the game that is running.
Build current_build();

// What a saved list says about itself. ok is false when it is missing or damaged.
struct ListInfo
{
    bool ok = false;
    std::string build, label;
    size_t types = 0;
};
ListInfo list_info(const std::filesystem::path& file);      // changes.cpp
std::filesystem::path current_list(const std::string& folder);  // empty when the game is unknown

// Compares the types with the last version's and saves them for next time (changes.cpp).
// base: the snapshot files' path without extension. saved: {features, bindings}.
// With an empty dump folder it only saves the list.
std::unique_ptr<Writer> make_changes_writer(const std::filesystem::path& dump, const std::string& folder, const std::string& engine,
                                            std::filesystem::path base, Build build, const json& saved);

// dump: the dump folder. facts: Engine::dump_facts().
std::vector<std::unique_ptr<Writer>> writers_for(const Engine& engine, const std::filesystem::path& dump, const json& facts,
                                                 const Formats& formats);

// Runs one engine's types through its writers. False when the engine has no type list.
bool write_types(Engine& engine, const std::filesystem::path& dump, const Formats& formats, Written& out);
}
