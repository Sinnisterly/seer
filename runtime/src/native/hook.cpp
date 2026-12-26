#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <map>
#include <mutex>

#if LOATHE_HOOKS_SAFETYHOOK
#include <safetyhook.hpp>
#else
#include <MinHook.h>
#endif

namespace loathe::hooks {

namespace {
struct Entry
{
    Info info;
    void* detour = nullptr;
    void** original = nullptr;
#if LOATHE_HOOKS_SAFETYHOOK
    SafetyHookInline hook;
#endif
};
std::mutex g_mutex;
std::map<std::string, Entry, std::less<>> g_hooks;
#if LOATHE_HOOKS_MINHOOK
bool g_mh = false;
bool mh_ready()
{
    if (!g_mh) {
        MH_STATUS s = MH_Initialize();
        g_mh = s == MH_OK || s == MH_ERROR_ALREADY_INITIALIZED;
    }
    return g_mh;
}
#endif
}

const char* backend()
{
#if LOATHE_HOOKS_SAFETYHOOK
    return "safetyhook";
#else
    return "minhook";
#endif
}

bool create(std::string_view name, uintptr_t target, void* detour, void** original)
{
    std::lock_guard lock(g_mutex);
    if (g_hooks.count(name)) {
        log::warn("Hooks", "Hook {} already exists", name);
        return false;
    }
    Entry e;
    e.info.name = name;
    e.info.target = target;
    e.detour = detour;
    e.original = original;
    if (!target) {
        e.info.error = "no target address";
        g_hooks.emplace(std::string(name), std::move(e));
        return false;
    }
#if LOATHE_HOOKS_SAFETYHOOK
    // SafetyHook enables on create, so make it disabled right away to match MinHook.
    auto made = safetyhook::InlineHook::create(reinterpret_cast<void*>(target), detour, safetyhook::InlineHook::StartDisabled);
    if (!made) {
        e.info.error = "safetyhook could not hook this address";
    } else {
        e.hook = std::move(*made);
        if (original) *original = e.hook.original<void*>();
    }
#else
    if (!mh_ready()) {
        e.info.error = "MinHook did not start";
    } else {
        MH_STATUS s = MH_CreateHook(reinterpret_cast<void*>(target), detour, original);
        if (s != MH_OK) e.info.error = MH_StatusToString(s);
    }
#endif
    bool ok = e.info.error.empty();
    if (!ok) log::warn("Hooks", "Could not hook {} at {}: {}", name, util::hex(target), e.info.error);
    g_hooks.emplace(std::string(name), std::move(e));
    return ok;
}

bool enable(std::string_view name, bool on)
{
    std::lock_guard lock(g_mutex);
    auto it = g_hooks.find(name);
    if (it == g_hooks.end() || !it->second.info.error.empty()) return false;
    auto& e = it->second;
    if (e.info.enabled == on) return true;
#if LOATHE_HOOKS_SAFETYHOOK
    auto r = on ? e.hook.enable() : e.hook.disable();
    bool ok = r.has_value();
#else
    bool ok = (on ? MH_EnableHook(reinterpret_cast<void*>(e.info.target)) : MH_DisableHook(reinterpret_cast<void*>(e.info.target))) == MH_OK;
#endif
    if (ok) e.info.enabled = on;
    log::info("Hooks", "{} {}", name, ok ? (on ? "on" : "off") : "could not be switched");
    return ok;
}

bool queue(std::string_view name, bool on)
{
#if LOATHE_HOOKS_SAFETYHOOK
    return enable(name, on);
#else
    std::lock_guard lock(g_mutex);
    auto it = g_hooks.find(name);
    if (it == g_hooks.end() || !it->second.info.error.empty()) return false;
    void* target = reinterpret_cast<void*>(it->second.info.target);
    if ((on ? MH_QueueEnableHook(target) : MH_QueueDisableHook(target)) != MH_OK) return false;
    it->second.info.enabled = on;
    return true;
#endif
}

bool apply()
{
#if LOATHE_HOOKS_SAFETYHOOK
    return true;
#else
    std::lock_guard lock(g_mutex);
    if (!g_mh || MH_ApplyQueued() == MH_OK) return true;
    // One that cannot be written stops the batch, so switch each by itself and forget what fails.
    for (auto& [n, e] : g_hooks) {
        if (!e.info.error.empty()) continue;
        void* target = reinterpret_cast<void*>(e.info.target);
        const MH_STATUS s = e.info.enabled ? MH_EnableHook(target) : MH_DisableHook(target);
        if (s == MH_OK || s == MH_ERROR_ENABLED || s == MH_ERROR_DISABLED) continue;
        e.info.enabled = false;
        MH_QueueDisableHook(target);
    }
    return false;
#endif
}

bool remove(std::string_view name)
{
    std::lock_guard lock(g_mutex);
    auto it = g_hooks.find(name);
    if (it == g_hooks.end()) return false;
#if LOATHE_HOOKS_MINHOOK
    if (it->second.info.error.empty()) MH_RemoveHook(reinterpret_cast<void*>(it->second.info.target));
#endif
    g_hooks.erase(it);
    return true;
}

void remove_all()
{
    std::lock_guard lock(g_mutex);
#if LOATHE_HOOKS_MINHOOK
    if (g_mh) {
        MH_DisableHook(MH_ALL_HOOKS);
        for (auto& [n, e] : g_hooks)
            if (e.info.error.empty()) MH_RemoveHook(reinterpret_cast<void*>(e.info.target));
    }
#endif
    g_hooks.clear();
}

std::vector<Info> list()
{
    std::lock_guard lock(g_mutex);
    std::vector<Info> out;
    for (auto& [n, e] : g_hooks) out.push_back(e.info);
    return out;
}

}
