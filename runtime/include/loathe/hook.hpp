#pragma once
// One hook interface over MinHook or SafetyHook (pick with LOATHE_HOOK_BACKEND).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace loathe::hooks {

struct Info
{
    std::string name;
    uintptr_t target = 0;
    bool enabled = false;
    std::string error;
};

const char* backend();  // "minhook" or "safetyhook"

// Makes a hook but leaves it off. original gets the trampoline to the real function.
bool create(std::string_view name, uintptr_t target, void* detour, void** original);
bool enable(std::string_view name, bool on = true);
bool remove(std::string_view name);
// Many at once, with the game's threads frozen one time: queue each, then apply.
bool queue(std::string_view name, bool on);
bool apply();
void remove_all();
std::vector<Info> list();

template <class Fn> bool create(std::string_view name, uintptr_t target, Fn* detour, Fn** original)
{
    return create(name, target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

}
