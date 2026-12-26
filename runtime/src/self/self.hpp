#pragma once
// Self-finding: what game this is, what it runs on, and tools that find things
// in it without names (value scanner) or write everything out (dumper).
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "loathe/engine.hpp"
#include "loathe/json.hpp"
#include "loathe/scan.hpp"

namespace loathe::self {

// ---- dump (dump.cpp) ----
bool rtti_types(const types::Sink& sink);  // C++ classes found through RTTI. False when there are none.

// ---- game info (gameinfo.cpp) ----
// Engine guess from files and strings: unity-mono, unity-il2cpp, ue3, ue4, ue5, godot or native.
std::string detect_engine();
std::string unreal_build_version();
std::string unreal_release_in(const std::vector<scan::Range>& data);  // "4.25" from the "++UE4+Release-" text, or ""
bool unreal3_in(const std::vector<scan::Range>& data);                // Unreal 3's own texts, and no UE4 or UE5 release text
json game_info();                 // everything the Home page shows
std::vector<std::string> anticheat_in(const std::filesystem::path& exe_folder);  // names of the anti-cheats shipped there
const std::vector<std::string>& anticheat();  // the same for this game, logged once
std::string graphics();           // dx11, dx12, vulkan, opengl, dx9 or ""
void set_graphics(const std::string& api, bool confirmed);  // the overlay confirms what actually draws
std::string version_string(const std::filesystem::path& file, const wchar_t* key);  // StringFileInfo value

// ---- game records (history.cpp) ----
std::filesystem::path install_folder(const std::filesystem::path& exe);
std::string record_name(const std::filesystem::path& exe);       // file name under %AppData%\Seer\games
std::string steam_build(const std::filesystem::path& folder);    // buildid from the app manifest, or ""
std::string module_id(std::string_view file);                    // a .NET file's MVID, or ""
uint32_t pe_stamp(const std::filesystem::path& file);            // PE build stamp, or 0
std::string code_stamp(const std::filesystem::path& exe);        // Unity code file's stamp for the build name, or ""
json fingerprint(const std::string& engine, const std::filesystem::path& exe);  // {file name: stamp}
json compare_game(const std::filesystem::path& record, const json& now);        // reads, compares, saves
void history_tick();              // worker thread: compares once the engine has answered
json game_history();              // null in an exported menu
bool forget_game();
std::filesystem::path snapshot_base();  // this game's type list files, without extension; empty when unknown
bool engine_reported();           // gameinfo.cpp: the engine has said what it can about the game

// ---- value scanner (value_scan.cpp) ----
json scan_first(const json& args);   // {type, value}
json scan_next(const json& args);    // {mode, value}
json scan_status();
json scan_results(const json& args); // {offset, limit}
void scan_reset();

// ---- the same search in the game's objects (fields.cpp) ----
json fields(const std::string& op, const json& args);  // first, next, status, results, set, reset

// ---- dumper (dump.cpp) ----
json dump_start(const json& args);   // {formats:[...]}, or the older {parts:[...]}
json dump_status();
std::filesystem::path dump_dir();
// Writes text to dump/<rel>, creating folders. Returns false on failure.
bool dump_write(const std::string& rel, const std::string& text);
// IL2CPP global-metadata.dat: checks the file next to the game, tries simple verified fixes,
// then looks for a clean copy in memory. Writes what it finds to dump/il2cpp/.
json dump_il2cpp_metadata();

// ---- saved type lists (changes.cpp) ----
// Each throws std::runtime_error with a message for the user.
std::mutex& lists_mutex();  // held while a list file is renamed, removed or read
json versions_list(const Engine& e);
json versions_compare(const Engine& e, const json& args);  // {from, to}
json versions_changes(const json& args);                   // {key, what?, query?, offset?, limit?}
// Names of the user's features and bindings that use a class, or one of its members.
std::vector<std::string> used_in(const std::string& full, const std::string& name, const std::string& ns, const std::string& path,
                                 const std::string& member);

// ---- the search list (typelist.cpp) ----
std::mutex& type_mutex();  // held by a dump, or while a list is made: never both
json types_status(Engine& e);
json types_build(Engine& e, const json& args);  // {refresh?}
void types_stop();
json explorer_search(Engine& e, const json& args);
json explorer_shape(Engine& e, const json& args);  // classes by what is inside them
// args as explorer.usedby, with id filled in when the game has the type.
json explorer_used_by(Engine& e, const json& args);

// ---- in-game menu and status hint (menu.cpp) ----
// Who draws the menu: "imgui", "desktop", "unity", "godot", "in-tab" or "none", and why.
struct Drawer { std::string renderer = "none", why; };
struct DrawerFacts
{
    std::string want = "auto", api, claimed, managed_failed, overlay_failed;
    bool godot = false, mono = false, overlay = true, exclusive = false;
};
Drawer choose_renderer(const DrawerFacts& f);
void menu_start();   // after engines::start: picks a renderer and keeps it fed
void menu_stop();
// "starting", "running" or "failed" (with why). The hint shows it until the dashboard is up.
void set_runtime_state(const std::string& state, const std::string& why = "");

// waiting: no frame yet. drawing: the game's frames arrive. failed (with why): the menu cannot
// be drawn inside the game. A game that only started late goes back to drawing.
enum class OverlayState { waiting, drawing, failed };
inline constexpr const char* kNeedsWindowed = "Switch the game to borderless or windowed to see the menu.";
// Seer itself is about to load d3d11.dll, which then says nothing about how the game draws.
void own_d3d11();

// The native ImGui overlay (runtime/overlay) registers itself here at static init.
// It is a separate object library so mods that ship their own ImGui can leave it out.
struct OverlayApi
{
    bool (*install)(std::string* why);   // hooks the game's present call; false with why when it cannot
    void (*uninstall)();
    const char* (*active_api)();         // "DirectX 11", "OpenGL" and so on once it has drawn a frame, else ""
    void (*early)();                     // at start up: watches DXGI make swap chains, before the game makes one
    OverlayState (*state)(std::string* why);
    void (*window)(bool on);             // the menu window over the game. Only the menu thread calls it
    const char* (*window_blocked)();     // why that window cannot show, or null
    void (*cursor)(bool free);           // keeps the game from locking the mouse or reading it
};
void overlay_early();
// Sends a Unity or Godot menu its update and collects its clicks. poll_hint also asks a closed
// menu how it is doing while the status text shows.
void feed_managed(Engine& bridge, const std::string& renderer, bool enabled, bool poll_hint, std::string& last_sent);
// Lets go of the game's cursor lock through its engine, and gives it back once. held is kept by the caller.
void game_cursor(Engine& engine, bool free, bool& held);
void register_overlay(const OverlayApi* api);
// Saves a layout from the Menu Builder. send turns it on and shows it in game.
json menu_set(const json& layout, bool send);
// {menu, revision} built on the spot. It waits for the features: never call it while drawing.
json menu_now();
// Cleaning and saving a layout without telling the renderer; menu_repick does that.
json clean_menu(const json& in, std::vector<std::string>* problems);
void menu_store(const json& cleaned);
void menu_repick();

// ---- sharing menus (share.cpp) ----
// Each throws std::runtime_error with a message for the user. args is what the dashboard sent.
json share_get(const json& args);
json share_check(const json& args);
json share_open(const json& args);
json share_undo();
json share_undo_info();  // null, or { title, edited }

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

// Why a Discover row cannot be used. managed/LoatheBridge/Discover.cs has the same texts.
namespace reason {
inline constexpr const char* no_object = "No live object. Load into the world and press Look again.";
inline constexpr const char* read_only = "Read-only.";
inline constexpr const char* no_call = "Seer has not found how to call functions in this game.";
std::string needs(const std::string& type);
}
bool callback_name(const std::string& name);
// Moves rows with usable = false out of the categories into reply["unusable"], at most 40.
json discover_split(json reply, size_t keep = 10);

}
