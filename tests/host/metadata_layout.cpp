#include "engines/bridge_file.hpp"
#include "engines/godot_hint.hpp"
#include "self/metadata_layout.hpp"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

using namespace loathe::metadata;

// The bridge is loaded into the game, so a file someone else left in its folder must never be used.
static void bridge_file()
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::current_path() / "seer-bridge-test";
    fs::remove_all(dir);
    const std::string bytes = "MZ genuine bridge", planted(bytes.size(), 'E');
    auto check = [](bool ok, const char* what) {
        if (ok) return;
        std::cerr << what << "\n";
        std::exit(1);
    };
    auto text = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto overwrite = [&](const fs::path& p) { std::ofstream(p, std::ios::binary | std::ios::trunc) << planted; };

    const fs::path file = loathe::engines::write_bridge(dir, bytes);
    check(text(file) == bytes, "The bridge was not written");
    const fs::path other = dir.parent_path() / "seer-bridge-test-2";
    fs::remove_all(other);
    fs::create_directories(other);
    overwrite(other / file.filename());
    check(text(loathe::engines::write_bridge(other, bytes)) == bytes, "A planted file of the same size was used");

    // A planted file that cannot be replaced: another name, never the stale file.
    const fs::path third = dir.parent_path() / "seer-bridge-test-3";
    fs::remove_all(third);
    fs::create_directories(third);
    overwrite(third / file.filename());
    HANDLE held = CreateFileW((third / file.filename()).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const fs::path fresh = loathe::engines::write_bridge(third, bytes);
    check(text(fresh) == bytes, "No bridge when the planted file cannot be replaced");
    CloseHandle(held);

    // Until the runtime loads it, the file we checked cannot be swapped.
    overwrite(fresh);
    check(text(fresh) == bytes, "The checked bridge could be overwritten");
}

static void put(std::string& s, size_t at, uint32_t n) { std::memcpy(s.data() + at, &n, 4); }

static std::string fixture(unsigned version, unsigned stride, unsigned count)
{
    const auto header = 8 + stride * count;
    std::string s(header + 8 * count, 0);
    put(s, 0, 0xFAB11BAFu);
    put(s, 4, version);
    for (unsigned i = 0; i < count; ++i) {
        put(s, 8 + i*stride, header + i*8);
        put(s, 12 + i*stride, 8);
        if (stride == 12) put(s, 16 + i*stride, 2);
    }
    return s;
}

static void reject(std::string data, std::string_view expected)
{
    try { validate(data); }
    catch (const std::runtime_error& e) {
        if (std::string_view(e.what()).find(expected) != std::string_view::npos) return;
        throw;
    }
    throw std::runtime_error("Accepted an invalid fixture");
}

// GDScript says what an exported enum can be in its hint text.
static void enum_hints()
{
    using Choices = std::vector<std::pair<std::string, long long>>;
    auto check = [](const char* hint, const Choices& want) {
        if (loathe::enum_hint(hint) == want) return;
        std::cerr << "enum hint " << hint << "\n";
        std::exit(1);
    };
    check("Calm,Angry", { { "Calm", 0 }, { "Angry", 1 } });
    check("Calm:-1,Angry:7,Furious", { { "Calm", -1 }, { "Angry", 7 }, { "Furious", 8 } });
    check("", {});
    check("Calm:loud", {});
    std::string many = "v";
    for (int i = 0; i < 63; i++) many += ",v";
    if (loathe::enum_hint(many).size() != 64) std::exit(1);
    check((many + ",v").c_str(), {});
}

// Plain metadata holding only string literals: the records, then the bytes.
static std::string literals(unsigned version, unsigned stride, const std::vector<uint32_t>& records, const std::string& bytes, unsigned count)
{
    const size_t header = 8 + stride * 8, size = records.size() * 4;
    std::string s(header + size + bytes.size(), 0);
    put(s, 0, 0xFAB11BAFu);
    put(s, 4, version);
    put(s, 8, static_cast<uint32_t>(header));
    for (unsigned i = 0; i < 8; i++) put(s, 8 + i * stride, static_cast<uint32_t>(header + (i ? size + (i > 1 ? bytes.size() : 0) : 0)));
    put(s, 12, static_cast<uint32_t>(size));
    put(s, 12 + stride, static_cast<uint32_t>(bytes.size()));
    if (stride == 12) put(s, 16, count), put(s, 28, count);
    for (size_t i = 0; i < records.size(); i++) put(s, header + i * 4, records[i]);
    s.replace(header + size, bytes.size(), bytes);
    return s;
}

static std::vector<std::string> read_literals(const std::string& data)
{
    std::vector<std::string> out;
    string_literals(data, [&](std::string_view v) { out.emplace_back(v); });
    return out;
}

static void string_literal_tests()
{
    auto check = [](bool ok, const char* what) {
        if (ok) return;
        std::cerr << what << "\n";
        std::exit(1);
    };
    auto refused = [&](const std::string& data, const char* what) {
        try {
            read_literals(data);
        } catch (const std::runtime_error&) {
            return;
        }
        check(false, what);
    };
    const std::vector<std::string> want = { "Hi", "", "there" };
    // Versions 24 to 31: {length, start}. Newer: starts, then the end.
    const auto v29 = literals(29, 8, { 2, 0, 0, 2, 5, 2 }, "Hithere", 0);
    const auto v39 = literals(39, 12, { 0, 2, 2, 7 }, "Hithere", 4);
    check(read_literals(v29) == want, "version 29 literals");
    check(read_literals(v39) == want, "version 39 literals");
    check(read_literals(literals(39, 12, { 2, 0, 5, 2 }, "Hithere", 2)) == std::vector<std::string>{ "Hi", "there" }, "8 byte records with a count");
    refused(v39.substr(0, v39.size() - 1), "a truncated file was read");
    refused(v39.substr(0, 20), "a truncated header was read");
    refused(literals(29, 8, { 8, 0 }, "Hithere", 0), "a length past the data was read");
    refused(literals(29, 8, { 0xFFFFFFFF, 4 }, "Hithere", 0), "a huge length was read");
    refused(literals(29, 8, { 1, 0xFFFFFFFF }, "Hithere", 0), "a start past the data was read");
    refused(literals(39, 12, { 0, 9 }, "Hithere", 2), "an end past the data was read");
    refused(literals(39, 12, { 5, 2 }, "Hithere", 2), "a record that goes backwards was read");
    refused(literals(39, 12, { 0, 2, 7 }, "Hithere", 0x40000000), "an impossible count was read");
    refused(literals(23, 8, { 2, 0 }, "Hi", 0), "version 23 was read");
    refused(literals(35, 8, { 2, 0 }, "Hi", 0), "an unknown record shape was read");

    std::string how;
    auto magic = v39;
    put(magic, 0, 0x12345678);
    check(restore(magic, how) == v39 && how.find("magic") != std::string::npos, "the magic number was not put back");
    auto whole = v39;
    for (size_t i = 0; i < whole.size(); i++) whole[i] ^= "\x11\x22\x33\x44"[i % 4];
    check(restore(whole, how) == v39, "a whole file XOR was not undone");
    auto head = v39;
    for (size_t i = 0; i < 8 + 12 * 8; i++) head[i] ^= "\x11\x22\x33\x44"[i % 4];
    check(restore(head, how) == v39, "a header XOR was not undone");
    check(restore(std::string(400, 'x'), how).empty(), "junk was accepted");
}

int main()
{
    string_literal_tests();
    for (auto version : {16u, 24u, 27u, 29u, 31u, 38u, 39u, 40u}) {
        for (auto stride : {8u, 12u}) {
            auto result = validate(fixture(version, stride, 30));
            if (result.stride != stride || result.version != version || result.sections != 30) return 1;
        }
    }
    auto v39 = fixture(39, 12, 31);
    put(v39, 8 + 12*29 + 4, 0);
    put(v39, 8 + 12*29 + 8, 0);
    if (validate(v39).sections != 31) return 2;
    reject("", "truncated");
    reject(v39.substr(0, 300), "header");
    reject(v39.substr(0, v39.size()-1), "Section 30");
    reject(fixture(41, 12, 31), "Unsupported");
    auto copy = v39;
    put(copy, 0, 0);
    reject(copy, "signature");
    copy = v39;
    put(copy, 20, 380);
    reject(copy, "overlaps");
    copy = v39;
    put(copy, 12, 0xffffffffu);
    reject(copy, "Section 0");
    copy = v39;
    put(copy, 12, 0);
    reject(copy, "no data");
    bridge_file();
    enum_hints();
    std::cout << "Metadata layout regression checks passed.\n";
}
