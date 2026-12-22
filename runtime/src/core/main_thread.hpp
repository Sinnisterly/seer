#pragma once
// Runs work on the game's main thread: the thread that owns its main window.
// Unity (IL2CPP) only allows most of its API there. Works through a WH_GETMESSAGE
// hook on that thread, so the game's window procedure is never touched.
#include <atomic>
#include <cstdint>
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

// Unity Mono and .NET games: the C# bridge runs jobs from its own frame callback,
// on what it calls the game thread. drain runs that queue now, on the calling thread.
void set_drain(std::function<void()> drain);

// The bridge calls this from managed code. what is kGameThread (the calling thread
// runs the frame callback), or kEnter and kLeave around the job sent by request call.
enum { kGameThread, kEnter, kLeave };
void bridge_event(int what, long long call) noexcept;

// One request to the bridge by the calling thread, for as long as it waits for it.
struct Call {
    Call();
    ~Call();
    const long long id;
};

// A recursive mutex for locks that are held across run(). The game's thread must
// not simply block on one: its holder may be waiting for that very thread. There,
// lock() runs the queued jobs while it waits, a bridge's too. Inside a job, if the holder is stopped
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
