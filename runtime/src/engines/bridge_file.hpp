#pragma once
// The bridge must be a file for ExecuteInDefaultAppDomain. It goes in %TEMP%\Seer,
// named by its size and checksum so a newer Seer never loads an older copy.
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

namespace loathe::engines {

// Other programs can write the folder, so only a file with exactly these bytes is used. The
// handle stays open for good: nobody can swap the file between this check and the load.
inline bool hold_if_same(const std::filesystem::path& file, const std::string& bytes)
{
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::string have(bytes.size(), '\0');
    DWORD got = 0;
    if (GetFileSizeEx(h, &size) && (uint64_t)size.QuadPart == bytes.size() &&
        ReadFile(h, have.data(), (DWORD)have.size(), &got, nullptr) && got == have.size() && have == bytes)
        return true;
    CloseHandle(h);
    return false;
}

inline std::filesystem::path write_bridge(const std::filesystem::path& dir, const std::string& bytes)
{
    namespace fs = std::filesystem;
    uint32_t sum = 2166136261u;
    for (unsigned char c : bytes) sum = (sum ^ c) * 16777619u;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::wstring name = std::format(L"LoatheBridgeNet-{:x}-{:08x}", bytes.size(), sum);
    fs::path file = dir / (name + L".dll");
    if (hold_if_same(file, bytes)) return file;
    // Missing or altered: write our own copy under a new name, then try to put it in place.
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    fs::path fresh = dir / std::format(L"{}-{}-{}.dll", name, GetCurrentProcessId(), now.QuadPart);
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)bytes.size());
        if (!out) return {};
    }
    const bool moved = MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
    // Another game may have put an identical copy there at the same moment.
    if (hold_if_same(file, bytes)) {
        if (!moved) fs::remove(fresh, ec);
        return file;
    }
    return hold_if_same(fresh, bytes) ? fresh : fs::path{};
}

}
