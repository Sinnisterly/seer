// The worker thread: everything that must not run under the loader lock.
#include "self/trace.hpp"
#include "core/internal.hpp"
#include "features/hotkey.hpp"
#include "loathe/dashboard.hpp"
#include "loathe/engine.hpp"
#include "loathe/features.hpp"
#include "loathe/guard.hpp"
#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/menu.hpp"
#include "loathe/script.hpp"
#include "loathe/settings.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "self/code.hpp"
#include "self/self.hpp"

#include <windows.h>

#include <atomic>
#include <filesystem>

namespace loathe::detail {

namespace {
std::atomic<bool> g_stop{ false }, g_unity_exit{ false };
std::atomic<bool> g_exiting{ false };
HANDLE g_worker = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;

LONG WINAPI on_crash(EXCEPTION_POINTERS* ep)
{
    // The game is going down. Close the dashboard port first so nothing is left listening.
    static std::atomic<bool> once{ false };
    if (!once.exchange(true)) {
        g_exiting = true;
        log::error("Runtime", "The game crashed ({}), thread {}, address {}. Closing the dashboard.", exception_name(ep->ExceptionRecord->ExceptionCode), GetCurrentThreadId(), ep->ExceptionRecord->ExceptionAddress);
        dashboard::stop();
        log::shutdown();
    }
    return g_prev_filter ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

void on_exit() { detach(true); }

void worker_tick(hotkey::Watch&, hotkey::Watch&, const hotkey::Key&, const hotkey::Key&, const std::filesystem::path&, bool&);

DWORD WINAPI worker(LPVOID)
{
    auto& m = mod();
    const GameInfo* g = current_game();
    settings::load();
    auto s = settings::get();
    log::set_level(log::level_from(s.log_level));
    log::init(paths::file("seer.log").wstring(), s.console);
    log::info("Runtime", "Seer {} ({}), loaded as {}", LOATHE_SDK_VERSION_STR, LOATHE_ARCH_NAME, export_file_name());
    if (player()) log::info("Runtime", "Exported menu ({}), made {}. {}", pack_section("game").value("display", "?"), m.pack.value("made", "?"), credit());
    log::info("Runtime", "Game: {} ({}), exe {}, build {}", g ? g->display : "unknown", g ? g->engine : "?", paths::exe_name(), game_build());
    log::info("Runtime", "Files go in {}", util::narrow(paths::data_dir().wstring()));

    guard_init();
    g_prev_filter = SetUnhandledExceptionFilter(on_crash);
    atexit(on_exit);

    try {
        // Watch DXGI creation before Unity starts drawing. Keep domain access on the window thread.
        self::overlay_early();
        self::set_runtime_state("starting");
        engines::start();
        if (shutting_down()) return 0;
        self::menu_start();
        targets::load();
        targets::resolve_all();
        features::load();
        features::start();
        script::on_notify([](const std::string& text) { menu::notify(text); });
        script::start();
        if (g) run_ready(g->id);
        if (s.dashboard && !player()) dashboard::start();
        self::set_runtime_state("running");
    } catch (const std::exception& e) {
        log::error("Runtime", "Start up failed: {}", e.what());
        self::set_runtime_state("failed", e.what());
        self::menu_start();
    } catch (...) {
        log::error("Runtime", "Start up failed. The game keeps running without the mod's extras.");
        self::set_runtime_state("failed", "start up failed, see seer.log");
        self::menu_start();
    }

    hotkey::Watch open_key, repair_key;
    auto k_open = hotkey::parse(s.key_dashboard);
    auto k_repair = hotkey::parse(s.key_repair);
    auto flag = paths::file("mod_repair.flag");
    bool env_repair = GetEnvironmentVariableW(L"LOATHE_REPAIR", nullptr, 0) > 0;
    auto* unreal = engines::get("unreal");
    unsigned retries = 0;
    auto next_check = GetTickCount64() + 10000;
    while (!g_stop) {
        try {
            if (unreal && retries < 2 && GetTickCount64() >= next_check) {
                if (unreal->ready()) retries = 2;
                else {
                    ++retries;
                    next_check = GetTickCount64() + 20000;
                    log::info("Runtime", "Checking Unreal after startup (attempt {} of 2)", retries);
                    targets::rescan("GObjects");
                    if (retries == 2 && !unreal->ready()) targets::dump("broken offsets");
                }
            }
            worker_tick(open_key, repair_key, k_open, k_repair, flag, env_repair);
        } catch (const std::exception& e) {
            log::warn("Runtime", "{}", e.what());
        } catch (...) {
            log::warn("Runtime", "a hotkey action failed");
        }
        Sleep(50);
    }
    if (g_unity_exit && !g_exiting) {
        log::info("Runtime", "Unity window destroyed, ending background work");
        detail::flush_feature_saves(false);  // Unity may end the process without running atexit
        dashboard::stop();
        log::info("Runtime", "Runtime worker exiting");
    }
    return 0;
}

void worker_tick(hotkey::Watch& open_key, hotkey::Watch& repair_key, const hotkey::Key& k_open, const hotkey::Key& k_repair,
                 const std::filesystem::path& flag, bool& env_repair)
{
    {
        self::history_tick();
        if (!player() && open_key.pressed(k_open)) dashboard::open();
        bool want_repair = repair_key.pressed(k_repair) || env_repair;
        std::error_code ec;
        if (std::filesystem::exists(flag, ec)) {
            std::filesystem::remove(flag, ec);
            want_repair = true;
        }
        if (want_repair) {
            env_repair = false;
            log::info("Runtime", "Repair requested: rescanning every target");
            targets::rescan("");
            targets::dump("requested");
        }
    }
}
}

// Signal from the Unity window thread. Never join workers inside its window procedure.
void unity_window_destroyed() { g_unity_exit = true; g_stop = true; }
bool shutting_down() { return g_exiting || g_unity_exit; }

void attach(void* self)
{
    auto* g = current_game();
    paths::init(self, g ? g->id : "");
    // Never start the mod twice in one process (two copies of the DLL, or a reload).
    wchar_t name[64];
    wsprintfW(name, L"Local\\loathe.boot.%lu", GetCurrentProcessId());
    HANDLE once = CreateMutexW(nullptr, FALSE, name);
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) return;
    g_worker = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
}

void detach(bool process_exit)
{
    static std::atomic<bool> once{ false };
    if (once.exchange(true)) return;
    g_exiting = process_exit;
    g_stop = true;
    detail::flush_feature_saves(process_exit);  // first: nothing below may keep it from running
    dashboard::stop();
    trace::shutdown(process_exit);
    if (!process_exit) {
        self::menu_stop();
        self::types_stop();
        script::shutdown();  // first: it turns features back off and uses the engines
        features::stop();
        code::stop();
        hooks::remove_all();
        engines::stop();
        if (auto* g = current_game()) run_shutdown(g->id);
        detail::flush_feature_saves(false);  // a shutdown callback may have changed something
    }
    log::shutdown();
}

}
