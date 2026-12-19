#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <windows.h>
#include <shlobj.h>

namespace loathe::paths {

namespace {
HMODULE g_self = nullptr;
fs::path g_dll_dir, g_exe, g_data;

fs::path module_path(HMODULE m)
{
    std::wstring buf(MAX_PATH, L'\0');
    while (true) {
        DWORD n = GetModuleFileNameW(m, buf.data(), (DWORD)buf.size());
        if (n == 0) return {};
        if (n < buf.size()) { buf.resize(n); return fs::path(buf); }
        buf.resize(buf.size() * 2);
    }
}

bool writable(const fs::path& dir)
{
    fs::path probe = dir / L".loathe_write_test";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
}

void init(void* self_module, const std::string& game_id)
{
    g_self = static_cast<HMODULE>(self_module);
    g_exe = module_path(nullptr);
    g_dll_dir = module_path(g_self).parent_path();
    g_data = g_dll_dir;
    if (!writable(g_data)) {
        // Program Files and similar. Fall back to %AppData%\Loathe\<game>.
        PWSTR appdata = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
            fs::path p = fs::path(appdata) / L"Loathe" / util::widen(game_id.empty() ? "unknown" : game_id);
            CoTaskMemFree(appdata);
            std::error_code ec;
            fs::create_directories(p, ec);
            if (!ec) g_data = p;
        }
    }
}

void* self() { return g_self; }
fs::path dll_dir() { return g_dll_dir; }
fs::path exe_path() { return g_exe; }
std::string exe_name() { return util::narrow(g_exe.filename().wstring()); }
fs::path data_dir() { return g_data; }
fs::path file(const std::string& name) { return g_data / util::widen(name); }

}
