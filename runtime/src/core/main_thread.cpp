// See main_thread.hpp. Jobs wait in a queue. A posted WM_NULL wakes the main
// thread's message loop, and the hook runs the queue when the game reads that
// message. A job that timed out before it started is dropped, never run late.
#include "core/unity_close.hpp"
#include "core/main_thread.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"

#include <windows.h>

#include <atomic>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>

namespace loathe::main_thread {

namespace {

struct Job
{
    std::function<void()> fn;
    std::exception_ptr error;
    std::atomic<int> state{ 0 };  // 0 waiting, 1 running, 2 done, 3 dropped
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Job() { if (done) CloseHandle(done); }
};

std::mutex g_mutex;
std::deque<std::shared_ptr<Job>>& g_jobs = *new std::deque<std::shared_ptr<Job>>;
HWND g_window = nullptr;
DWORD g_thread = 0;
HHOOK g_hook = nullptr;
thread_local bool t_draining = false;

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

void drain()
{
    if (t_draining) return;
    t_draining = true;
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
        try {
            job->fn();
        } catch (...) {
            job->error = std::current_exception();
        }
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
    if (g_window && IsWindow(g_window) && g_hook) return true;
    std::pair<HWND, long long> best{ nullptr, 0 };
    EnumWindows(pick_window, reinterpret_cast<LPARAM>(&best));
    if (!best.first) return false;
    DWORD tid = GetWindowThreadProcessId(best.first, nullptr);
    if (tid != g_thread || !g_hook) {
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = SetWindowsHookExW(WH_GETMESSAGE, on_message, nullptr, tid);
        if (!g_hook) {
            log::warn("Runtime", "Could not reach the game's main thread (error {})", GetLastError());
            g_window = nullptr;
            return false;
        }
        log::info("Runtime", "Main thread found (thread {})", tid);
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

}
