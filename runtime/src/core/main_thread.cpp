// See main_thread.hpp. Jobs wait in a queue. A posted WM_NULL wakes the main
// thread's message loop, and the hook runs the queue when the game reads that
// message. A job that timed out before it started is dropped, never run late.
#include "core/unity_close.hpp"
#include "core/main_thread.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"

#include <algorithm>
#include <windows.h>

#include <atomic>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <vector>

namespace loathe::main_thread {

namespace {

struct Job
{
    std::function<void()> fn;
    std::exception_ptr error;
    std::atomic<int> state{ 0 };  // 0 waiting, 1 running, 2 done, 3 dropped
    DWORD from = GetCurrentThreadId();
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Job() { if (done) CloseHandle(done); }
};

std::mutex g_mutex;
std::deque<std::shared_ptr<Job>>& g_jobs = *new std::deque<std::shared_ptr<Job>>;
HWND g_window = nullptr;
DWORD g_thread = 0;
HHOOK g_hook = nullptr;
HANDLE g_installer = nullptr;  // Windows drops a hook when the thread that set it ends
thread_local bool t_draining = false;
// Senders of the jobs this thread is running, outermost first.
thread_local std::vector<DWORD> t_senders;
// The same for bridge jobs, by request. A sender that gave up has ended its request.
thread_local std::vector<long long> t_calls;
std::atomic<DWORD> g_bridge_thread{ 0 };
std::function<void()> g_drain;  // guarded by g_mutex
std::atomic<long long> g_next_call{ 1 };
// Requests still waiting and their threads, guarded by g_waits_mutex.
std::vector<std::pair<long long, DWORD>>& g_calls = *new std::vector<std::pair<long long, DWORD>>;

// Which Mutex each blocked thread is waiting for, and who holds it.
std::mutex g_waits_mutex;
std::vector<std::pair<DWORD, const std::atomic<unsigned long>*>> g_waits;

// True when that thread cannot go on until the job this thread is running returns.
bool stopped_for_us(DWORD thread)
{
    std::lock_guard lock(g_waits_mutex);
    // A chain of waits, no longer than the number of waiting threads.
    for (size_t step = 0; thread && step <= g_waits.size(); step++) {
        if (std::find(t_senders.begin(), t_senders.end(), thread) != t_senders.end()) return true;
        for (auto& [id, from] : g_calls)
            if (from == thread && std::find(t_calls.begin(), t_calls.end(), id) != t_calls.end()) return true;
        auto it = std::find_if(g_waits.begin(), g_waits.end(), [&](auto& w) { return w.first == thread; });
        if (it == g_waits.end()) return false;
        thread = it->second->load();
    }
    return false;
}

BOOL CALLBACK pick_window(HWND h, LPARAM p)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    // The biggest visible window is the game, not a splash or console.
    auto* best = reinterpret_cast<std::pair<HWND, long long>*>(p);
    RECT r{};
    GetWindowRect(h, &r);
    long long area = (long long)(r.right - r.left) * (r.bottom - r.top);
    if (area > best->second) *best = { h, area };
    return TRUE;
}

void run_jobs()
{
    ULONGLONG start = GetTickCount64();
    for (int n = 0; n < 32; n++) {
        std::shared_ptr<Job> job;
        {
            std::lock_guard lock(g_mutex);
            if (g_jobs.empty()) break;
            job = g_jobs.front();
            g_jobs.pop_front();
        }
        int waiting = 0;
        if (!job->state.compare_exchange_strong(waiting, 1)) continue;  // the caller gave up on it
        t_senders.push_back(job->from);
        try {
            job->fn();
        } catch (...) {
            job->error = std::current_exception();
        }
        t_senders.pop_back();
        job->state = 2;
        SetEvent(job->done);
        if (GetTickCount64() - start > 12) break;  // keep the frame short, the rest waits for the next message
    }
    bool more;
    {
        std::lock_guard lock(g_mutex);
        more = !g_jobs.empty();
    }
    if (more && g_window) PostMessageW(g_window, WM_NULL, 0, 0);
}

void drain()
{
    if (t_draining) return;
    t_draining = true;
    run_jobs();
    t_draining = false;
}

LRESULT CALLBACK on_message(int code, WPARAM w, LPARAM l)
{
    if (code >= 0) {
        detail::unity_pumping();
        if (!detail::unity_closing() && !detail::shutting_down()) drain();
    }
    return CallNextHookEx(nullptr, code, w, l);
}

// Finds the window and hooks its thread. Called with g_mutex held.
bool ready_locked()
{
    const bool hooked = g_hook && g_installer && WaitForSingleObject(g_installer, 0) == WAIT_TIMEOUT;
    if (g_window && IsWindow(g_window) && hooked) return true;
    std::pair<HWND, long long> best{ nullptr, 0 };
    EnumWindows(pick_window, reinterpret_cast<LPARAM>(&best));
    if (!best.first) return false;
    DWORD tid = GetWindowThreadProcessId(best.first, nullptr);
    if (tid != g_thread || !hooked) {
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = SetWindowsHookExW(WH_GETMESSAGE, on_message, nullptr, tid);
        if (!g_hook) {
            log::warn("Runtime", "Could not reach the game's main thread (error {})", GetLastError());
            g_window = nullptr;
            return false;
        }
        if (g_installer) CloseHandle(g_installer);
        g_installer = OpenThread(SYNCHRONIZE, FALSE, GetCurrentThreadId());
        if (tid != g_thread) log::info("Runtime", "Main thread found (thread {})", tid);
    }
    g_window = best.first;
    g_thread = tid;
    return true;
}

}

bool available()
{
    std::lock_guard lock(g_mutex);
    return ready_locked();
}

bool here()
{
    std::lock_guard lock(g_mutex);
    return g_thread && GetCurrentThreadId() == g_thread;
}

bool run(const std::function<void()>& fn, int timeout_ms)
{
    if (detail::shutting_down() || detail::unity_closing()) return false;
    auto job = std::make_shared<Job>();
    HWND window = nullptr;
    {
        std::lock_guard lock(g_mutex);
        if (!ready_locked()) return false;
        if (GetCurrentThreadId() != g_thread) {
            job->fn = fn;
            g_jobs.push_back(job);
            window = g_window;
        }
    }
    // Already on the main thread. Run it unlocked, since fn may call here() or run().
    if (!window) {
        fn();
        return true;
    }
    PostMessageW(window, WM_NULL, 0, 0);
    if (WaitForSingleObject(job->done, (DWORD)timeout_ms) != WAIT_OBJECT_0) {
        int waiting = 0;
        if (job->state.compare_exchange_strong(waiting, 3)) return false;  // never started: dropped
        // Already running: it uses the caller's variables, so wait for it to finish.
        WaitForSingleObject(job->done, INFINITE);
    }
    if (job->error) std::rethrow_exception(job->error);
    return true;
}

void set_drain(std::function<void()> drain)
{
    std::lock_guard lock(g_mutex);
    g_drain = std::move(drain);
}

void bridge_event(int what, long long call) noexcept
{
    try {
        if (what == kGameThread) g_bridge_thread = GetCurrentThreadId();
        else if (what == kEnter) t_calls.push_back(call);
        else if (what == kLeave && !t_calls.empty()) t_calls.pop_back();
    } catch (...) {
    }
}

Call::Call() : id(g_next_call++)
{
    std::lock_guard lock(g_waits_mutex);
    g_calls.emplace_back(id, GetCurrentThreadId());
}

Call::~Call()
{
    std::lock_guard lock(g_waits_mutex);
    std::erase_if(g_calls, [&](auto& c) { return c.first == id; });
}

namespace {
void drain_bridge()
{
    std::function<void()> drain_it;
    {
        std::lock_guard lock(g_mutex);
        drain_it = g_drain;
    }
    if (!drain_it) return;
    try {
        drain_it();
    } catch (...) {
    }
}
}

void Mutex::lock()
{
    const DWORD self = GetCurrentThreadId();
    for (;;) {
        DWORD main;
        {
            std::lock_guard lock(g_mutex);
            main = g_thread;
        }
        const DWORD game = g_bridge_thread;
        // Every other thread just blocks. Until the main thread is known, any thread may be it.
        if ((main || game) && main != self && game != self) {
            if (m_mutex.try_lock()) break;
            {
                std::lock_guard lock(g_waits_mutex);
                g_waits.push_back({ self, &m_owner });
            }
            m_mutex.lock();
            std::lock_guard lock(g_waits_mutex);
            std::erase_if(g_waits, [&](auto& w) { return w.first == self; });
            break;
        }
        if (stopped_for_us(m_owner)) return;
        if (m_mutex.try_lock()) break;
        // Also from inside a job, where drain() would not run another one.
        if (!detail::unity_closing() && !detail::shutting_down()) {
            if (main == self) run_jobs();
            if (game == self) drain_bridge();
        }
        Sleep(1);
    }
    if (!m_depth++) m_owner = self;
}

void Mutex::unlock()
{
    if (m_owner != GetCurrentThreadId()) return;  // it was let through
    if (!--m_depth) m_owner = 0;
    m_mutex.unlock();
}

}
