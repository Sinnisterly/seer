#pragma once
// Safe file handling. Users may delete or hand-edit any file at any time, so:
//  - writes go to a temp file first, then replace the real one in one step
//  - the last good copy of a file is kept as <name>.bak
//  - a file that does not parse is moved to <name>.broken.<date>.<ext> and the
//    .bak copy (or the built-in defaults) is used instead
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace loathe::files {

namespace fs = std::filesystem;

std::optional<std::string> read(const fs::path& path);
bool write_atomic(const fs::path& path, std::string_view data, bool quiet = false);  // quiet: no log line on failure

// Copies path to path.bak when the contents differ.
void keep_backup(const fs::path& path);

// Moves a bad file aside as name.broken.<date>.ext, never over an earlier one, and
// returns the new path (empty when no copy could be kept).
fs::path move_broken(const fs::path& path);

// Parses JSON that people edit by hand: comments and trailing commas are fine.
std::optional<json> parse_relaxed(std::string_view text, std::string* error = nullptr);

struct JsonLoad
{
    enum class From { Missing, File, Backup };
    From from = From::Missing;
    json doc;                    // null when nothing usable was found
    std::vector<std::string> problems;
    fs::path moved_to;           // where a broken file was moved, if it was
};

// Loads a JSON file. A broken file is moved aside and the .bak copy is tried.
// A good file is copied to .bak so there is always a last good copy.
JsonLoad load_json(const fs::path& path);

// Writes a cleaned copy of a file after bad entries were dropped. The original
// is moved aside first so nothing the user wrote is lost.
bool rewrite_clean(const fs::path& path, const json& clean);

}
