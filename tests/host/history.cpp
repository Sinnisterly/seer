// Game records: recognizing a game Seer has seen before, and what changed in it.
#include "core/internal.hpp"
#include "loathe/files.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"
#include "self/self.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace loathe;
namespace fs = std::filesystem;

static int failed = 0;
static void check(bool ok, const char* what)
{
    if (!ok) std::printf("FAIL %s\n", what), ++failed;
}

static void put(const fs::path& p, const std::string& data)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(data.data(), (std::streamsize)data.size());
}

// The smallest .NET file: one section holding a CLI header and metadata with one module row.
static std::string managed(char mvid, uint32_t stamp = 1)
{
    std::string f(0x400, '\0');
    auto at = [&](size_t o, uint64_t v, int n) { std::memcpy(&f[o], &v, n); };
    at(0, 0x5A4D, 2), at(0x3C, 0x40, 4);
    at(0x40, 0x4550, 4), at(0x46, 1, 2), at(0x48, stamp, 4), at(0x54, 0xE0, 2);
    at(0x58, 0x10B, 2), at(0x58 + 96 + 14 * 8, 0x1000, 4);
    const size_t section = 0x58 + 0xE0;
    at(section + 12, 0x1000, 4), at(section + 16, 0x200, 4), at(section + 20, 0x200, 4);
    at(0x208, 0x1048, 4);                                                    // metadata
    at(0x248, 0x424A5342, 4), at(0x254, 4, 4), at(0x25E, 2, 2);              // two streams
    at(0x260, 0x60, 4), std::memcpy(&f[0x268], "#~", 2);
    at(0x26C, 0xA0, 4), at(0x270, 16, 4), std::memcpy(&f[0x274], "#GUID", 5);
    at(0x2A8 + 8, 1, 8), at(0x2A8 + 24, 1, 4), at(0x2A8 + 32, 1, 2);        // Module row, MVID 1
    std::memset(&f[0x2E8], mvid, 16);
    return f;
}

static bool has(const json& history, const std::string& what, const std::string& label)
{
    for (auto& c : history["changes"])
        if (c["what"] == what && c["label"] == label) return true;
    return false;
}

int main()
{
    const fs::path tmp = fs::temp_directory_path() / (L"seer-history-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const std::string chinese = "\xE5\x8E\x9F\xE7\xA5\x9E", other = "\xE5\xB4\xA9\xE5\x9D\x8F";
    auto path = [&](const std::string& s) { return tmp / util::widen(s); };

    // Names and folders.
    const fs::path steam = L"D:\\Lib\\SteamApps\\Common\\Deep Rock\\FSD\\Binaries\\Win64\\FSD.exe";
    check(self::install_folder(steam) == L"D:\\Lib\\SteamApps\\Common\\Deep Rock", "Steam install folder");
    check(self::install_folder(L"C:\\Games\\Cool\\Binaries\\Win64\\c.exe") == L"C:\\Games\\Cool", "folder above Binaries");
    check(self::install_folder(L"C:\\Games\\Plain\\p.exe") == L"C:\\Games\\Plain", "plain folder");
    check(self::record_name(steam) == "deep-rock_fsd.json", "record name");
    const std::string a = self::record_name(path(chinese) / "a.exe"), b = self::record_name(path(other) / "a.exe");
    check(a != b && a.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos,
          "non-Latin names get their own safe record");

    // Steam build number.
    const fs::path apps = path("lib") / "steamapps", root = apps / "common" / util::widen(chinese);
    put(apps / "appmanifest_1.acf", "garbage \"installdir\"");
    put(apps / "appmanifest_2.acf", "\"AppState\"\n{\n\t\"buildid\"\t\t\"77\"\n\t\"installdir\"\t\t\"" + chinese + "\"\n}\n");
    check(self::steam_build(root) == "77", "Steam build from the app manifest");
    check(self::steam_build(apps / "common" / "Missing").empty(), "no manifest, no build");
    check(self::steam_build(path("nowhere")).empty(), "not a Steam folder");

    // Module IDs.
    check(!self::module_id(managed(1)).empty() && self::module_id(managed(1)) != self::module_id(managed(2)), "module ID");
    check(self::module_id("MZ not a .NET file").empty() && self::module_id("").empty(), "other files have no module ID");
    for (size_t n = 0; n < 0x2F8; n += 7) check(self::module_id(managed(1).substr(0, n)).empty(), "a cut-off file is refused");

    // Fingerprints.
    const fs::path mono = path(chinese + "-mono"), exe = mono / "Game.exe";
    put(exe, managed(9));
    put(mono / "Game_Data" / "Managed" / "Assembly-CSharp.dll", managed(1));
    put(mono / "Game_Data" / "Managed" / "UnityEngine.dll", managed(2));
    put(mono / "Game_Data" / "Managed" / "System.Core.dll", managed(3));
    json print = self::fingerprint("unity-mono", exe);
    check(print.size() == 2 && print.contains("Game.exe") && print.value("Assembly-CSharp.dll", "") == self::module_id(managed(1)),
          "Unity Mono: the exe and the game's own DLLs");
    check(self::code_stamp(exe) == "code-00000001" && self::code_stamp(path("lib") / "x.exe").empty(), "Mono code stamp for the build name");
    put(mono / "GameAssembly.dll", managed(4, 0x1234));
    put(mono / "Game_Data" / "il2cpp_data" / "Metadata" / "global-metadata.dat", "metadata one");
    print = self::fingerprint("unity-il2cpp", exe);
    check(print.size() == 3 && print.contains("GameAssembly.dll") && print.contains("global-metadata.dat"), "IL2CPP files");
    check(self::code_stamp(exe) == "code-00001234", "IL2CPP code stamp for the build name");
    put(mono / "Game_Data" / "il2cpp_data" / "Metadata" / "global-metadata.dat", "metadata two");
    check(self::fingerprint("unity-il2cpp", exe).value("global-metadata.dat", "") != print.value("global-metadata.dat", ""),
          "same size, new content");
    put(mono / "Game.pck", "pck");
    put(mono / "data_Game_windows_x86_64" / "Game.dll", managed(5));
    put(mono / "data_Game_windows_x86_64" / "GodotSharp.dll", managed(6));
    print = self::fingerprint("godot", exe);
    check(print.size() == 3 && print.contains("Game.pck") && print.contains("Game.dll"), "Godot C#: exe, pck and own DLLs");

    // Comparing.
    const fs::path record = path("games") / util::widen(chinese + ".json");
    json now = { { "name", chinese }, { "engine", "Unity (Mono)" }, { "engineVersion", "2021.3" }, { "version", "1.0" },
                 { "steamBuild", "77" }, { "folder", "C:\\A" }, { "files", { { "Game.exe", "1" }, { "Assembly-CSharp.dll", "2" } } } };
    json h = self::compare_game(record, now);
    check(h["state"] == "new" && h["launches"] == 1 && h["changes"].empty() && h["lastSeen"] == "", "first launch");
    const std::string first = h["firstSeen"];
    check(first.size() == 20 && first[10] == 'T' && first.back() == 'Z', "UTC time");
    auto saved = [&] { return files::parse_relaxed(files::read(record).value_or("{}")).value_or(json::object()); };
    check(saved().value("name", "") == chinese, "the record is UTF-8");
    h = self::compare_game(record, now);
    check(h["state"] == "same" && h["launches"] == 2 && h["firstSeen"] == first && h["lastSeen"] != "", "no change");

    json next = now;
    next["version"] = "1.1", next["steamBuild"] = "78", next["engineVersion"] = "2022.1", next["folder"] = "D:\\B";
    next["files"] = { { "Game.exe", "1" }, { "Assembly-CSharp.dll", "3" }, { "New.dll", "4" } };
    h = self::compare_game(record, next);
    check(h["state"] == "changed" && h["changes"].size() == 6, "every kind of change");
    check(has(h, "version", "Version") && has(h, "steamBuild", "Steam build") && has(h, "engine", "Engine") &&
              has(h, "folder", "Install folder") && has(h, "file", "Assembly-CSharp.dll") && has(h, "file", "New.dll"),
          "change labels");
    check(!h["changes"].empty() && h["changes"][0]["from"] == "1.0" && h["changes"][0]["to"] == "1.1", "from and to");
    check(self::compare_game(record, next)["state"] == "same", "a change is reported once");

    // Empty values are never compared and never replace known ones.
    json blank = next;
    blank["version"] = "", blank["steamBuild"] = "", blank["engineVersion"] = "", blank["files"]["New.dll"] = "";
    check(self::compare_game(record, blank)["state"] == "same", "empty values are not a change");
    const json kept = saved();
    check(kept.value("version", "") == "1.1" && kept.value("steamBuild", "") == "78" && kept.value("engineVersion", "") == "2022.1" &&
              kept.value("files", json::object()).value("New.dll", "") == "4",
          "empty values keep what was known");
    check(self::compare_game(record, next)["state"] == "same", "nor afterwards");
    json gone = next;
    gone["files"].erase("New.dll");
    check(has(self::compare_game(record, gone), "file", "New.dll"), "a removed file");

    // Damaged records.
    for (const char* bad : { "not json {", "[1,2]", "{\"launches\":\"many\"}" }) {
        put(record, bad);
        h = self::compare_game(record, now);
        fs::path aside = record;
        aside += L".bad";
        check(h["state"] == "new" && files::read(aside).value_or("") == bad && saved().value("launches", 0) == 1,
              "a damaged record is set aside");
    }

    // A folder that cannot be written.
    put(path("blocked"), "a file, not a folder");
    h = self::compare_game(path("blocked") / "games" / "x.json", now);
    check(h["state"] == "new" && h["launches"] == 1, "an unwritable folder still answers");

    // The session: waiting until the engine can answer, and forget.
    SetEnvironmentVariableW(L"SEER_GAMES_DIR", path("session").c_str());
    paths::init(GetModuleHandleW(nullptr), "");
    self::history_tick();  // no engines here, so it waits
    h = self::game_history();
    check(h["state"] == "waiting" && h["launches"] == 0 && h["changes"].empty(), "waiting for the engine");
    check(!fs::exists(path("session")), "closing while waiting writes nothing");
    const fs::path mine = path("session") / util::widen(self::record_name(paths::exe_path()));
    put(mine, "{}");
    check(self::forget_game() && !fs::exists(mine), "forget deletes the record");
    check(self::game_history()["state"] == "new", "a forgotten game is new");

    // Exported menus neither read nor write records.
    detail::mod().pack = json::object();
    put(mine, "{}");
    self::history_tick();
    check(self::game_history().is_null(), "no history in an exported menu");
    check(!self::forget_game() && files::read(mine).value_or("") == "{}", "an exported menu leaves records alone");

    fs::remove_all(tmp);
    if (!failed) std::printf("history ok\n");
    return failed ? 1 : 0;
}
