#pragma once
// What an Unreal game's .pak files say about themselves. Read only; no file contents and no keys.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace loathe::self {

struct Pak
{
    int version = 0;
    std::optional<bool> locked;  // encrypted file list; versions before 4 have no such flag
    std::string mount;           // empty when the list is locked or the text cannot be read
};

// Nothing when the file has no pak footer that fits it.
std::optional<Pak> read_pak(const std::filesystem::path& file);
// The text of paks.txt for a Content/Paks folder, or "" when it holds no paks.
std::string paks_text(const std::filesystem::path& folder);

}
