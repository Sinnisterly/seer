// The world layer with a stand-in engine: projection, sampling, spots and lists.
#include <loathe/engine.hpp>
#include <loathe/world.hpp>

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <limits>

using namespace loathe;

namespace {

int failed = 0;
void check(bool ok, const char* what)
{
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    failed++;
}
bool near_to(double a, double b) { return std::fabs(a - b) < 1e-6; }

struct Fake : Engine
{
    std::string map = "Forest";
    double moved[3]{};
    int listed = 0, connected = 2;
    int world_others() override { return connected; }
    std::string id() const override { return "fake"; }
    std::string label() const override { return "Fake"; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    bool world_camera(world::Camera& c) override { c = { true, { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, 90 }; return true; }
    json world_things(const json&) override
    {
        return { { "things", { { { "key", 7 }, { "group", 0 }, { "pos", { 1, 2, 3 } }, { "name", "Troll" }, { "health", 5 } },
                               { { "key", 8 }, { "pos", "broken" } } } }, { "cost", { { "read", 1.5 }, { "refresh", 3 } } } };
    }
    json world_player() override { return { { "pos", { 4, 5, 6 } }, { "map", map } }; }
    bool world_move(const double pos[3], std::string&) override
    {
        for (int i = 0; i < 3; i++) moved[i] = pos[i];
        return true;
    }
    json rows(const json&) override
    {
        listed++;
        return { { "rows", { { { "name", "Sword" }, { "value", 1 } }, { { "name", "Shield" }, { "value", { { "object", 9 } } } },
                             { { "name", "Bad" }, { "value", json::array() } } } } };
    }
};

void projection()
{
    world::Camera c{ true, { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, 90 };
    double x = 0, y = 0;
    const double ahead[3]{ 0, 0, 10 }, right[3]{ 10, 0, 10 }, top[3]{ 0, 10, 10 }, behind[3]{ 0, 0, -10 }, here[3]{ 0, 0, 0 };
    check(world::project(c, 800, 400, ahead, x, y) && near_to(x, 400) && near_to(y, 200), "straight ahead is the middle");
    check(world::project(c, 800, 400, right, x, y) && near_to(x, 600) && near_to(y, 200), "right of view goes right, with the aspect");
    check(world::project(c, 800, 400, top, x, y) && near_to(y, 0), "the top edge");
    check(!world::project(c, 800, 400, behind, x, y), "behind the camera");
    check(!world::project(c, 800, 400, here, x, y), "at the camera");
    check(!world::project(c, 0, 400, ahead, x, y), "no screen");
    // Another handedness is only another basis: right is -X here.
    world::Camera mirrored = c;
    mirrored.right[0] = -1;
    check(world::project(mirrored, 800, 400, right, x, y) && near_to(x, 200), "handedness comes from the basis");
    world::Camera flat = c;
    flat.ortho = true;
    flat.ortho_height = 20;
    check(world::project(flat, 400, 400, right, x, y) && near_to(x, 400) && near_to(y, 200), "orthographic ignores depth");
    check(!world::project(flat, 400, 400, behind, x, y), "orthographic behind");
    check(!world::project(world::Camera{}, 800, 400, ahead, x, y), "no camera");
}

void lists()
{
    const json typed{ { "source", { { "kind", "typed" }, { "rows", { { { "name", "Apple" }, { "value", "apple" } }, { { "value", 3 } },
        { { "name", "No value" } }, { { "name", "Odd" }, { "value", { { "object", "x" } } } } } } } } };
    json r = world::list_rows(typed);
    check(r["total"] == 2 && r["rows"][1]["name"] == "3", "typed rows keep only usable values");
    json search = typed;
    search["search"] = "APP";
    check(world::list_rows(search)["total"] == 1, "search ignores case");
    json page = typed;
    page["skip"] = 1;
    page["limit"] = 100000;
    check(world::list_rows(page)["rows"].size() == 1 && world::list_rows(page)["rows"][0]["index"] == 1, "skip and limit keep the index");
    check(world::list_rows({ { "source", { { "kind", "files" } } } })["total"] == 0, "unknown kind");
    check(world::list_rows(json::array())["total"] == 0, "not even an object");
}
}

int main()
{
    projection();
    lists();

    std::string why;
    check(world::spot_here(why).is_null() && !why.empty(), "no engine, a reason");

    check(world::others() == -1, "no engine, cannot tell");
    auto owned = std::make_unique<Fake>();
    Fake& fake = *owned;
    engines::add(std::move(owned));

    check(world::others() == 2, "other players");
    fake.connected = 5;
    check(world::others() == 2, "other players are asked at most once a second");
    const json spot = world::spot_here(why);
    check(spot["map"] == "Forest" && spot["pos"][2] == 6, "spot here");
    check(world::go(spot, why) && fake.moved[1] == 5, "go to a spot");
    check(!world::go({ { "pos", { 1, 2, 3 } }, { "map", "Cave" } }, why) && why.find("Cave") != std::string::npos, "another map is refused");
    check(!world::go({ { "pos", { 1, std::numeric_limits<double>::quiet_NaN(), 3 } }, { "map", "Forest" } }, why), "NaN is refused");
    check(!world::go({ { "pos", { 1e30, 2, 3 } }, { "map", "Forest" } }, why), "out of range is refused");
    check(!world::go("spot", why), "not a spot");
    const double target[3]{ 1, 2, 3 };
    check(!world::aim(target, 1, why) && !why.empty(), "an engine that cannot aim says so");

    const json source{ { "source", { { "kind", "objects" }, { "engine", "fake" }, { "ref", { { "class", "Item" } } } } } };
    check(world::list_rows(source)["total"] == 2 && world::list_rows(source)["total"] == 2 && fake.listed == 1, "engine rows are cached and checked");
    json again = source;
    again["refresh"] = true;
    world::list_rows(again);
    check(fake.listed == 2, "refresh asks again");

    check(world::latest()->id == 0, "nothing sampled until wanted");
    world::want({ { { "ref", { { "class", "Troll" } } } } });
    std::shared_ptr<const world::Frame> frame;
    for (int i = 0; i < 200 && (frame = world::latest())->things.empty(); i++) Sleep(10);
    check(frame->camera.ok && frame->has_player && frame->things.size() == 1 && frame->things[0].key == 7 && frame->things[0].health == 5, "a sampled frame");
    const json shown = world::preview(json::array({ json::object() }));
    check(shown["things"][0]["name"] == "Troll" && shown["cost"]["read"] == 1.5 && shown["cost"]["refresh"] == 3, "preview with its cost");
    world::want(json::array());
    check(world::latest()->things.empty(), "stopping clears the frame");
    world::stop();
    engines::stop();

    std::printf(failed ? "%d world checks failed\n" : "world ok\n", failed);
    return failed ? 1 : 0;
}
