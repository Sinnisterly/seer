#pragma once
// GDScript for the code view: the game's binary tokens turned back into text, what uses what,
// and the parts of a .pck Seer reads. It never decrypts anything.
#include "self/code.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>

namespace loathe::engines {

// Token numbers follow Godot 4.5; 4.3 and 4.4 files are renumbered while they are read.
struct GdToken
{
    int type = 0;
    uint32_t column = 0;  // set on the first token of a line
    uint32_t line = 0;    // 0 unless it starts a line
    std::string text;     // identifier, annotation or literal
    size_t offset = 0;    // in the script's text, from gd_lex
};

// A .gdc file's version, and its contents after the 12 byte header, already decompressed.
bool gd_read_tokens(uint32_t version, std::span<const uint8_t> contents, std::vector<GdToken>& out, std::string& why);
// The same tokens, as far as Used by needs them, from a script's text.
std::vector<GdToken> gd_lex(std::string_view source);

// Text rebuilt from tokens. Comments and the original spacing are gone.
void gd_rebuild(code::Listing& out, const std::vector<GdToken>& tokens, const std::map<std::string, json>& links);

struct GdUse { std::string function, how, name; };
// Which functions of one script call, read or write name.
std::vector<GdUse> gd_used_by(const std::vector<GdToken>& tokens, const std::string& name);
// Which of the known names one function calls, reads or writes.
std::vector<GdUse> gd_uses(const std::vector<GdToken>& tokens, const std::string& function, const std::set<std::string>& known);

struct PckEntry { uint64_t offset = 0, size = 0; bool encrypted = false; };
struct Pck
{
    bool ok = false, locked = false;  // locked: the list of files itself is encrypted
    std::map<std::string, PckEntry> files;  // without res://
};
// A .pck file, or a program with one added to its end.
Pck read_pck(const std::filesystem::path& file);

// A script the running game has loaded.
struct GdFile
{
    std::string path, name;  // res://..., and class_name or the file's name
    std::string source;      // empty when the game ships only compiled tokens
    std::vector<std::string> functions, variables;
};

// Godot's own zstd: false when it fails.
using Unzstd = std::function<bool(std::span<const uint8_t> packed, size_t size, std::vector<uint8_t>& out)>;

class GdScripts
{
public:
    GdScripts(std::filesystem::path pck, Unzstd unzstd) : m_file(std::move(pck)), m_unzstd(std::move(unzstd)) {}

    json code(const json& args, const std::vector<GdFile>& files);     // explorer.code, id "gs:path"
    json used_by(const json& args, const std::vector<GdFile>& files);  // explorer.usedby

private:
    struct Read { std::vector<GdToken> tokens; std::string why; bool encrypted = false; };
    Read read(const GdFile& file);

    std::filesystem::path m_file;
    Unzstd m_unzstd;
    std::optional<Pck> m_pck;
    std::map<std::string, Read> m_read;
};

}
