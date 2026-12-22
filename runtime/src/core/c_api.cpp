#include "loathe/c_api.h"
#include "loathe/dashboard.hpp"
#include "loathe/features.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/targets.hpp"

#include <algorithm>
#include <cstring>

namespace {
template <size_t N> void copy(char (&dst)[N], const std::string& s)
{
    size_t n = std::min(N - 1, s.size());
    memcpy(dst, s.data(), n);
    dst[n] = 0;
}
}

using namespace loathe;

LOATHE_C_API const char* Loathe_Version(void) { return LOATHE_SDK_VERSION_STR; }

LOATHE_C_API void Loathe_Log(int level, const char* tag, const char* text)
{
    log::write(static_cast<log::Level>(std::clamp(level, 0, 3)), tag ? tag : "Mod", text ? text : "");
}

LOATHE_C_API int Loathe_OpenDashboard(void) { return dashboard::open() ? 1 : 0; }
LOATHE_C_API int Loathe_IsDashboardRunning(void) { return dashboard::running() ? 1 : 0; }

LOATHE_C_API size_t Loathe_DashboardUrl(char* out, size_t cap)
{
    std::string u = dashboard::url();
    if (out && cap) {
        size_t n = std::min(cap - 1, u.size());
        memcpy(out, u.data(), n);
        out[n] = 0;
    }
    return u.size();
}

LOATHE_C_API uintptr_t Loathe_GetTarget(const char* name) { return name ? targets::address(name) : 0; }

LOATHE_C_API int Loathe_TargetStatus(const char* name)
{
    auto t = name ? targets::get(name) : std::nullopt;
    return t ? static_cast<int>(t->status) : -1;
}

LOATHE_C_API uint64_t Loathe_FeaturesRevision(void) { return features::revision(); }
LOATHE_C_API int Loathe_FeatureCount(void) { return (int)features::snapshot().size(); }

LOATHE_C_API int Loathe_GetFeature(int index, LoatheFeature* out)
{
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
}

LOATHE_C_API int Loathe_ToggleFeature(const char* id) { return id && features::toggle(id); }
LOATHE_C_API int Loathe_SetFeatureEnabled(const char* id, int on) { return id && features::set_enabled(id, on != 0); }
LOATHE_C_API int Loathe_SetFeatureValue(const char* id, double value) { return id && features::set_value(id, value); }
LOATHE_C_API int Loathe_SetFeatureHotkey(const char* id, const char* hotkey) { return id && features::set_hotkey(id, hotkey ? hotkey : ""); }
LOATHE_C_API int Loathe_TriggerFeature(const char* id) { return id && features::trigger(id); }

LOATHE_C_API uint64_t Loathe_MenuRevision(void) { return menu::revision(); }
LOATHE_C_API void Loathe_MenuClaim(const char* name) { menu::claim(name ? name : ""); }
LOATHE_C_API size_t Loathe_MenuJson(char* out, size_t cap)
{
    std::string s = menu::resolved().dump();
    if (out && cap) {
        size_t n = std::min(cap - 1, s.size());
        memcpy(out, s.data(), n);
        out[n] = 0;
    }
    return s.size();
}
LOATHE_C_API int Loathe_MenuAct(const char* action)
{
    if (!action) return 0;
    json a = json::parse(action, nullptr, false);
    if (a.is_discarded() || !a.is_object()) return 0;
    menu::act(a);
    return 1;
}
