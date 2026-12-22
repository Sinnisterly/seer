#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <cstdio>

namespace loathe::files {

std::optional<std::string> read(const fs::path& path)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    LARGE_INTEGER size{};
    std::optional<std::string> out;
    if (GetFileSizeEx(h, &size) && size.QuadPart < (64ll << 20)) {
        std::string data((size_t)size.QuadPart, '\0');
        DWORD got = 0;
        if (data.empty() || ReadFile(h, data.data(), (DWORD)data.size(), &got, nullptr)) {
            data.resize(got);
            // Drop a UTF-8 byte order mark some editors add.
            if (data.size() >= 3 && (uint8_t)data[0] == 0xEF && (uint8_t)data[1] == 0xBB && (uint8_t)data[2] == 0xBF) data.erase(0, 3);
            out = std::move(data);
        }
    }
    CloseHandle(h);
    return out;
}

bool write_atomic(const fs::path& path, std::string_view data, bool quiet)
{
    fs::path tmp = path;
    tmp += L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    // At process exit a thread that was stopped mid-write still has the temporary file open.
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION) {
        tmp += L"2";
        h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) {
        if (!quiet) log::warn("Files", "Could not write {} (error {})", util::narrow(path.filename().wstring()), GetLastError());
        return false;
    }
    DWORD wrote = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &wrote, nullptr) && wrote == data.size();
    ok = FlushFileBuffers(h) && ok;
    DWORD error = ok ? 0 : GetLastError();
    CloseHandle(h);
    // A reader or antivirus can hold the old file for a moment, so the swap is tried for 200 ms.
    for (const ULONGLONG until = GetTickCount64() + 200; ok;) {
        if (MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        error = GetLastError();
        ok = (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION) && GetTickCount64() < until;
        if (ok) Sleep(10);
    }
    if (!ok) {
        DeleteFileW(tmp.c_str());
        if (!quiet) log::warn("Files", "Could not save {} (error {})", util::narrow(path.filename().wstring()), error);
    }
    return ok;
}

void keep_backup(const fs::path& path)
{
    fs::path bak = path;
    bak += L".bak";
    auto now = read(path);
    if (!now) return;
    auto old = read(bak);
    if (old && *old == *now) return;
    write_atomic(bak, *now);
}

fs::path move_broken(const fs::path& path)
{
    std::wstring base = path.stem().wstring() + L".broken." + util::widen(util::now_stamp());
    for (int n = 1;; n++) {
        fs::path to = path.parent_path() / (base + (n > 1 ? L"-" + std::to_wstring(n) : L"") + path.extension().wstring());
        if (MoveFileExW(path.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED)) return to;
        // Something holding the file open can block the move but not a copy.
        if (GetLastError() != ERROR_ALREADY_EXISTS && CopyFileW(path.c_str(), to.c_str(), TRUE)) return to;
        const DWORD error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) return {};
    }
}

// Removes // and /* */ comments and trailing commas, leaving strings alone.
static std::string relax(std::string_view in)
{
    std::string out;
    out.reserve(in.size());
    bool str = false;
    for (size_t i = 0; i < in.size(); i++) {
        char c = in[i];
        if (str) {
            out += c;
            if (c == '\\' && i + 1 < in.size()) out += in[++i];
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') { str = true; out += c; continue; }
        if (c == '/' && i + 1 < in.size() && in[i + 1] == '/') {
            while (i < in.size() && in[i] != '\n') i++;
            out += '\n';
            continue;
        }
        if (c == '/' && i + 1 < in.size() && in[i + 1] == '*') {
            i += 2;
            while (i + 1 < in.size() && !(in[i] == '*' && in[i + 1] == '/')) i++;
            i++;
            out += ' ';
            continue;
        }
        out += c;
    }
    // Second pass: a comma followed only by whitespace before } or ] goes away.
    std::string res;
    res.reserve(out.size());
    str = false;
    for (size_t i = 0; i < out.size(); i++) {
        char c = out[i];
        if (str) {
            res += c;
            if (c == '\\' && i + 1 < out.size()) res += out[++i];
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') str = true;
        if (c == ',') {
            size_t j = i + 1;
            while (j < out.size() && isspace((unsigned char)out[j])) j++;
            if (j < out.size() && (out[j] == '}' || out[j] == ']')) continue;
        }
        res += c;
    }
    return res;
}

std::optional<json> parse_relaxed(std::string_view text, std::string* error)
{
    try {
        return json::parse(relax(text));
    } catch (const json::exception& e) {
        if (error) *error = e.what();
        return std::nullopt;
    }
}

JsonLoad load_json(const fs::path& path)
{
    JsonLoad r;
    std::string name = util::narrow(path.filename().wstring());
    auto text = read(path);
    if (text) {
        std::string err;
        auto doc = parse_relaxed(*text, &err);
        if (doc && doc->is_object()) {
            r.doc = std::move(*doc);
            r.from = JsonLoad::From::File;
            keep_backup(path);
            return r;
        }
        r.problems.push_back(err.empty() ? "the file is not a JSON object" : err);
        r.moved_to = move_broken(path);
        log::warn("Files", "{} could not be read ({}). Moved it to {}.", name, r.problems.back(),
                  util::narrow(r.moved_to.filename().wstring()));
    }
    // A file the user deleted means "use the defaults", so .bak is only used for broken files.
    if (!text) return r;
    fs::path bak = path;
    bak += L".bak";
    if (auto b = read(bak)) {
        if (auto doc = parse_relaxed(*b); doc && doc->is_object()) {
            r.doc = std::move(*doc);
            r.from = JsonLoad::From::Backup;
            log::info("Files", "Using the last good copy of {}", name);
            if (!r.moved_to.empty()) write_atomic(path, r.doc.dump(2));
            return r;
        }
    }
    return r;
}

bool rewrite_clean(const fs::path& path, const json& clean)
{
    auto moved = move_broken(path);
    if (moved.empty()) {
        log::warn("Files", "Could not keep a copy of {}, so it was left as it is", util::narrow(path.filename().wstring()));
        return false;
    }
    log::info("Files", "Kept your original {} as {}", util::narrow(path.filename().wstring()), util::narrow(moved.filename().wstring()));
    bool ok = write_atomic(path, clean.dump(2));
    if (ok) keep_backup(path);
    return ok;
}

}
