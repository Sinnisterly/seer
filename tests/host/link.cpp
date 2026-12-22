// Test copies of Seer only: writes the dashboard link to seer-test-link.txt next to the
// game, so a test can drive a real game's dashboard. The normal DLL never writes its link.
#include <loathe/sdk.hpp>

#include <chrono>
#include <fstream>
#include <thread>

LOATHE_ON_READY("*")
{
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
