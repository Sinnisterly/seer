// Call tracing on real hooks: what the thunk must not change, what gets counted and what is refused.
#include "self/trace.hpp"

#include <loathe/paths.hpp>
#include <loathe/util.hpp>

#include <windows.h>
#include <xmmintrin.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace loathe;

namespace {
int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); g_failed++; } } while (0)

volatile int g_sink = 0;

__declspec(noinline) double mixed(int a, float b, double c, int d, int e, float f)
{
    g_sink = a + d + e;
    return a * 100000.0 + b * 10000.0 + c * 1000.0 + d * 100.0 + e * 10.0 + f;
}
__declspec(noinline) float __vectorcall vec(float a, float b, float c, float d, float e, float f)
{
    g_sink = static_cast<int>(a);
    return a + 10 * b + 100 * c + 1000 * d + 10000 * e + 100000 * f;
}
__declspec(noinline) int __fastcall fast(int a, int b, int c) { g_sink = a + b + c; return a * 100 + b * 10 + c; }
struct Thing
{
    int base = 7000;
    __declspec(noinline) int add(int a, int b) { g_sink = a + b; return base + a * 10 + b; }
};
__declspec(noinline) void thrower(int n)
{
    g_sink = n;
    if (n) throw std::runtime_error("from inside");
    g_sink = n + 1;
}
int (*volatile g_recurse)(int);
__declspec(noinline) int recurse(int n) { g_sink = n; return n ? n + g_recurse(n - 1) : 0; }
__declspec(noinline) int busy(int n) { g_sink = n; g_sink = g_sink * 3; return n + 1; }
__declspec(noinline) int other(int n) { g_sink = n; g_sink = g_sink * 5; return n + 2; }

struct Fake : Engine
{
    std::map<std::string, json> known;
    std::string id() const override { return "fake"; }
    std::string label() const override { return "Fake"; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    json trace_targets(const json& a) override
    {
        json out = json::array();
        for (const auto& f : a.at("functions")) out.push_back(known.at(f.at("member").get<std::string>()));
        return out;
    }
    std::string method_at(uintptr_t) override { return "Test.main"; }
    json search(const json&) override
    {
        return { { "results", { { { "id", "c" }, { "member", "busy" }, { "kind", "method" } },
                                { { "id", "c" }, { "member", "speed" }, { "kind", "field" } } } } };
    }

    void add(const std::string& name, const void* code, json extra = json::object())
    {
        json t = { { "key", name }, { "title", "Test." + name }, { "member", name },
                   { "address", util::hex(reinterpret_cast<uintptr_t>(code)) } };
        t.update(extra);
        known[name] = t;
    }
    void watch(std::initializer_list<const char*> names)
    {
        json functions = json::array();
        for (auto* n : names) functions.push_back({ { "member", n } });
        trace::start(*this, { { "mode", "watch" }, { "functions", functions } });
    }
};

json row(const std::string& member)
{
    const json status = trace::status();
    for (const auto& r : status["rows"])
        if (r.value("member", "") == member) return r;
    return json::object();
}

template <class T> const void* address(T f) { const void* p; std::memcpy(&p, &f, sizeof p); return p; }
}

// The 32-bit compiler crashes while optimizing this one function. The traced ones above stay optimized.
#pragma optimize("", off)
int main()
{
    // A marker left by a game that closed while tracing.
    std::ofstream(paths::file("trace_running.json")) << R"(["Player.Update"])";
    CHECK(trace::crashed() == json({ "Player.Update" }));
    CHECK(!std::filesystem::exists(paths::file("trace_running.json")));

    Fake fake;
    const json stack = { { "stack", true } };
    fake.add("mixed", address(&mixed), { { "params", { "int", "float", "double", "int", "int", "float" } }, { "stack", true } });
    fake.add("vec", address(&vec));
    fake.add("fast", address(&fast));
    fake.add("add", address(&Thing::add));
    fake.add("thrower", address(&thrower), stack);
    fake.add("recurse", address(&recurse), stack);
    fake.add("busy", address(&busy), { { "params", { "int" } }, { "stack", true } });
    fake.add("other", address(&other), stack);

    // Registers and results are what they were.
    double (*volatile m)(int, float, double, int, int, float) = &mixed;
    float(__vectorcall * volatile v)(float, float, float, float, float, float) = &vec;
    int(__fastcall * volatile fc)(int, int, int) = &fast;
    int (Thing::*volatile method)(int, int) = &Thing::add;
    Thing thing;
    const double plain = m(1, 2.5f, 3.5, 4, 5, 6.5f);
    fake.watch({ "mixed", "vec", "fast", "add" });
    CHECK(std::filesystem::exists(paths::file("trace_running.json")));
    CHECK(m(1, 2.5f, 3.5, 4, 5, 6.5f) == plain);
    CHECK(v(1, 2, 3, 4, 5, 6) == 654321.0f);
    CHECK(fc(1, 2, 3) == 123);
    CHECK((thing.*method)(2, 3) == 7023);
    CHECK(row("mixed")["count"] == 1);
    CHECK(row("mixed")["args"] == json({ "1", "2.5", "3.5", "4", "5", "6.5" }));
    CHECK(row("mixed")["caller"] == "Test.main");
    CHECK(row("vec")["count"] == 1);
    CHECK(trace::status()["running"] == true);
#ifdef _M_X64
    // Windows can walk the stack back out of a thunk: a debugger, a crash report or a game's own collector may.
    {
        auto at = reinterpret_cast<const uint8_t*>(address(&mixed));
        while (*at == 0xE9) at += 5 + *reinterpret_cast<const int32_t*>(at + 1);
        CHECK(at[0] == 0xFF && at[1] == 0x25);
        const auto thunk = *reinterpret_cast<const DWORD64*>(at + 6 + *reinterpret_cast<const int32_t*>(at + 2));
        DWORD64 stack[64]{}, base = 0, frame = 0;
        stack[25] = 0x1234;  // 8 pushes and 136 bytes below the return address
        CONTEXT c{};
        c.Rip = thunk + 60, c.Rsp = reinterpret_cast<DWORD64>(stack);
        auto* entry = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
        CHECK(entry != nullptr);
        void* data = nullptr;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, entry, &c, &data, &frame, nullptr);
        CHECK(c.Rip == 0x1234 && c.Rsp == reinterpret_cast<DWORD64>(stack + 26));
    }
#endif
    trace::stop();
    CHECK(!std::filesystem::exists(paths::file("trace_running.json")));
    CHECK(trace::status()["running"] == false);
    CHECK(row("mixed")["count"] == 1);  // kept until the next start
    CHECK(m(1, 2.5f, 3.5, 4, 5, 6.5f) == plain);
    CHECK(row("mixed")["count"] == 1);

    // The volatile registers and the carry flag, which no C++ call can show.
    {
        auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        std::vector<uint8_t> driver, target;
        auto put = [](std::vector<uint8_t>& to, std::initializer_list<uint8_t> b) { to.insert(to.end(), b); };
#ifdef _WIN64
        put(driver, { 0x48, 0xB8, 0x11, 0x11, 0, 0, 0, 0, 0, 0,  0x41, 0xBA, 0x22, 0x22, 0, 0,  0x41, 0xBB, 0x33, 0x33, 0, 0,
                      0xB9, 0x44, 0x04, 0, 0,  0xBA, 0x55, 0x05, 0, 0,  0x41, 0xB8, 0x66, 0x06, 0, 0,  0x41, 0xB9, 0x77, 0x07, 0, 0,  0xF9 });
        put(target, { 0x48, 0x83, 0xD0, 0x00, 0x4C, 0x01, 0xD0, 0x4C, 0x01, 0xD8, 0x48, 0x01, 0xC8, 0x48, 0x01, 0xD0,
                      0x4C, 0x01, 0xC0, 0x4C, 0x01, 0xC8 });
        const uint64_t want = 1 + 0x1111 + 0x2222 + 0x3333 + 0x444 + 0x555 + 0x666 + 0x777;
#else
        put(driver, { 0xB8, 0x11, 0x11, 0, 0,  0xB9, 0x22, 0x22, 0, 0,  0xBA, 0x33, 0x33, 0, 0,  0xF9 });
        put(target, { 0x83, 0xD0, 0x00, 0x03, 0xC1, 0x03, 0xC2, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 });
        const uint64_t want = 1 + 0x1111 + 0x2222 + 0x3333;
#endif
        target.push_back(0xC3);
        const int32_t rel = int32_t(128 - (driver.size() + 5));
        driver.push_back(0xE9);
        driver.insert(driver.end(), reinterpret_cast<const uint8_t*>(&rel), reinterpret_cast<const uint8_t*>(&rel) + 4);
        std::memcpy(page, driver.data(), driver.size());
        std::memcpy(page + 128, target.data(), target.size());
        auto call = reinterpret_cast<uintptr_t (*)()>(page);
        CHECK(call() == want);
        fake.add("registers", page + 128);
        fake.watch({ "registers" });
        CHECK(call() == want);
        CHECK(row("registers")["count"] == 1);
        trace::stop();

        // Refused, each with a reason.
        std::memset(page + 512, 0xCC, 64);
        page[512] = 0xC3;
        static int data[16];
        fake.add("tiny", page + 512);
        fake.add("data", data);
        fake.add("windows", reinterpret_cast<const void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTickCount64")));
        fake.add("abstract", nullptr, { { "why", "It is abstract, so it has no code." } });
        fake.add("shared1", address(&busy));
        fake.add("shared2", address(&busy));
        fake.watch({ "tiny", "data", "windows", "abstract", "shared1", "shared2", "other" });
        const json status = trace::status();
        CHECK(status["rows"].size() == 1);
        CHECK(status["refused"].size() == 6);
        for (const auto& r : status["refused"]) CHECK(!r.value("why", "").empty());
        trace::stop();
        bool threw = false;
        try { fake.watch({ "tiny" }); } catch (const std::exception&) { threw = true; }
        CHECK(threw);
    }

    // Exceptions and recursion.
    void (*volatile t)(int) = &thrower;
    g_recurse = &recurse;
    fake.watch({ "thrower", "recurse" });
    bool caught = false;
    try { t(1); } catch (const std::runtime_error& e) { caught = std::string(e.what()) == "from inside"; }
    CHECK(caught);
    CHECK(g_recurse(100) == 5050);
    CHECK(row("thrower")["count"] == 1);
    CHECK(row("recurse")["count"] == 101);
    trace::stop();

    // "Find by doing": only what did not run the first time is marked.
    int (*volatile b)(int) = &busy;
    int (*volatile o)(int) = &other;
    fake.watch({ "busy", "other" });
    b(1);
    CHECK(row("busy")["only_second"] == false);
    trace::phase(2);
    b(2);
    o(3);
    CHECK(row("busy")["only_second"] == false);
    CHECK(row("other")["only_second"] == true);
    CHECK(row("busy")["count"] == 2);
    trace::stop();

    // A word finds the functions, never the fields.
    trace::start(fake, { { "mode", "find" }, { "search", "bu" } });
    b(1);
    CHECK(trace::status()["rows"].size() == 1 && row("busy")["count"] == 1);
    trace::stop();

    // Too often: first only counted, then taken out.
    fake.watch({ "busy" });
    for (int i = 0; i < 6000; i++) b(7);
    b(99);
    CHECK(row("busy")["count"] == 6001);
    CHECK(row("busy")["args"] == json({ "7" }));
    CHECK(row("busy").value("note", "").find("only counts") != std::string::npos);
    trace::stop();
    fake.watch({ "busy" });
    for (int i = 0; i < 400000; i++) b(i);
    Sleep(600);
    const auto count = row("busy")["count"].get<uint64_t>();
    CHECK(count > 200000 && count <= 400000);
    b(1);
    CHECK(row("busy")["count"] == count);
    CHECK(row("busy").value("note", "").find("200,000") != std::string::npos);
    CHECK(*reinterpret_cast<const uint8_t*>(address(&busy)) != 0xE9 || IsDebuggerPresent());
    trace::stop();

    // A swapped pointer, as for Unreal.
    static int (*volatile slot)(int) = &other;
    fake.add("pointer", const_cast<int (**)(int)>(&slot), { { "pointer", true } });
    fake.watch({ "pointer" });
    CHECK(address(slot) != address(&other));
    CHECK(slot(1) == 3);
    CHECK(row("pointer")["count"] == 1);
    trace::stop();
    CHECK(address(slot) == address(&other));

    // Eight threads calling while the hooks go in and out.
    std::atomic<bool> done{ false };
    std::atomic<int> wrong{ 0 };
    std::vector<std::thread> threads;
    for (int k = 0; k < 8; k++)
        threads.emplace_back([&, k] {
            for (int i = 0; !done; i++) {
                if (m(k, 2.5f, 3.5, 4, 5, 6.5f) != k * 100000.0 + 2.5f * 10000.0 + 3.5 * 1000 + 456.5) wrong++;
                if (b(i) != i + 1 || v(1, 2, 3, 4, 5, 6) != 654321.0f) wrong++;
                if (i % 64 == 0 && g_recurse(8) != 36) wrong++;
            }
        });
    for (int i = 0; i < 50; i++) {
        fake.watch({ "mixed", "busy", "vec", "recurse" });
        Sleep(3);
        trace::status();
        trace::stop();
    }
    done = true;
    for (auto& th : threads) th.join();
    CHECK(wrong == 0);

    trace::shutdown(false);
    std::printf(g_failed ? "%d checks failed\n" : "trace ok\n", g_failed);
    return g_failed ? 1 : 0;
}
