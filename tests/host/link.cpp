// Test copies of Seer only: writes the dashboard link to seer-test-link.txt next to the
// game, so a test can drive a real game's dashboard. The normal DLL never writes its link.
#include <loathe/sdk.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

LOATHE_ON_READY("*")
{
    // seer.dashboard_race: starts and stops the dashboard from two threads at once.
    if (std::filesystem::exists(loathe::paths::file("race.flag"))) std::thread([] {
        std::atomic<bool> done{ false };
        std::thread starter([&] {
            while (!done) {
                loathe::dashboard::start();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        for (int i = 0; i < 20; i++) {
            loathe::dashboard::stop();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        done = true;
        starter.join();
        std::ofstream(loathe::paths::file("race.done")) << "ok";
    }).detach();
    std::thread([] {
        std::string last;
        for (;;) {
            std::string url = loathe::dashboard::url();
            if (url != last) std::ofstream(loathe::paths::file("seer-test-link.txt"), std::ios::trunc) << url;
            last = url;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }).detach();
}
