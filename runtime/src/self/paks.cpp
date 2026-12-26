// Every number here comes from a file and is checked before use.
#include "self/paks.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <vector>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {
constexpr uint32_t kPakMagic = 0x5A6F12E1;
constexpr size_t kMaxText = 4096, kMaxFiles = 2000;

template <class T> T get(const char* at)
{
    T v;
    std::memcpy(&v, at, sizeof v);
    return v;
}

bool read_at(std::ifstream& in, uint64_t offset, char* out, size_t n)
{
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    return in.read(out, static_cast<std::streamsize>(n)).good();
}

// An Unreal string: an int32 length with the ending zero, negative when the text is UTF-16.
std::string fstring(std::ifstream& in, uint64_t offset, uint64_t room)
{
    char head[4];
    if (room < 4 || !read_at(in, offset, head, 4)) return {};
    const int64_t len = get<int32_t>(head);
    const bool wide = len < 0;
    const uint64_t chars = static_cast<uint64_t>(wide ? -len : len), bytes = chars * (wide ? 2 : 1);
    if (!chars || chars > kMaxText || bytes > room - 4) return {};
    std::string raw(static_cast<size_t>(bytes), '\0');
    if (!read_at(in, offset + 4, raw.data(), raw.size())) return {};
    std::string out;
    if (wide) {
        std::wstring w(static_cast<size_t>(chars), L'\0');
        std::memcpy(w.data(), raw.data(), raw.size());
        out = util::narrow(w.substr(0, w.find(L'\0')));
    } else {
        out = raw.substr(0, raw.find('\0'));
    }
    for (char& c : out)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) c = '?';  // no forged lines in the report
    return out;
}
}

std::optional<Pak> read_pak(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return std::nullopt;
    const std::streamoff end = in.tellg();
    if (end < 24) return std::nullopt;
    const uint64_t size = static_cast<uint64_t>(end);
    // The footer grew over the versions, so look for its magic in the last bytes, from the end.
    std::vector<char> tail(static_cast<size_t>(std::min<uint64_t>(size, 512)));
    const uint64_t start = size - tail.size();
    if (!read_at(in, start, tail.data(), tail.size())) return std::nullopt;
    for (size_t i = tail.size() - 24 + 1; i-- > 0;) {
        if (get<uint32_t>(&tail[i]) != kPakMagic) continue;
        const int32_t version = get<int32_t>(&tail[i + 4]);
        const int64_t offset = get<int64_t>(&tail[i + 8]), length = get<int64_t>(&tail[i + 16]);
        const uint64_t footer = start + i;
        if (version < 1 || version > 20 || offset < 0 || length < 0 || static_cast<uint64_t>(offset) > footer ||
            static_cast<uint64_t>(length) > footer - offset) continue;
        Pak pak;
        pak.version = version;
        if (version >= 4) {
            char flag = 0;
            if (!footer || !read_at(in, footer - 1, &flag, 1)) return std::nullopt;
            pak.locked = flag != 0;
        }
        if (!pak.locked.value_or(false)) pak.mount = fstring(in, offset, length);
        return pak;
    }
    return std::nullopt;
}

std::string paks_text(const fs::path& folder)
{
    std::vector<fs::path> found;
    bool more = false;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), done;
    for (; !ec && it != done; it.increment(ec)) {
        const std::wstring ext = it->path().extension().wstring();
        if (_wcsicmp(ext.c_str(), L".pak") && _wcsicmp(ext.c_str(), L".utoc")) continue;
        std::error_code not_file;
        if (!it->is_regular_file(not_file)) continue;
        if (found.size() == kMaxFiles) { more = true; break; }
        found.push_back(it->path());
    }
    if (found.empty()) return {};
    std::sort(found.begin(), found.end());

    std::string out = "A pak is a file that holds a game's content. Its mount point is the folder inside the game where "
                      "that content goes, and a mod pak should use the same one as the game's pak.\r\n"
                      "A locked file list is encrypted, so Seer cannot show its mount point.\r\n";
    for (auto& file : found) {
        std::error_code size_error;
        const auto size = fs::file_size(file, size_error);
        out += std::format("\r\n{}\r\n  size: {} bytes\r\n", util::narrow(file.lexically_relative(folder).generic_wstring()),
                           size_error ? 0 : size);
        if (!_wcsicmp(file.extension().c_str(), L".utoc")) {
            std::ifstream in(file, std::ios::binary);
            char head[17];
            if (read_at(in, 0, head, sizeof head) && !std::memcmp(head, "-==--==--==--==-", 16))
                out += std::format("  utoc version: {}\r\n", static_cast<int>(static_cast<unsigned char>(head[16])));
            else out += "  not a utoc file Seer can read\r\n";
            continue;
        }
        const auto pak = read_pak(file);
        if (!pak) { out += "  not a pak file Seer can read\r\n"; continue; }
        out += std::format("  pak version: {}\r\n", pak->version);
        if (pak->locked) out += std::format("  file list: {}\r\n", *pak->locked ? "locked" : "not locked");
        if (!pak->locked.value_or(false))
            out += std::format("  mount point: {}\r\n", pak->mount.empty() ? "could not be read" : pak->mount);
    }
    if (more) out += std::format("\r\nOnly the first {} files are listed.\r\n", kMaxFiles);
    return out;
}

}
