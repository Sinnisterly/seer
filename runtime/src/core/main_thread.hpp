#pragma once
// Runs work on the game's main thread: the thread that owns its main window.
// Unity (IL2CPP) only allows most of its API there. Works through a WH_GETMESSAGE
// hook on that thread, so the game's window procedure is never touched.
#include <atomic>
#include <functional>
#include <mutex>

namespace loathe::main_thread {

// True once the game has a main window we can reach.
bool available();

// True when called on the game's main thread.
bool here();

// Runs fn on the main thread and waits up to timeout_ms. Returns false when there
// is no main window yet or the thread did not answer in time. In that case fn
// did not run and never will. Exceptions from fn reach the caller.
bool run(const std::function<void()>& fn, int timeout_ms);

// A recursive mutex for locks that are held across run(). The game's thread must
// not simply block on one: its holder may be waiting for that very thread. There,
// lock() runs the queued jobs while it waits. Inside a job, if the holder is stopped
// until that job ends (it sent the job, or it waits for a Mutex the sender holds),
// lock() lets the job through instead. The holder still has references into the
// data, so the job must not free or move it.
class Mutex {
public:
    void lock();
    void unlock();

private:
    std::recursive_mutex m_mutex;
    std::atomic<unsigned long> m_owner{ 0 };
    int m_depth = 0;
};

}
