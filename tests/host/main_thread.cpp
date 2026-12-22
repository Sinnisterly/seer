// main_thread::Mutex with a bridge's game thread and job queue, both faked. It acts
// like managed/LoatheBridge Pump: a sender waits 5 s, then drops a job that has not
// started and abandons one that has.
#include "core/main_thread.hpp"
#include "loathe/log.hpp"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace loathe::detail { bool shutting_down() { return false; } }
namespace loathe::log { void write(Level, std::string_view, std::string_view) {} }

using namespace loathe;
using namespace std::chrono_literals;

namespace {

struct Job {
    std::function<void()> fn;
    long long call = 0;
    std::atomic<bool> done{ false };
};
std::mutex g_queue_mutex;
std::deque<std::shared_ptr<Job>> g_queue;

void run_queue()
{
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::lock_guard lock(g_queue_mutex);
            if (g_queue.empty()) return;
            job = g_queue.front();
            g_queue.pop_front();
        }
        main_thread::bridge_event(main_thread::kEnter, job->call);
        job->fn();
        main_thread::bridge_event(main_thread::kLeave, job->call);
        job->done = true;
    }
}

std::shared_ptr<Job> post(long long call, std::function<void()> fn)
{
    auto job = std::make_shared<Job>();
    job->call = call;
    job->fn = std::move(fn);
    std::lock_guard lock(g_queue_mutex);
    g_queue.push_back(job);
    return job;
}

bool wait(const std::shared_ptr<Job>& job)
{
    const ULONGLONG end = GetTickCount64() + 5000;
    while (!job->done && GetTickCount64() < end) std::this_thread::sleep_for(1ms);
    if (job->done) return true;
    std::lock_guard lock(g_queue_mutex);
    std::erase(g_queue, job);
    return false;
}

int failures = 0;
void check(bool ok, const char* what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}
void until(const std::atomic<bool>& flag) { while (!flag) std::this_thread::sleep_for(1ms); }

}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    main_thread::set_drain(run_queue);
    main_thread::bridge_event(main_thread::kGameThread, 0);  // this thread is the game

    // Features lock held by a thread that waits for a frame; the game thread wants it.
    {
        main_thread::Mutex features;
        std::atomic<bool> queued{ false };
        bool ran = false;
        std::thread feature([&] {
            std::lock_guard lock(features);
            main_thread::Call call;
            auto job = post(call.id, [] {});
            queued = true;
            ran = wait(job);
        });
        until(queued);
        const ULONGLONG start = GetTickCount64();
        { std::lock_guard lock(features); }
        const ULONGLONG took = GetTickCount64() - start;
        feature.join();
        check(ran && took < 1000, "the game thread runs the queued job while it waits");
    }

    // A job calls back for a lock its sender holds.
    {
        main_thread::Mutex features;
        std::atomic<bool> queued{ false };
        bool ran = false;
        std::thread feature([&] {
            std::lock_guard lock(features);
            main_thread::Call call;
            auto job = post(call.id, [&] { std::lock_guard again(features); });
            queued = true;
            ran = wait(job);
        });
        until(queued);
        const ULONGLONG start = GetTickCount64();
        run_queue();
        const ULONGLONG took = GetTickCount64() - start;
        feature.join();
        check(ran && took < 1000, "a job is let through a lock its sender holds");
    }

    // A running job waits for a lock whose holder needs the next job: that one runs
    // inside it, as main_thread::run's jobs do. Each runs once, in order.
    {
        main_thread::Mutex calls, other;
        std::vector<int> order;
        std::atomic<bool> held{ false }, first_running{ false }, first_queued{ false };
        std::thread sender([&] {
            main_thread::Call call;
            auto job = post(call.id, [&] {
                order.push_back(1);
                first_running = true;
                std::lock_guard lock(calls);
                order.push_back(3);
            });
            first_queued = true;
            wait(job);
        });
        std::thread holder([&] {
            std::lock_guard lock(calls);
            held = true;
            until(first_running);
            main_thread::Call call;
            wait(post(call.id, [&] { order.push_back(2); }));
        });
        until(held);
        until(first_queued);
        const ULONGLONG start = GetTickCount64();
        run_queue();
        const ULONGLONG took = GetTickCount64() - start;
        sender.join();
        holder.join();
        check(order == std::vector<int>{ 1, 2, 3 } && took < 1000, "a nested job runs once, in order");
    }

    // The sender gave up on a running job and took the lock again: the job must now
    // wait for it like anyone else.
    {
        main_thread::Mutex features;
        std::atomic<bool> running{ false }, gave_up{ false }, released{ false };
        bool waited = false;
        std::thread feature([&] {
            std::lock_guard lock(features);
            {
                main_thread::Call call;
                post(call.id, [&] {
                    running = true;
                    until(gave_up);
                    std::lock_guard again(features);
                    waited = released;
                });
                until(running);
            }  // the request ends here, as after the bridge's timeout
            gave_up = true;
            std::this_thread::sleep_for(200ms);
            released = true;
        });
        for (;;) {
            std::lock_guard lock(g_queue_mutex);
            if (!g_queue.empty()) break;
        }
        run_queue();
        feature.join();
        check(waited, "a job whose sender gave up is not let through");
    }

    // A job nobody ran in time is dropped, never run late.
    {
        bool late = false;
        std::thread sender([&] {
            main_thread::Call call;
            wait(post(call.id, [&] { late = true; }));
        });
        sender.join();
        run_queue();
        check(!late, "a job that timed out before it started never runs");
    }

    return failures ? 1 : 0;
}
