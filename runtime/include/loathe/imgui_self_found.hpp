#pragma once
// Drop-in "Self-found" tab for Dear ImGui menus. Features people save in the web
// dashboard show up here live, and changes made here show up in the dashboard.
//
// This header does not include imgui.h. Include your own imgui.h first, so it
// uses the same ImGui as your menu. Then, inside your tab:
//
//   loathe::imgui::DrawSelfFoundTab();                 // plain ImGui widgets
//   loathe::imgui::DrawSelfFoundTab(MyMenuWidgets());  // your menu's own widgets
//
// The snapshot is cached and only rebuilt when features::revision() changes, so
// calling this every frame is cheap.
#include <functional>
#include <string>
#include <vector>

#include "features.hpp"

#ifndef IMGUI_VERSION
#error "Include imgui.h before loathe/imgui_self_found.hpp"
#endif

namespace loathe::imgui {

// Swap any of these for your menu's own widget functions to match its look.
struct Widgets
{
    // Returns true when the user flipped it.
    std::function<bool(const char* label, bool* on, const char* tip)> toggle;
    // Returns true when the value changed.
    std::function<bool(const char* label, double* v, double min, double max, double step)> slider;
    // Returns true when pressed.
    std::function<bool(const char* label, const char* tip)> button;
    // A row that cannot be used right now, with the reason.
    std::function<void(const char* label, const char* reason)> unavailable;
    // Group header.
    std::function<void(const char* text)> header;
    // Shows the hotkey and lets the user change it. Return true with the new key text.
    std::function<bool(const char* id, std::string* hotkey)> hotkey;
    // Shown when there are no features yet.
    std::function<void()> empty;
};

inline Widgets DefaultWidgets()
{
    Widgets w;
    w.toggle = [](const char* label, bool* on, const char* tip) {
        bool changed = ImGui::Checkbox(label, on);
        if (tip && *tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        return changed;
    };
    w.slider = [](const char* label, double* v, double min, double max, double) {
        float f = static_cast<float>(*v);
        bool changed = ImGui::SliderFloat(label, &f, static_cast<float>(min), static_cast<float>(max));
        if (changed) *v = f;
        return changed;
    };
    w.button = [](const char* label, const char* tip) {
        bool pressed = ImGui::Button(label);
        if (tip && *tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        return pressed;
    };
    w.unavailable = [](const char* label, const char* reason) {
        ImGui::BeginDisabled();
        bool off = false;
        ImGui::Checkbox(label, &off);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Unavailable: %s", reason);
    };
    w.header = [](const char* text) { ImGui::SeparatorText(text); };
    w.hotkey = [](const char*, std::string* hotkey) {
        if (!hotkey->empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("[%s]", hotkey->c_str());
        }
        return false;
    };
    w.empty = [] {
        ImGui::TextWrapped("Nothing here yet. Open the dashboard, find a value in the Explorer, "
                           "test it, then press \"Save as feature\". It shows up here right away.");
    };
    return w;
}

namespace detail {
struct Cache
{
    uint64_t rev = ~0ull;
    std::vector<features::View> items;
};
inline Cache& cache()
{
    static Cache c;
    return c;
}
}

inline void DrawSelfFoundTab(const Widgets& w = DefaultWidgets())
{
    auto& c = detail::cache();
    uint64_t rev = features::revision();
    if (rev != c.rev) {
        c.items = features::snapshot();
        c.rev = rev;
    }
    if (c.items.empty()) {
        if (w.empty) w.empty();
        return;
    }
    std::string group = "\x01";
    for (auto& f : c.items) {
        if (f.group != group) {
            group = f.group;
            if (w.header) w.header(group.empty() ? "Self-found" : group.c_str());
        }
        ImGui::PushID(f.id.c_str());
        if (!f.available) {
            w.unavailable(f.name.c_str(), f.reason.c_str());
        } else if (f.is_action) {
            if (w.button(f.name.c_str(), f.description.c_str())) features::trigger(f.id);
        } else {
            bool on = f.enabled;
            if (w.toggle(f.name.c_str(), &on, f.description.c_str())) features::set_enabled(f.id, on);
            if (f.has_value) {
                double v = f.value;
                if (w.slider("##value", &v, f.min, f.max, f.step)) features::set_value(f.id, v);
            }
        }
        std::string key = f.hotkey;
        if (w.hotkey && w.hotkey(f.id.c_str(), &key)) features::set_hotkey(f.id, key);
        ImGui::PopID();
    }
}

}
