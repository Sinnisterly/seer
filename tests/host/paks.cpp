// Made-up paks of several versions.
#include "self/paks.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace loathe;

namespace {
int failed = 0;
void check(bool ok, const char* what)
{
    if (ok) return;
    printf("failed: %s\n", what);
    failed = 1;
}

template <class T> void put(std::string& s, T v) { s.append(reinterpret_cast<const char*>(&v), sizeof v); }

std::string pak(int version, const std::string& mount, bool locked = false, bool wide = false, int64_t index_size = -1)
{
    std::string s = "file data";
    const int64_t offset = static_cast<int64_t>(s.size());
    if (wide) {
        put(s, static_cast<int32_t>(-static_cast<int>(mount.size() + 1)));
        for (char c : mount) put(s, static_cast<wchar_t>(c));
        put(s, L'\0');
    } else {
        put(s, static_cast<int32_t>(mount.size() + 1));
        s += mount;
        s += '\0';
    }
    const int64_t length = static_cast<int64_t>(s.size()) - offset;
    if (version >= 7) s.append(16, '\x4B');  // the key id
    if (version >= 4) s += locked ? '\1' : '\0';
    put(s, static_cast<uint32_t>(0x5A6F12E1));
    put(s, static_cast<int32_t>(version));
    put(s, offset);
    put(s, index_size < 0 ? length : index_size);
    s.append(20, '\x11');  // hash
    if (version == 9) s += '\0';
    if (version >= 8) s.append(160, '\0');  // compression names
    return s;
}

void write(const fs::path& file, const std::string& data)
{
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << data;
}
}

int main()
{
    const fs::path root = fs::temp_directory_path() / "seer_paks_test";
    fs::remove_all(root);
    fs::create_directories(root);
    check(self::paks_text(root).empty(), "an empty folder gives no text");
    check(self::paks_text(root / "missing").empty(), "a missing folder gives no text");

    auto read = [&](const std::string& data) {
        write(root / "one.bin", data);
        return self::read_pak(root / "one.bin");
    };
    auto p = read(pak(3, "../../../Old/"));
    check(p && p->version == 3 && !p->locked && p->mount == "../../../Old/", "version 3");
    p = read(pak(9, "../../../Game/"));
    check(p && p->version == 9 && p->locked == false && p->mount == "../../../Game/", "version 9");
    p = read(pak(11, "../../../"));
    check(p && p->version == 11 && p->locked == false && p->mount == "../../../", "version 11");
    p = read(pak(11, "../../../", true));
    check(p && p->locked == true && p->mount.empty(), "locked");
    p = read(pak(8, "../../../Wide/", false, true));
    check(p && p->mount == "../../../Wide/", "UTF-16 mount point");
    p = read(pak(11, "a\r\nb"));
    check(p && p->mount == "a??b", "control characters");
    p = read(pak(11, std::string(5000, 'a')));
    check(p && p->mount.empty(), "a mount point that is too long");
    check(!read(pak(11, "x", false, false, 100000)), "a wrong size");
    const std::string whole = pak(11, "../../../");
    check(!read(whole.substr(0, whole.size() - 200)), "a cut-off file");
    check(!read(""), "an empty file");
    fs::remove(root / "one.bin");

    write(root / "game.pak", pak(11, "../../../"));
    write(root / "~mods" / "mod.PAK", pak(3, "../../../Mod/"));
    write(root / "locked.pak", pak(11, "secret", true));
    write(root / "broken.pak", "junk");
    write(root / "game.utoc", std::string("-==--==--==--==-") + '\5' + std::string(32, '\0'));
    const std::string text = self::paks_text(root);
    auto has = [&](const char* s) { return text.find(s) != std::string::npos; };
    check(has("~mods/mod.PAK") && has("../../../Mod/"), "a subfolder");
    check(has("file list: locked") && !has("secret"), "a locked list shows no mount point");
    check(has("utoc version: 5"), "utoc");
    check(has("not a pak file"), "a broken pak");
    check(!has("KKKK"), "no key id");

    fs::remove_all(root);
    return failed;
}
