// A Unity or Godot menu that stops drawing after a good start has to be given up on. A fake
// engine plays the managed side, through the same code the menu loop uses.
#include "self/self.hpp"
#include "loathe/engine.hpp"
#include "loathe/menu.hpp"
#include "../../runtime/overlay/cursor_hold.hpp"

#include <cstdio>
#include <string>

using loathe::json;

namespace {
struct Fake : loathe::Engine
{
    std::string fails;  // what menu.poll says went wrong
    int updates = 0, polls = 0;
    std::string id() const override { return "unity"; }
    std::string label() const override { return "Unity (Mono)"; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    std::string cursor;  // the cursor calls, in order
    json menu(const json& a) override
    {
        if (a.value("op", "") == "cursor") {
            cursor += a.value("free", false) ? "free " : "give ";
            return json::object();
        }
        if (a.value("op", "") == "update") {
            ++updates;
            return { { "installed", true }, { "error", nullptr } };
        }
        ++polls;
        return { { "actions", json::array() }, { "error", fails.empty() ? json() : json(fails) } };
    }
};
int failures = 0;
#define CHECK(x) (static_cast<bool>(x) ? void() : void((std::printf("line %d: %s\n", __LINE__, #x), ++failures)))
}

int main()
{
    Fake fake;
    std::string last_sent;
    auto reason = [] { return loathe::menu::status().value("reason", std::string()); };

    loathe::self::feed_managed(fake, "unity", true, true, last_sent);
    CHECK(fake.updates == 1);
    CHECK(fake.polls == 1);  // the status text is showing, so errors are looked for with the menu closed
    CHECK(reason().empty());

    // Nothing changed, so no update goes out: the error can only arrive with the poll.
    fake.fails = "Unity could not draw the menu: boom";
    loathe::self::feed_managed(fake, "unity", true, true, last_sent);
    CHECK(fake.updates == 1);
    CHECK(reason() == "unity UI failed: Unity could not draw the menu: boom");

    // The game's cursor is freed on every pass while a menu is open, and given back once.
    Fake game;
    bool held = false;
    loathe::self::game_cursor(game, false, held);
    CHECK(game.cursor.empty());
    loathe::self::game_cursor(game, true, held);
    loathe::self::game_cursor(game, true, held);
    loathe::self::game_cursor(game, false, held);
    loathe::self::game_cursor(game, false, held);
    CHECK(game.cursor == "free free give ");

    // With the menu open the game can neither move nor confine the cursor, and a raw mouse looks still.
    namespace cursor = loathe::overlay::cursor;
    POINT before{}, after{};
    RECT clip{}, now{};
    const RECT small{ 0, 0, 50, 50 };
    cursor::hold(true);
    GetClipCursor(&clip);
    ClipCursor(&small);
    GetClipCursor(&now);
    CHECK(EqualRect(&clip, &now));
    CHECK(cursor::clipped && EqualRect(&cursor::wish, &small));  // the game's newest wish is kept
    GetCursorPos(&before);
    SetCursorPos(before.x > 100 ? before.x - 40 : before.x + 40, before.y);
    GetCursorPos(&after);
    CHECK(before.x == after.x && before.y == after.y);
    RAWINPUT raw{};
    raw.header.dwType = RIM_TYPEMOUSE;
    raw.data.mouse.lLastX = 9;
    raw.data.mouse.usButtonFlags = RI_MOUSE_BUTTON_1_DOWN | RI_MOUSE_BUTTON_2_UP;
    cursor::still(raw);
    CHECK(raw.data.mouse.lLastX == 0 && raw.data.mouse.usButtonFlags == RI_MOUSE_BUTTON_2_UP);
    cursor::wish = clip;  // never confine the mouse of whoever runs the test
    cursor::hold(false);

    std::printf("%d failures\n", failures);
    return failures != 0;
}
