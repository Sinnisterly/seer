// A feature whose pointer chain has gone can still be turned off, edited and deleted.
#include <loathe/features.hpp>

#include <cstdio>
#include <format>

using namespace loathe;

static int value = 0;
static int* holder = &value;
static int failed = 0;

static void expect(const char* name, bool ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failed++;
}

int main()
{
    json def{ { "name", "God mode" }, { "kind", "toggle" }, { "value_type", "int32" },
              { "target", { { "type", "address" }, { "address", std::format("0x{:X}", reinterpret_cast<uintptr_t>(&holder)) },
                            { "offsets", json::array({ 0 }) } } } };
    auto add = [&] {
        holder = &value;
        std::string id = features::add(def)["id"];
        expect("turned on", features::set_enabled(id, true) && value == 1);
        holder = nullptr;
        return id;
    };
    expect("turns off", features::set_enabled(add(), false));
    try {
        auto id = add();
        expect("edits", features::update(id, { { "name", "Renamed" } })["name"] == "Renamed");
    } catch (const std::exception& e) {
        printf("%s\n", e.what());
        expect("edits", false);
    }
    expect("deletes", features::remove(add()));
    printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
