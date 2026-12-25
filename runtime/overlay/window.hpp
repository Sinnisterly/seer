// The menu in a window of its own over the game, for games Seer cannot draw inside (window.cpp).
#pragma once
#include <windows.h>

namespace loathe::overlay {
// The game's main window, or null.
HWND game_window();
// Starts or stops the window. Call both from the same thread.
void window(bool on);
// Why a window over the game cannot show, or null.
const char* window_blocked();
}
