// The code view: the C# reader (when this exe carries it), assembly, Unreal script bytecode,
// GDScript tokens and packs, and what happens to damaged input.
#include "engines/gdscript_code.hpp"
#include "engines/unreal_code.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"
#include "self/code.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace loathe;
namespace fs = std::filesystem;

static int failures;
static void check(bool ok, const char* what)
{
    if (ok) return;
    printf("FAILED: %s\n", what);
    failures++;
}
#define CHECK(x) check((x), #x)

static bool has(const json& reply, const char* key, const std::string& text)
{
    return reply.value(key, "").find(text) != std::string::npos;
}

// ---------- GDScript ----------

struct Bytes
{
    std::vector<uint8_t> b;
    void u8(uint8_t v) { b.push_back(v); }
    void u32(uint32_t v) { add(&v, 4); }
    void u64(uint64_t v) { add(&v, 8); }
    void f32(float v) { add(&v, 4); }
    void add(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
};

// var hp = 10
// func hit(amount):
//     hp -= amount
//     die()
static std::vector<uint8_t> gd_sample(uint32_t version)
{
    const char* names[] = { "hp", "hit", "amount", "die" };
    Bytes d;
    d.u32(4), d.u32(1), d.u32(3);  // names, literals, lines that start
    if (version == 100) d.u32(0);
    const std::pair<int, int> tokens[] = {
        { 70, 0 }, { 2, 0 }, { 28, 0 }, { 3, 0 },
        { 60, 0 }, { 2, 1 }, { 77, 0 }, { 2, 2 }, { 78, 0 }, { 84, 0 },
        { 2, 0 }, { 30, 0 }, { 2, 2 },
        { 2, 3 }, { 77, 0 }, { 78, 0 },
    };
    d.u32((uint32_t)std::size(tokens));
    for (std::string n : names) {
        d.u32((uint32_t)n.size());
        for (char c : n) d.u32((uint32_t)c ^ 0xB6B6B6B6);
    }
    d.u32(2), d.u32(10);  // the int 10
    for (auto [token, line] : { std::pair{ 4, 2 }, { 10, 3 }, { 13, 4 } }) d.u32(token), d.u32(line);
    for (auto [token, column] : { std::pair{ 4, 1 }, { 10, 5 }, { 13, 5 } }) d.u32(token), d.u32(column);
    for (auto [type, index] : tokens) {
        int t = version == 100 && type > 83 ? type - 1 : type;
        const uint32_t word = (uint32_t)t | (uint32_t)index << 8;
        if (index) d.u32(word | 0x80);
        else d.u8((uint8_t)t);
        d.u32(1);
    }
    return d.b;
}

static void test_gdscript(const fs::path& dir)
{
    using namespace engines;
    for (uint32_t version : { 100u, 101u }) {
        const auto sample = gd_sample(version);
        std::vector<GdToken> tokens;
        std::string why;
        CHECK(gd_read_tokens(version, sample, tokens, why));
        code::Listing out;
        gd_rebuild(out, tokens, {});
        CHECK(out.text == "var hp = 10\nfunc hit(amount):\n\thp -= amount\n\tdie()\n");
        const auto uses = gd_used_by(tokens, "hp");
        CHECK(uses.size() == 1 && uses[0].function == "hit" && uses[0].how == "writes");
        CHECK(gd_uses(tokens, "hit", { "die", "hp" }).size() == 2);
        // Every shorter file is refused rather than read past its end.
        for (size_t n = 0; n < sample.size(); n++)
            if (gd_read_tokens(version, { sample.data(), n }, tokens, why)) {
                check(false, "a truncated script was accepted");
                break;
            }
        auto bad = sample;
        std::memset(bad.data(), 0xFF, 4);  // billions of identifiers
        CHECK(!gd_read_tokens(version, bad, tokens, why) && !why.empty());
    }
    std::vector<GdToken> tokens;
    std::string why;
    CHECK(!gd_read_tokens(7, gd_sample(101), tokens, why) && why.find("version 7") != std::string::npos);

    const std::string source = "var hp = 10  # \"die()\"\n\nfunc hit(amount):\n\thp -= amount\n\tdie()\n\nfunc die():\n\tprint(\"hp\")\n";
    const auto lexed = gd_lex(source);
    CHECK(gd_used_by(lexed, "die").size() == 1 && gd_used_by(lexed, "die")[0].function == "hit");
    CHECK(gd_used_by(lexed, "hp").size() == 1);  // not the comment, not the string

    // A version 3 pack with a plain compiled script and an encrypted one.
    const auto script = gd_sample(101);
    auto pack = [&](uint32_t flags) {
        Bytes body;
        body.add("GDSC", 4), body.u32(101), body.u32(0);
        body.add(script.data(), script.size());
        Bytes p;
        p.add("GDPC", 4), p.u32(3), p.u32(4), p.u32(5), p.u32(0), p.u32(flags);
        const size_t base = 4 * 6 + 8 + 8 + 16 * 4;
        p.u64(base), p.u64(base + body.b.size());
        for (int i = 0; i < 16; i++) p.u32(0);
        p.add(body.b.data(), body.b.size());
        p.u32(2);
        for (const char* name : { "a.gdc", "b.gdc" }) {
            p.u32(8);
            char padded[8]{};
            std::memcpy(padded, name, std::strlen(name));
            p.add(padded, 8);
            p.u64(0), p.u64(body.b.size());
            p.u64(0), p.u64(0);
            p.u32(name[0] == 'b' ? 1 : 0);
        }
        return p.b;
    };
    const auto write = [&](const std::vector<uint8_t>& b) {
        const auto file = dir / "test.pck";
        std::ofstream(file, std::ios::binary).write((const char*)b.data(), b.size());
        return file;
    };
    const std::vector<GdFile> files = { { "res://a.gd", "A", "", { "hit" }, { "hp" } }, { "res://b.gd", "B", "", { "f" }, {} } };
    {
        GdScripts g(write(pack(2)), {});
        auto r = g.code({ { "id", "gs:res://a.gd" } }, files);
        CHECK(r["language"] == "gdscript" && has(r, "text", "hp -= amount") && !r["links"].empty());
        r = g.code({ { "id", "gs:res://a.gd" }, { "member", "hit" } }, files);
        CHECK(r.value("text", "").rfind("func hit(amount):", 0) == 0);
        r = g.code({ { "id", "gs:res://b.gd" } }, files);
        CHECK(r["language"] == "signature" && has(r, "note", "encrypted") && has(r, "text", "func f()"));
        const auto used = g.used_by({ { "id", "gs:res://a.gd" }, { "member", "hp" } }, files);
        CHECK(used["rows"].size() == 1 && used["rows"][0]["member"] == "hit" && has(used, "note", "could not be read"));
    }
    {
        GdScripts g(write(pack(1)), {});  // the list of files is encrypted: nothing is read, even with source
        const auto r = g.code({ { "id", "gs:res://a.gd" } }, { { "res://a.gd", "A", "var secret = 1\n", {}, { "secret" } } });
        CHECK(has(r, "note", "encrypted") && !has(r, "text", "= 1"));
    }
    const auto whole = pack(2);
    for (size_t n = 0; n < whole.size(); n += 7) read_pck(write({ whole.begin(), whole.begin() + n }));
    CHECK(!read_pck(write({ whole.begin(), whole.begin() + 60 })).ok);
}

// ---------- Unreal ----------

static void test_unreal()
{
    using namespace engines;
    ScriptNames names;
    names.object = [](uint64_t p) -> std::optional<code::Named> {
        if (p == 0x1000) return code::Named{ "Hero.Jump", { { "id", "uobj:0x2000" }, { "member", "Jump" } } };
        return std::nullopt;
    };
    names.property = [](uint64_t p) -> std::optional<code::Named> {
        if (p == 0x3000) return code::Named{ "Health", nullptr };
        return std::nullopt;
    };
    names.name = [](int32_t i, int32_t) -> std::optional<std::string> {
        if (i == 5) return "Fire";
        return std::nullopt;
    };
    auto list = [&](const Bytes& b, const ScriptFormat& f, std::string& why) {
        code::Listing out;
        why = script_listing(out, b.b, f, names);
        return out;
    };
    std::string why;

    // Health = 5; if (true) { Jump() }; while (false) { Fire() }; return
    Bytes b;
    b.u8(0x0F), b.u64(0x3000), b.u8(0x01), b.u64(0x3000), b.u8(0x1D), b.u32(5);  // 0..22
    const size_t if_at = b.b.size();
    b.u8(0x07), b.u32(0), b.u8(0x27);
    b.u8(0x1C), b.u64(0x1000), b.u8(0x16);
    const uint32_t after_if = (uint32_t)b.b.size();
    std::memcpy(b.b.data() + if_at + 1, &after_if, 4);
    const uint32_t top = (uint32_t)b.b.size();
    b.u8(0x07), b.u32(0), b.u8(0x28);
    b.u8(0x1B), b.u32(5), b.u32(5), b.u32(0), b.u8(0x16);
    b.u8(0x06), b.u32(top);
    const uint32_t after_loop = (uint32_t)b.b.size();
    std::memcpy(b.b.data() + top + 1, &after_loop, 4);
    b.u8(0x04), b.u8(0x0B), b.u8(0x53);
    auto out = list(b, {}, why);
    CHECK(why.empty());
    CHECK(out.text == "Health = 5\nif (true) {\n    Hero.Jump()\n}\nwhile (false) {\n    Fire()\n}\nreturn\n");
    CHECK(out.links.size() == 1 && out.links[0]["to"]["member"] == "Jump");

    // A jump into the middle of the if: labels, no if.
    Bytes j = b;
    const uint32_t inside = (uint32_t)if_at + 6;
    j.b.pop_back();
    j.u8(0x06), j.u32(inside), j.u8(0x53);
    out = list(j, {}, why);
    CHECK(why.empty() && out.text.find("if not (true) goto L_") != std::string::npos && out.text.find("if (true)") == std::string::npos);

    // An unknown instruction stops the listing and says where.
    Bytes u;
    u.u8(0x25), u.u8(0xEE), u.u8(0x53);
    out = list(u, {}, why);
    CHECK(why.find("0xEE") != std::string::npos && out.text == "0\n");

    // A pointer to nothing the game has is not shown as code.
    Bytes p;
    p.u8(0x00), p.u64(0xDEAD), p.u8(0x53);
    list(p, {}, why);
    CHECK(!why.empty());

    for (size_t n = 0; n < b.b.size(); n++) {
        Bytes cut;
        cut.b.assign(b.b.begin(), b.b.begin() + n);
        list(cut, {}, why);
        if (why.empty()) check(false, "truncated bytecode was read as whole");
    }
    Bytes deep;
    for (int i = 0; i < 100000; i++) deep.u8(0x67);
    list(deep, {}, why);
    CHECK(why.find("deeply") != std::string::npos);

    // UE5 doubles, and UE3's 16 bit jumps and 4 byte pointers.
    Bytes v;
    v.u8(0x23);
    for (double d : { 1.0, 2.0, 3.0 }) v.add(&d, 8);
    v.u8(0x53);
    out = list(v, { false, true, 8 }, why);
    CHECK(why.empty() && out.text == "Vector(1, 2, 3)\n");
    Bytes o;
    o.u8(0x07), o.b.push_back(10), o.b.push_back(0), o.u8(0x27), o.u8(0x1C), o.u32(0x1000), o.u8(0x16), o.u8(0x53);
    out = list(o, { true, false, 4 }, why);
    CHECK(why.empty() && out.text == "if (true) {\n    Hero.Jump()\n}\n");
}

// ---------- assembly ----------

__declspec(noinline) int leaf(volatile int x) { return x * 3; }
__declspec(noinline) int caller(volatile int x) { return leaf(x) + leaf(x + 1); }

static void test_assembly()
{
    volatile int keep = caller(2);
    (void)keep;
    std::vector<uintptr_t> targets;
    code::Listing out;
    code::assembly(out, (uintptr_t)&caller, nullptr, &targets);
    CHECK(!targets.empty() && out.text.empty());
    code::assembly(out, (uintptr_t)&caller, [](uintptr_t at) -> std::optional<code::Named> {
        if (at == (uintptr_t)&leaf) return code::Named{ "leaf", { { "id", "0x1" } } };
        return std::nullopt;
    });
    CHECK(out.text.find("call leaf") != std::string::npos && !out.links.empty());
    code::Listing bad;
    code::assembly(bad, 16, nullptr);
    CHECK(bad.text.find("no readable code") != std::string::npos);

    code::Listing wide;
    wide.add("\xC3\xA9\xF0\x9F\x8E\xAE");  // e acute and a game pad: 3 UTF-16 units
    wide.link("x", { { "id", "a" } });
    CHECK(wide.links[0]["start"] == 3 && wide.links[0]["end"] == 4);
}

// ---------- the C# reader ----------

static json wait_for(const json& spec)
{
    for (int i = 0; i < 3000; i++) {
        json r = code::csharp(spec, "void Damage(int amount)");
        if (r.value("ready", false)) return r;
        Sleep(10);
    }
    return { { "note", "timed out" } };
}

static std::string file_bytes(const fs::path& path)
{
    std::ifstream f(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), {} };
}

static void test_reader(const fs::path& dir)
{
    const HMODULE self = GetModuleHandleW(nullptr);
    HRSRC r = FindResourceW(self, L"HELPER2", MAKEINTRESOURCEW(10));
    if (!r) {
        printf("This build carries no C# reader.\n");
        const json reply = wait_for({ { "title", "T" } });
        CHECK(has(reply, "note", "no C# reader") && reply["text"] == "void Damage(int amount)");
        return;
    }
    // Exported menus: the reader's bytes are gone from a copy of the file.
    const std::string carried((const char*)LockResource(LoadResource(self, r)), 64);
    std::string copy = file_bytes(paths::exe_path());
    CHECK(copy.find(carried) != std::string::npos);
    const size_t size = copy.size();
    code::strip_helper(copy);
    CHECK(copy.size() == size && copy.find(carried) == std::string::npos);

    std::string unpacked;
    const std::string packed((const char*)LockResource(LoadResource(self, r)), SizeofResource(self, r));
    CHECK(code::gunzip(packed, unpacked, 32 << 20) && unpacked.size() > 1000000);
    CHECK(!code::gunzip(packed.substr(0, packed.size() / 2), unpacked, 32 << 20));
    CHECK(!code::gunzip(packed, unpacked, 1000));
    for (size_t at = 20; at < 2000; at += 97) {
        std::string bad = packed;
        bad[at] ^= 0x55;
        code::gunzip(bad, unpacked, 32 << 20);  // whatever it says, it stays inside its bounds
    }

    std::error_code ec;
    fs::remove_all(dir / "seer_helper", ec);
    const fs::path assembly = dir / "CodeFixture.dll";
    json spec = { { "file", util::narrow(assembly.wstring()) }, { "assembly", "CodeFixture" }, { "dirs", json::array() },
                  { "bundle", "" }, { "token", 0x06000001 }, { "mvid", "" }, { "title", "Fixture.Player.Damage" },
                  { "view", "csharp" } };

    // Something in the way of the folder, as when an antivirus blocks it.
    std::ofstream(dir / "seer_helper") << "in the way";
    json reply = wait_for(spec);
    CHECK(reply["language"] == "signature" && has(reply, "note", "antivirus") && reply["text"] == "void Damage(int amount)");
    fs::remove(dir / "seer_helper", ec);

    // An earlier reader is cleaned up. A folder Seer did not name is left alone.
    fs::create_directories(dir / "seer_helper" / "0123456789abcdef");
    fs::create_directories(dir / "seer_helper" / "someone else's");
    reply = wait_for(spec);
    CHECK(!fs::exists(dir / "seer_helper" / "0123456789abcdef") && fs::exists(dir / "seer_helper" / "someone else's"));
    CHECK(reply["language"] == "csharp" && has(reply, "text", "public void Damage(int amount)") && has(reply, "text", "Health -= amount"));
    CHECK(reply.value("links", json::array()).size() >= 2);
    bool health = false;
    for (const auto& k : reply.value("links", json::array()))
        health |= k["to"].value("member", "") == "Health" && k["to"]["type"]["full"] == "Fixture.Player" &&
                  reply["text"].get<std::string>().substr(k["start"], 6) == "Health";
    CHECK(health);

    spec["view"] = "il";
    CHECK(has(wait_for(spec), "text", ".method public"));
    spec["view"] = "csharp";
    spec["token"] = 0x02000002;
    CHECK(has(wait_for(spec), "text", "class Player"));

    // A single-file game keeps the assembly inside its exe.
    {
        const std::string dll = file_bytes(assembly);
        Bytes b;
        for (int i = 0; i < 16; i++) b.u8(0);
        const size_t slot = b.b.size();
        b.u64(0);
        const uint8_t mark[32] = { 0x8b, 0x12, 0x02, 0xb9, 0x6a, 0x61, 0x20, 0x38, 0x72, 0x7b, 0x93, 0x02, 0x14, 0xd7, 0xa0, 0x32,
                                   0x13, 0xf5, 0xb9, 0xe6, 0xef, 0xae, 0x33, 0x18, 0xee, 0x3b, 0x2d, 0xce, 0x24, 0xb3, 0x6a, 0xae };
        b.add(mark, sizeof mark);
        const uint64_t data = b.b.size();
        b.add(dll.data(), dll.size());
        const uint64_t header = b.b.size();
        std::memcpy(b.b.data() + slot, &header, 8);
        b.u32(6), b.u32(0), b.u32(1);
        b.u8(1), b.u8('x');
        for (int i = 0; i < 5; i++) b.u64(0);
        b.u64(data), b.u64(dll.size()), b.u64(0), b.u8(1);
        b.u8(15), b.add("CodeFixture.dll", 15);
        std::ofstream(dir / "single.exe", std::ios::binary).write((const char*)b.b.data(), b.b.size());

        json single = spec;
        single["file"] = "";
        single["bundle"] = util::narrow((dir / "single.exe").wstring());
        fs::rename(assembly, dir / "CodeFixture.away", ec);
        CHECK(has(wait_for(single), "text", "Health -= amount"));
        std::ofstream(dir / "single.exe", std::ios::binary).write((const char*)b.b.data(), header + 20);  // cut short
        single["title"] = "cut";
        code::stop();
        CHECK(has(wait_for(single), "note", "no file"));
        fs::rename(dir / "CodeFixture.away", assembly, ec);
    }

    // Outside the game's folder, and a token the file does not have.
    spec["file"] = "C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\mscorlib.dll";
    CHECK(has(wait_for(spec), "note", "not part of the game"));
    spec["file"] = util::narrow(assembly.wstring());
    spec["token"] = 0x06000999;
    CHECK(has(wait_for(spec), "note", "could not find"));

    // Killed in the middle of a request: said so, and the next one starts a fresh reader.
    code::stop();
    spec["token"] = 0x04000001;
    const unsigned long old = code::reader_pid();
    code::csharp(spec, "void Damage(int amount)");  // the same signature as wait_for
    for (int i = 0; i < 1000 && code::reader_pid() == old; i++) Sleep(1);
    if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, code::reader_pid())) {
        TerminateProcess(h, 9);
        CloseHandle(h);
    }
    reply = wait_for(spec);
    CHECK(reply["language"] == "signature" && has(reply, "note", "stopped"));
    CHECK(has(wait_for(spec), "text", "public int Health"));

    // A changed file is refused once, then written fresh.
    code::stop();
    fs::path exe;
    for (const auto& entry : fs::recursive_directory_iterator(dir / "seer_helper"))
        if (entry.path().filename() == "SeerCode.exe") exe = entry.path();
    CHECK(!exe.empty());
    std::ofstream(exe, std::ios::binary | std::ios::app) << "changed";
    spec["token"] = 0x06000001;
    CHECK(has(wait_for(spec), "note", "had been changed"));
    CHECK(has(wait_for(spec), "text", "Damage"));
    code::stop();
}

int main()
{
    paths::init(GetModuleHandleW(nullptr), "");
    const fs::path dir = paths::exe_path().parent_path();
    test_unreal();
    test_gdscript(dir);
    test_assembly();
    test_reader(dir);
    printf(failures ? "%d checks failed\n" : "code view tests passed\n", failures);
    return failures ? 1 : 0;
}
