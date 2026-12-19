#pragma once
// "Ctrl+Shift+F5" style hotkeys, polled with GetAsyncKeyState.
#include <string>

namespace loathe::hotkey {

struct Key
{
    int vk = 0;
    bool ctrl = false, shift = false, alt = false;
    bool valid() const { return vk != 0; }
};

Key parse(const std::string& text);  // invalid Key on bad input
std::string format(const Key& k);
bool game_focused();                  // only react while the game window has focus

// Edge detector: true once per press.
class Watch
{
public:
    bool pressed(const Key& k);

private:
    bool m_down = false;
};

}
