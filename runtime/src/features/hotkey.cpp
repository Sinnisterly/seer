#include "features/hotkey.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>

#include <format>

namespace loathe::hotkey {

namespace {
struct Named { const char* name; int vk; };
constexpr Named kNames[] = {
    { "Space", VK_SPACE }, { "Enter", VK_RETURN }, { "Tab", VK_TAB }, { "Esc", VK_ESCAPE }, { "Backspace", VK_BACK },
    { "Insert", VK_INSERT }, { "Delete", VK_DELETE }, { "Home", VK_HOME }, { "End", VK_END }, { "PageUp", VK_PRIOR },
    { "PageDown", VK_NEXT }, { "Up", VK_UP }, { "Down", VK_DOWN }, { "Left", VK_LEFT }, { "Right", VK_RIGHT },
    { "Mouse4", VK_XBUTTON1 }, { "Mouse5", VK_XBUTTON2 }, { "MouseMiddle", VK_MBUTTON }, { "MouseRight", VK_RBUTTON },
    { "Num0", VK_NUMPAD0 }, { "Num1", VK_NUMPAD1 }, { "Num2", VK_NUMPAD2 }, { "Num3", VK_NUMPAD3 }, { "Num4", VK_NUMPAD4 },
    { "Num5", VK_NUMPAD5 }, { "Num6", VK_NUMPAD6 }, { "Num7", VK_NUMPAD7 }, { "Num8", VK_NUMPAD8 }, { "Num9", VK_NUMPAD9 },
};

bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
}

Key parse(const std::string& text)
{
    Key k;
    for (auto& raw : util::split(text, '+')) {
        std::string p = util::trim(raw);
        std::string l = util::lower(p);
        if (l.empty()) continue;
        if (l == "ctrl" || l == "control") { k.ctrl = true; continue; }
        if (l == "shift") { k.shift = true; continue; }
        if (l == "alt") { k.alt = true; continue; }
        if (l.size() >= 2 && l[0] == 'f' && isdigit((unsigned char)l[1])) {
            int n = atoi(l.c_str() + 1);
            if (n >= 1 && n <= 24) { k.vk = VK_F1 + n - 1; continue; }
        }
        if (p.size() == 1 && isalnum((unsigned char)p[0])) { k.vk = toupper((unsigned char)p[0]); continue; }
        bool found = false;
        for (auto& n : kNames)
            if (util::iequals(n.name, p)) { k.vk = n.vk; found = true; break; }
        if (!found) return {};
    }
    return k;
}

std::string format(const Key& k)
{
    if (!k.valid()) return {};
    std::string s;
    if (k.ctrl) s += "Ctrl+";
    if (k.shift) s += "Shift+";
    if (k.alt) s += "Alt+";
    if (k.vk >= VK_F1 && k.vk <= VK_F24) return s + std::format("F{}", k.vk - VK_F1 + 1);
    if (isalnum(k.vk) && k.vk < 128) return s + (char)k.vk;
    for (auto& n : kNames)
        if (n.vk == k.vk) return s + n.name;
    return s + std::format("VK{}", k.vk);
}

bool game_focused()
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

bool Watch::pressed(const Key& k)
{
    bool now = k.valid() && down(k.vk) && down(VK_CONTROL) == k.ctrl && down(VK_SHIFT) == k.shift && down(VK_MENU) == k.alt;
    return step(now) && game_focused();
}

namespace {
std::atomic<uint64_t> g_typing_until{ 0 };
}

void set_typing(bool on) { g_typing_until = on ? GetTickCount64() + 1000 : 0; }
bool typing() { return GetTickCount64() < g_typing_until; }

bool Watch::step(bool now)
{
    bool edge = now && !m_down;
    m_down = now;  // also while typing, so a key held when typing ends does not fire
    return edge && !typing();
}

}
