// While Seer's menu is open the game must not hold the mouse: games lock the cursor to the middle
// each frame, and can read it past the window messages the overlay swallows.
#pragma once

#include "loathe/hook.hpp"

#include <windows.h>

#include <atomic>
#include <mutex>

namespace loathe::overlay::cursor {

using SetPosFn = BOOL(WINAPI*)(int, int);
using ClipFn = BOOL(WINAPI*)(const RECT*);
using InputFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using BufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);

inline std::atomic<bool> held{ false };
inline std::mutex mutex;  // the game's wish, and held changing
inline RECT wish{};
inline bool clipped = false;
inline SetPosFn o_set_pos = nullptr;
inline ClipFn o_clip = nullptr;
inline InputFn o_input = nullptr;
inline BufferFn o_buffer = nullptr;

// The game sees a mouse that did not move or press. Releases still arrive, so nothing sticks.
inline void still(RAWINPUT& in)
{
    if (in.header.dwType != RIM_TYPEMOUSE) return;
    auto& m = in.data.mouse;
    m.lLastX = m.lLastY = 0;
    m.usFlags = MOUSE_MOVE_RELATIVE;
    m.usButtonFlags &= RI_MOUSE_BUTTON_1_UP | RI_MOUSE_BUTTON_2_UP | RI_MOUSE_BUTTON_3_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
}

inline BOOL WINAPI set_pos(int x, int y) { return held ? TRUE : o_set_pos(x, y); }

inline BOOL WINAPI clip(const RECT* r)
{
    std::lock_guard lock(mutex);
    if (!held) return o_clip(r);
    clipped = r != nullptr;
    if (r) wish = *r;
    return TRUE;
}

inline UINT WINAPI input(HRAWINPUT from, UINT command, LPVOID data, PUINT size, UINT header)
{
    const UINT n = o_input(from, command, data, size, header);
    if (held && command == RID_INPUT && data && n != UINT(-1) && n) still(*static_cast<RAWINPUT*>(data));
    return n;
}

inline UINT WINAPI buffer(PRAWINPUT data, PUINT size, UINT header)
{
    const UINT n = o_buffer(data, size, header);
    if (held && data && n != UINT(-1)) {
        using QWORD = unsigned __int64;  // NEXTRAWINPUTBLOCK needs it
        for (UINT i = 0; i < n; i++, data = NEXTRAWINPUTBLOCK(data)) still(*data);
    }
    return n;
}

template <class Fn> void hook(const char* name, const char* function, Fn detour, Fn* orig)
{
    auto target = reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"user32.dll"), function));
    if (target && hooks::create(name, target, detour, orig)) hooks::enable(name);
}

inline constexpr const char* kHooks[] = { "overlay.setcursorpos", "overlay.clipcursor", "overlay.rawinput", "overlay.rawbuffer" };

inline void hold(bool on)
{
    if (on == held) return;
    if (on) {
        static const bool once = [] {
            hook(kHooks[0], "SetCursorPos", &set_pos, &o_set_pos);
            hook(kHooks[1], "ClipCursor", &clip, &o_clip);
            hook(kHooks[2], "GetRawInputData", &input, &o_input);
#ifdef _WIN64  // shortcut: a 32-bit game on 64-bit Windows lays the buffer out differently
            hook(kHooks[3], "GetRawInputBuffer", &buffer, &o_buffer);
#endif
            return true;
        }();
        std::lock_guard lock(mutex);
        clipped = GetClipCursor(&wish);
        held = true;
        o_clip ? o_clip(nullptr) : ClipCursor(nullptr);
    } else {
        std::lock_guard lock(mutex);
        held = false;
        // Only for a game still in front: a restored clip must not trap the mouse in a background window.
        DWORD front = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &front);
        if (o_clip && front == GetCurrentProcessId()) o_clip(clipped ? &wish : nullptr);
    }
}

}
