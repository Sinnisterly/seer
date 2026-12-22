// A file that a reader or antivirus holds for a moment is still saved. One that stays
// held is reported once and left as it was.
#include <loathe/files.hpp>
#include <loathe/log.hpp>

#include <windows.h>

#include <cstdio>
#include <string>
#include <thread>

namespace files = loathe::files;

int main()
{
    const auto dir = files::fs::temp_directory_path() / ("seer-save-" + std::to_string(GetCurrentProcessId()));
    files::fs::create_directories(dir);
    const auto path = dir / "held.json", tmp = dir / "held.json.tmp", log = dir / "seer.log";
    loathe::log::init(log.wstring(), false);
    files::write_atomic(path, "old");
    // Like any reader: this is what Node's readFileSync shares.
    auto hold = [&] { return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); };
    int failed = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) printf("FAILED: %s\n", what), failed = 1;
    };

    HANDLE h = hold();
    std::thread release([h] { Sleep(100); CloseHandle(h); });
    check(files::write_atomic(path, "new"), "a file held for 100 ms was not saved");
    release.join();
    check(files::read(path) == "new", "the new text is not in the file");

    h = hold();
    const ULONGLONG started = GetTickCount64();
    check(!files::write_atomic(path, "newer"), "a file that stays held was reported as saved");
    const ULONGLONG took = GetTickCount64() - started;
    CloseHandle(h);
    printf("gave up after %llu ms\n", took);
    check(took < 1000, "giving up took too long");
    check(files::read(path) == "new", "the old file was not kept");
    check(!files::fs::exists(tmp), "the temporary file was left behind");

    loathe::log::shutdown();
    const std::string text = files::read(log).value_or("");
    size_t warnings = 0;
    for (size_t at = text.find("Could not save"); at != std::string::npos; at = text.find("Could not save", at + 1)) warnings++;
    check(warnings == 1, "expected one warning, for the file that stayed held");
    check(text.find("(error 5)") != std::string::npos, "the warning does not name the error");

    std::error_code ec;
    files::fs::remove_all(dir, ec);
    return failed;
}
