#pragma once
// Where files live. Everything goes next to the DLL. If that folder cannot be
// written, files go to %AppData%\Loathe\<game> instead.
#include <filesystem>
#include <string>

namespace loathe::paths {

namespace fs = std::filesystem;

void init(void* self_module, const std::string& game_id);
void* self();             // this DLL's HMODULE
fs::path dll_dir();       // folder with the DLL
fs::path exe_path();      // the game's exe
std::string exe_name();   // "Game.exe"
fs::path data_dir();      // where logs, offsets and features go
fs::path file(const std::string& name);  // data_dir() / name

}
