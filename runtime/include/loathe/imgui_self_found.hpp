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
// The snapshot is cached and only copied when menu::revision() changes, so calling
// this every frame is cheap. It is safe in a render hook: it never waits for the
// game, and changes are queued with menu::act().
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "features.hpp"
#include "menu.hpp"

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
    // Values just set. The copy is a moment old, and a slider must not jump back to it.
    std::map<std::string, std::pair<double, double>> held;  // id: value, ImGui time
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
    uint64_t rev = menu::revision();
    if (rev != c.rev) {
        c.items = features::latest();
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
            if (w.button(f.name.c_str(), f.description.c_str())) menu::act({ { "op", "trigger" }, { "id", f.id } });
        } else {
            bool on = f.enabled;
            if (w.toggle(f.name.c_str(), &on, f.description.c_str())) menu::act({ { "op", "enabled" }, { "id", f.id }, { "on", on } });
            if (f.has_value) {
                double v = f.value;
                if (auto held = c.held.find(f.id); held != c.held.end()) {
                    if (held->second.first == f.value || ImGui::GetTime() - held->second.second > 5) c.held.erase(held);
                    else v = held->second.first;
                }
                if (w.slider("##value", &v, f.min, f.max, f.step)) {
                    c.held[f.id] = { v, ImGui::GetTime() };
                    menu::act({ { "op", "value" }, { "id", f.id }, { "value", v } });
                }
            }
        }
        std::string key = f.hotkey;
        if (w.hotkey && w.hotkey(f.id.c_str(), &key)) menu::act({ { "op", "hotkey" }, { "id", f.id }, { "hotkey", key } });
        ImGui::PopID();
    }
}

}
