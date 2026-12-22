#pragma once
// Self-finding: what game this is, what it runs on, and tools that find things
// in it without names (value scanner) or write everything out (dumper).
#include <filesystem>
#include <string>

#include "loathe/engine.hpp"
#include "loathe/json.hpp"

namespace loathe::self {

// ---- game info (gameinfo.cpp) ----
// Engine guess from files and strings: unity-mono, unity-il2cpp, ue3, ue4, ue5, godot or native.
std::string detect_engine();
std::string unreal_build_version();
json game_info();                 // everything the Home page shows
std::string graphics();           // dx11, dx12, vulkan, opengl, dx9 or ""
void set_graphics(const std::string& api, bool confirmed);  // the overlay confirms what actually draws
std::string version_string(const std::filesystem::path& file, const wchar_t* key);  // StringFileInfo value

// ---- value scanner (value_scan.cpp) ----
json scan_first(const json& args);   // {type, value}
json scan_next(const json& args);    // {mode, value}
json scan_status();
json scan_results(const json& args); // {offset, limit}
void scan_reset();

// ---- dumper (dump.cpp) ----
json dump_start(const json& args);   // {parts:[...]}
json dump_status();
std::filesystem::path dump_dir();
// Writes text to dump/<rel>, creating folders. Returns false on failure.
bool dump_write(const std::string& rel, const std::string& text);
// IL2CPP global-metadata.dat: checks the file next to the game, tries simple verified fixes,
// then looks for a clean copy in memory. Writes what it finds to dump/il2cpp/.
json dump_il2cpp_metadata();

// ---- in-game menu and status hint (menu.cpp) ----
void menu_start();   // after engines::start: picks a renderer and keeps it fed
void menu_stop();
// "starting", "running" or "failed" (with why). The hint shows it until the dashboard is up.
void set_runtime_state(const std::string& state, const std::string& why = "");

// The native ImGui overlay (runtime/overlay) registers itself here at static init.
// It is a separate object library so mods that ship their own ImGui can leave it out.
struct OverlayApi
{
    bool (*install)(std::string* why);   // hooks the game's present call; false with why when it cannot
    void (*uninstall)();
    const char* (*active_api)();         // "DirectX 11", "OpenGL" and so on once it has drawn a frame, else ""
    void (*early)();                     // at start up: watches DXGI make swap chains, before the game makes one
    bool (*vulkan_failed)();             // it can not draw in this Vulkan game
};
void overlay_early();
void register_overlay(const OverlayApi* api);
// Saves a layout from the Menu Builder. send turns it on and shows it in game.
json menu_set(const json& layout, bool send);
// {menu, revision} built on the spot. It waits for the features: never call it while drawing.
json menu_now();

// ---- search and discover for engines without their own (discover.cpp) ----
json search_generic(Engine& e, const json& args);
json discover_generic(Engine& e, const json& args, size_t keep = 10);

// One class member for Discover to judge by its name. extra is merged into the row it makes.
struct Candidate
{
    std::string owner, class_id;
    json member;
    bool method = false;
    json extra;
    int bonus = 0;      // added to the score
    bool cheat = false; // a cheat manager command, listed whatever its name is
};
// "m_maxHealth" to {"max", "health"}
std::vector<std::string> words_of(const std::string& name);
json discover_rank(const std::vector<Candidate>& list, int scanned, size_t keep = 10);

}
