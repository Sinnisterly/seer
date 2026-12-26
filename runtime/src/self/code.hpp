#pragma once
// The code view (explorer.code): the reply every engine builds, the assembly listing, and the
// C# reader Seer starts for .NET code.
#include "loathe/json.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace loathe::code {

constexpr size_t kMaxText = 400 * 1024;

// Text with links. Link offsets count UTF-16 units, as the dashboard does.
struct Listing
{
    std::string text;
    json links = json::array();
    size_t units = 0;
    bool truncated = false;

    void add(std::string_view s);
    void link(std::string_view s, const json& to);  // to: {id|type, member?}
};

// {ready:true, language, title, text, links, views, note, truncated}
json reply(const std::string& language, const std::string& title, Listing listing, const std::string& note = {},
           const json& views = json::array());
json note(const std::string& title, const std::string& why);  // nothing to show, and why

struct Named { std::string name; json to; };  // to: null when there is nothing to open
using Namer = std::function<std::optional<Named>(uintptr_t address)>;

// Assembly of the function at start, up to 4000 instructions. Reads only. Calls and jumps to
// what namer knows get that name. targets, when given, only collects the direct call and jump
// addresses, so a caller can look their names up first.
void assembly(Listing& out, uintptr_t start, const Namer& namer, std::vector<uintptr_t>* targets = nullptr);

// C# through the helper. spec: {file, assembly, dirs, bundle, token, mvid, title, view} from the
// C# bridge. {ready:false} while it reads; ask again with the same spec.
json csharp(const json& spec, const std::string& signature);
// The C# bridge's answer ({spec, signature} or {title, note}) as an explorer.code reply.
json from_bridge(const json& found);
void stop();
unsigned long reader_pid();  // the running reader, for tests; 0 before the first start

// Zeroes the C# reader inside a copy of this DLL's file, for exported menus.
void strip_helper(std::string& file_bytes);

bool gunzip(std::string_view gz, std::string& out, size_t max);

}
