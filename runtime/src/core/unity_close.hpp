#pragma once
#include <atomic>
#include <chrono>

namespace loathe::detail {
// WM_CLOSE may be canceled. Pause while Unity decides, then resume only
// after its main window is pumping messages again.
inline std::atomic<long long> unity_close_until{0};
inline long long unity_clock_ms()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline void unity_close_requested() { unity_close_until = unity_clock_ms() + 3000; }
inline bool unity_closing() { return unity_close_until.load() != 0; }
inline void unity_pumping()
{
    auto until = unity_close_until.load();
    if (until && unity_clock_ms() >= until) unity_close_until.compare_exchange_strong(until, 0);
}
}
