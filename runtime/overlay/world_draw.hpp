// ESP, radar and the aim circle, drawn behind the menu from the newest world sample.
#pragma once
#include "loathe/world.hpp"
#include "imgui.h"
#include "loathe/script.hpp"
#include "skin.hpp"

#include <cmath>
#include <cstdio>

namespace loathe::overlay {

struct WorldPaint
{
    ImDrawList* dl = nullptr;
    ImFont* font = nullptr;
    float size = 13, s = 1, rounding = 0;
    ImU32 back = 0, line = 0, text = 0, accent = 0;
    std::function<void(const std::string&)> probe;  // tests
};

// The same color, more see-through.
inline ImU32 alpha(ImU32 c, float part)
{
    return (c & ~IM_COL32_A_MASK) | ((ImU32)(((c >> IM_COL32_A_SHIFT) & 255) * part) << IM_COL32_A_SHIFT);
}

inline void world_text(const WorldPaint& p, ImVec2 center, const std::string& t)
{
    const ImVec2 v = p.font->CalcTextSizeA(p.size, FLT_MAX, 0, t.c_str());
    const ImVec2 at(std::round(center.x - v.x / 2), std::round(center.y));
    p.dl->AddText(p.font, p.size, ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), t.c_str());
    p.dl->AddText(p.font, p.size, at, p.text, t.c_str());
}

// The group of a resolved esp or radar item that samples this thing, or null.
inline const json* group_of(const json& item, int index)
{
    auto groups = item.find("groups");
    if (groups == item.end()) return nullptr;
    for (auto& g : *groups)
        if (g.value("index", -1) == index) return &g;
    return nullptr;
}

inline double meters_to(const world::Frame& f, const double pos[3])
{
    const double* from = f.has_player ? f.player : f.camera.pos;
    double d = 0;
    for (int i = 0; i < 3; i++) d += (pos[i] - from[i]) * (pos[i] - from[i]);
    return std::sqrt(d) / std::max(1e-9, f.units_per_meter);
}

inline void draw_esp(const WorldPaint& p, const json& item, const world::Frame& f, ImVec2 screen)
{
    const json show = item.value("show", json::object());
    const double range = item.value("range", 100.0);
    for (auto& t : f.things) {
        const json* g = group_of(item, t.group);
        if (!g) continue;
        const double far_ = meters_to(f, t.pos);
        if (far_ > range) continue;
        double top[3], bottom[3], tx, ty, bx, by;
        for (int i = 0; i < 3; i++) top[i] = t.pos[i] + f.up[i] * t.height / 2, bottom[i] = t.pos[i] - f.up[i] * t.height / 2;
        if (!world::project(f.camera, screen.x, screen.y, top, tx, ty) || !world::project(f.camera, screen.x, screen.y, bottom, bx, by)) continue;
        // Points far off screen only make huge numbers for the draw list.
        if (bx < -screen.x || bx > screen.x * 2 || by < -screen.y || ty > screen.y * 2) continue;
        const ImU32 color = ImGui::ColorConvertFloat4ToU32(hex(g->value("color", "#ff5a5a")));
        const float h = std::max(6.f * p.s, (float)std::fabs(by - ty)), w = std::max(6.f * p.s, h * .5f), cx = (float)(tx + bx) / 2, cy = (float)(ty + by) / 2;
        // Whole pixels, so the 1 px lines stay crisp.
        const ImVec2 a(std::round(cx - w / 2), std::round(cy - h / 2)), b(std::round(cx + w / 2), std::round(cy + h / 2));
        if (show.value("box", true)) {
            // Filled strips: exact pixels, the dark line one outside and one inside the color.
            auto frame = [&](float out, ImU32 ink) {
                const ImVec2 min(a.x - out, a.y - out), max(b.x + out, b.y + out);
                p.dl->AddRectFilled(min, ImVec2(max.x, min.y + 1), ink);
                p.dl->AddRectFilled(ImVec2(min.x, max.y - 1), max, ink);
                p.dl->AddRectFilled(ImVec2(min.x, min.y + 1), ImVec2(min.x + 1, max.y - 1), ink);
                p.dl->AddRectFilled(ImVec2(max.x - 1, min.y + 1), ImVec2(max.x, max.y - 1), ink);
            };
            frame(1, IM_COL32(0, 0, 0, 200));
            frame(-1, IM_COL32(0, 0, 0, 200));
            frame(0, color);
        } else {
            p.dl->AddCircleFilled(ImVec2(cx, cy), 3 * p.s, color);
        }
        if (show.value("line", false)) p.dl->AddLine(ImVec2(screen.x / 2, screen.y), ImVec2(cx, b.y), alpha(color, .5f), 1);
        if (show.value("health", true) && t.health >= 0 && t.health_max > 0) {
            const float part = std::clamp(t.health / t.health_max, 0.f, 1.f), bar = std::round(3 * p.s), left = a.x - 4 - bar;
            p.dl->AddRectFilled(ImVec2(left - 1, a.y - 1), ImVec2(left + bar + 1, b.y + 1), IM_COL32(0, 0, 0, 200));
            p.dl->AddRectFilled(ImVec2(left, std::round(b.y - (b.y - a.y) * part)), ImVec2(left + bar, b.y), IM_COL32((int)(235 * (1 - part)) + 20, (int)(200 * part) + 40, 60, 255));
        }
        if (show.value("name", true)) {
            const std::string label = !t.name.empty() ? t.name : g->value("label", "");
            if (!label.empty()) world_text(p, ImVec2(cx, a.y - p.size - 2), label);
        }
        if (show.value("distance", true)) {
            char out[32];
            std::snprintf(out, sizeof out, "%.0f m", far_);
            world_text(p, ImVec2(cx, b.y + 2), out);
        }
        if (p.probe) p.probe("esp:" + std::to_string(t.key));
    }
}

inline void draw_radar(const WorldPaint& p, const json& item, const world::Frame& f, ImVec2 screen)
{
    const float side = std::min(item.value("size", 180) * p.s, std::min(screen.x, screen.y) / 2), edge = 16 * p.s;
    const std::string corner = item.value("corner", "tr");
    const ImVec2 at(corner.ends_with('l') ? edge : screen.x - edge - side, corner.starts_with('t') ? edge + 24 * p.s : screen.y - edge - side);
    const ImVec2 c(at.x + side / 2, at.y + side / 2), end(at.x + side, at.y + side);
    const float radius = side / 2;
    p.dl->AddCircleFilled(c, radius, p.back, 64);
    p.dl->AddLine(ImVec2(c.x, at.y), ImVec2(c.x, end.y), alpha(p.line, .2f));
    p.dl->AddLine(ImVec2(at.x, c.y), ImVec2(end.x, c.y), alpha(p.line, .2f));
    p.dl->AddCircle(c, radius, alpha(p.line, .45f), 64, 1);
    p.dl->AddCircleFilled(c, 4 * p.s, p.accent);
    if (p.probe) p.probe("radar");

    // Up on the radar is where the camera looks, along the ground. In a 2D game it is the screen's up.
    double right[3], ahead[3];
    for (int i = 0; i < 3; i++) right[i] = f.camera.right[i], ahead[i] = f.flat ? f.camera.up[i] : f.camera.forward[i];
    if (!f.flat) {
        for (double* v : { right, ahead }) {
            const double along = v[0] * f.up[0] + v[1] * f.up[1] + v[2] * f.up[2];
            double len = 0;
            for (int i = 0; i < 3; i++) v[i] -= f.up[i] * along, len += v[i] * v[i];
            len = std::sqrt(len);
            for (int i = 0; i < 3; i++) v[i] /= std::max(1e-9, len);
        }
    }
    const double range = item.value("range", 50.0), upm = std::max(1e-9, f.units_per_meter);
    const double* from = f.has_player ? f.player : f.camera.pos;
    for (auto& t : f.things) {
        const json* g = group_of(item, t.group);
        if (!g) continue;
        double x = 0, y = 0;
        for (int i = 0; i < 3; i++) x += (t.pos[i] - from[i]) * right[i], y += (t.pos[i] - from[i]) * ahead[i];
        x /= upm * range, y /= upm * range;
        if (!(x * x + y * y <= 1)) continue;  // outside the ring, or not a number
        p.dl->AddCircleFilled(ImVec2(c.x + (float)x * (side / 2 - 5 * p.s), c.y - (float)y * (side / 2 - 5 * p.s)), 3.5f * p.s,
            ImGui::ColorConvertFloat4ToU32(hex(g->value("color", "#ff5a5a"))));
        if (p.probe) p.probe("radar:" + std::to_string(t.key));
    }
}

inline void draw_world(const WorldPaint& p, const json& menu, ImVec2 screen)
{
    const auto tabs = menu.find("tabs");
    if (tabs == menu.end()) return;
    std::shared_ptr<const world::Frame> frame;
    for (auto& tab : *tabs)
        for (auto& it : tab.value("items", json::array())) {
            const std::string type = it.value("type", "");
            if ((type != "esp" && type != "radar" && type != "aim") || !it.value("on", false) || !it.value("available", true)) continue;
            if (!frame) frame = world::latest();
            if (type == "aim") p.dl->AddCircle(ImVec2(screen.x / 2, screen.y / 2), (float)it.value("radius", 120.0), p.accent, 0, std::max(1.f, p.s));
            else if (!frame->camera.ok) continue;
            else if (type == "esp") draw_esp(p, it, *frame, screen);
            else draw_radar(p, it, *frame, screen);
        }
}

}
