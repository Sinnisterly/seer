#include "loathe/c_api.h"
#include "loathe/dashboard.hpp"
#include "loathe/features.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <cstring>

namespace {
template <size_t N> void copy(char (&dst)[N], const std::string& s)
{
    const std::string c = loathe::util::cut(s, N - 1);
    memcpy(dst, c.c_str(), c.size() + 1);
}
}

// An exception that leaves a C function takes the game down, so each one answers instead.

using namespace loathe;

LOATHE_C_API const char* Loathe_Version(void) { return LOATHE_SDK_VERSION_STR; }

LOATHE_C_API void Loathe_Log(int level, const char* tag, const char* text)
try {
    log::write(static_cast<log::Level>(std::clamp(level, 0, 3)), tag ? tag : "Mod", text ? text : "");
} catch (...) { }

LOATHE_C_API int Loathe_OpenDashboard(void) try { return dashboard::open() ? 1 : 0; } catch (...) { return 0; }
LOATHE_C_API int Loathe_IsDashboardRunning(void) try { return dashboard::running() ? 1 : 0; } catch (...) { return 0; }

LOATHE_C_API size_t Loathe_DashboardUrl(char* out, size_t cap)
try {
    std::string u = dashboard::url();
    if (out && cap) {
        size_t n = std::min(cap - 1, u.size());
        memcpy(out, u.data(), n);
        out[n] = 0;
    }
    return u.size();
} catch (...) { return 0; }

LOATHE_C_API uintptr_t Loathe_GetTarget(const char* name) try { return name ? targets::address(name) : 0; } catch (...) { return 0; }

LOATHE_C_API int Loathe_TargetStatus(const char* name)
try {
    auto t = name ? targets::get(name) : std::nullopt;
    return t ? static_cast<int>(t->status) : -1;
} catch (...) { return -1; }

LOATHE_C_API uint64_t Loathe_FeaturesRevision(void) try { return features::revision(); } catch (...) { return 0; }
LOATHE_C_API int Loathe_FeatureCount(void) try { return (int)features::snapshot().size(); } catch (...) { return 0; }

LOATHE_C_API int Loathe_GetFeature(int index, LoatheFeature* out)
try {
    auto list = features::snapshot();
    if (!out || index < 0 || index >= (int)list.size()) return 0;
    auto& v = list[index];
    memset(out, 0, sizeof *out);
    copy(out->id, v.id);
    copy(out->name, v.name);
    copy(out->kind, v.kind);
    copy(out->hotkey, v.hotkey);
    copy(out->reason, v.reason);
    out->enabled = v.enabled;
    out->available = v.available;
    out->has_value = v.has_value;
    out->is_action = v.is_action;
    out->value = v.value;
    out->min = v.min;
    out->max = v.max;
    out->step = v.step;
    return 1;
} catch (...) { return 0; }

LOATHE_C_API int Loathe_ToggleFeature(const char* id) try { return id && features::toggle(id); } catch (...) { return 0; }
LOATHE_C_API int Loathe_SetFeatureEnabled(const char* id, int on) try { return id && features::set_enabled(id, on != 0); } catch (...) { return 0; }
LOATHE_C_API int Loathe_SetFeatureValue(const char* id, double value) try { return id && features::set_value(id, value); } catch (...) { return 0; }
LOATHE_C_API int Loathe_SetFeatureHotkey(const char* id, const char* hotkey) try { return id && features::set_hotkey(id, hotkey ? hotkey : ""); } catch (...) { return 0; }
LOATHE_C_API int Loathe_TriggerFeature(const char* id) try { return id && features::trigger(id); } catch (...) { return 0; }

LOATHE_C_API uint64_t Loathe_MenuRevision(void) try { return menu::revision(); } catch (...) { return 0; }
LOATHE_C_API void Loathe_MenuClaim(const char* name) try { menu::claim(name ? name : ""); } catch (...) { }
LOATHE_C_API size_t Loathe_MenuJson(char* out, size_t cap)
try {
    std::string s = menu::resolved().dump(-1, ' ', false, json::error_handler_t::replace);
    if (out && cap) {
        size_t n = std::min(cap - 1, s.size());
        memcpy(out, s.data(), n);
        out[n] = 0;
    }
    return s.size();
} catch (...) { return 0; }
LOATHE_C_API int Loathe_MenuAct(const char* action)
try {
    if (!action) return 0;
    json a = json::parse(action, nullptr, false);
    if (a.is_discarded() || !a.is_object()) return 0;
    menu::act(a);
    return 1;
} catch (...) { return 0; }
