// Anti-cheat files are found next to the game, also from a Binaries/Win64 folder, and nowhere else.
#include "self/self.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

int main()
{
    const fs::path root = fs::temp_directory_path() / "seer_anticheat_test";
    fs::remove_all(root);
    const fs::path game = root / "Game", deep = game / "Project" / "Binaries" / "Win64";
    fs::create_directories(deep);
    fs::create_directories(root / "BattlEye");  // beside the game's folder, so not this game's
    int failed = 0;
    auto check = [&](const fs::path& dir, std::vector<std::string> want) {
        if (loathe::self::anticheat_in(dir) == want) return;
        printf("wrong answer for %s\n", dir.string().c_str());
        failed = 1;
    };
    check(game, {});
    check(deep, {});
    fs::create_directories(game / "EasyAntiCheat");
    std::ofstream(game / "start_protected_game.exe") << "x";
    check(game, { "Easy Anti-Cheat" });
    check(deep, { "Easy Anti-Cheat" });
    fs::create_directories(deep / "BattlEye");
    check(deep, { "BattlEye", "Easy Anti-Cheat" });
    fs::remove_all(root);
    return failed;
}
