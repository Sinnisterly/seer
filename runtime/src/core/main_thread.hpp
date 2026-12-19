#pragma once
// Runs work on the game's main thread: the thread that owns its main window.
// Unity (IL2CPP) only allows most of its API there. Works through a WH_GETMESSAGE
// hook on that thread, so the game's window procedure is never touched.
#include <functional>

namespace loathe::main_thread {

// True once the game has a main window we can reach.
bool available();

// True when called on the game's main thread.
bool here();

// Runs fn on the main thread and waits up to timeout_ms. Returns false when there
// is no main window yet or the thread did not answer in time. In that case fn
// did not run and never will. Exceptions from fn reach the caller.
bool run(const std::function<void()>& fn, int timeout_ms);

}
