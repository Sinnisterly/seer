#include "engines/factories.hpp"
#include "core/internal.hpp"
#include "self/self.hpp"
#include "loathe/game.hpp"
#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <windows.h>

#include <mutex>
#include <vector>

namespace loathe::engines {

namespace {
std::mutex g_mutex;
// Never destroyed at process exit: engines may touch a runtime that is already gone.
std::vector<std::unique_ptr<Engine>>& g_engines = *new std::vector<std::unique_ptr<Engine>>;

// Waits up to `seconds` for one of the modules to load. Returns its handle.
HMODULE wait_module(std::initializer_list<const wchar_t*> names, int seconds)
{
    for (int i = 0; i < seconds * 10; i++) {
        for (auto* n : names)
            if (HMODULE h = GetModuleHandleW(n)) return h;
        Sleep(100);
    }
    return nullptr;
}
}

void start()
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_engines.empty()) return;
    }
    const GameInfo* g = current_game();
    std::string kind = g ? util::lower(g->engine) : "native";
    if (kind == "detect" || kind.empty()) {
        // Universal build on a game it was not told about: work it out from the files.
        kind = self::detect_engine();
        auto& m = detail::mod();
        if (m.game >= 0 && m.game < (int)m.games.size()) m.games[m.game].engine = kind;
        log::info("Engines", "Detected engine: {}", kind);
    }

    // Waiting for the engine's DLL can take seconds, so do it without the lock.
    std::vector<std::unique_ptr<Engine>> found;
    if (kind == "unity" || kind == "unity-mono" || kind == "unity-il2cpp" || kind == "auto") {
        int wait = kind == "auto" ? 2 : 60;
        if (kind != "auto") log::info("Engines", "Waiting up to {} seconds for Unity to load its scripting runtime", wait);
        if (HMODULE il = wait_module({ L"GameAssembly.dll" }, kind == "unity-mono" ? 0 : 1)) {
            found.push_back(make_unity_il2cpp(il));
        } else if (HMODULE mono = wait_module({ L"mono-2.0-bdwgc.dll", L"mono-2.0-sgen.dll", L"mono.dll" }, wait)) {
            found.push_back(make_unity_mono(mono));
        } else if (HMODULE il2 = wait_module({ L"GameAssembly.dll" }, kind == "unity-il2cpp" ? wait : 0)) {
            found.push_back(make_unity_il2cpp(il2));
        } else if (kind != "auto") {
            log::warn("Engines", "This should be a Unity game, but neither Mono nor IL2CPP loaded");
        }
    }
    if (kind == "unreal" || kind == "ue3" || kind == "ue4" || kind == "ue5") found.push_back(make_unreal());
    bool godot = kind == "godot" || kind == "godot3" || kind == "godot4";
    // A Godot C# game gets its scene tree from GodotSharp, which beats reading memory
    // with offsets, so the memory based Godot engine is only for GDScript games.
    bool dotnet = kind == "dotnet" || (kind != "unity-mono" && kind != "unity-il2cpp" && kind != "unity" && has_dotnet());
    if (dotnet) found.push_back(make_dotnet(godot ? "Godot (C#)" : ".NET (C#)"));
    else if (godot) found.push_back(make_godot());
    found.push_back(make_native());

    std::lock_guard lock(g_mutex);
    if (!g_engines.empty()) return;
    for (auto& e : found) {
        log::info("Engines", "{} ready: {}", e->label(), e->ready() ? "yes" : "not yet");
        g_engines.push_back(std::move(e));
    }
}

Engine* get(const std::string& id)
{
    std::lock_guard lock(g_mutex);
    for (auto& e : g_engines)
        if (e->id() == id) return e.get();
    return nullptr;
}

Engine* primary()
{
    std::lock_guard lock(g_mutex);
    for (auto& e : g_engines)
        if (e->id() != "native") return e.get();
    return g_engines.empty() ? nullptr : g_engines.front().get();
}

std::vector<Engine*> all()
{
    std::lock_guard lock(g_mutex);
    std::vector<Engine*> out;
    for (auto& e : g_engines) out.push_back(e.get());
    return out;
}

void stop()
{
    std::lock_guard lock(g_mutex);
    g_engines.clear();
}

}
