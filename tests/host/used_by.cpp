// The native engine's "used by" against functions with known callers.
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

#include "engines/factories.hpp"

static volatile int g_value;
__declspec(noinline) void target() { g_value = g_value + 1; }
__declspec(noinline) void caller() { target(); g_value = g_value + 2; }

static void expect(bool ok, const char* what, const loathe::json& got)
{
    if (ok) return;
    printf("%s: %s\n", what, got.dump().c_str());
    exit(1);
}

// How a row for this function says it uses the address, "" when there is none.
static std::string how(const loathe::json& reply, void* function)
{
    for (auto& r : reply["rows"])
        if (std::stoull(r["id"].get<std::string>(), nullptr, 16) == reinterpret_cast<uintptr_t>(function)) return r["how"];
    return "";
}

int main()
{
    caller();
    auto engine = loathe::engines::make_native();
    auto ask = [&](const void* at, const char* dir) {
        return engine->used_by({ { "id", std::format("0x{:X}", reinterpret_cast<uintptr_t>(at)) }, { "dir", dir } });
    };
    auto to = ask(reinterpret_cast<void*>(&target), "");
    expect(to["code"] == true && how(to, reinterpret_cast<void*>(&caller)) == "calls", "callers", to);
    auto from = ask(reinterpret_cast<void*>(&caller), "from");
    expect(how(from, reinterpret_cast<void*>(&target)) == "calls", "calls from", from);
    auto data = ask(const_cast<int*>(&g_value), "");
    expect(how(data, reinterpret_cast<void*>(&target)) == "uses" && how(data, reinterpret_cast<void*>(&caller)) == "uses", "data", data);
    auto heap = engine->used_by({ { "id", "0x10" } });
    expect(heap["code"] == false, "outside every module", heap);
    puts("used by: ok");
}
