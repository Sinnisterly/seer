// The menu as Seer paints it. The game's own frame and the separate window share
// this, each with its own Rows and Frame. ImGui only supplies ids, hover, text input,
// scrolling and clipping: everything seen is drawn here.
#pragma once
#include "loathe/menu.hpp"
#include "skin.hpp"
#include "self/pieces.hpp"
#include "world_draw.hpp"

#include <cstdio>
#include <functional>
#include <set>

namespace loathe::overlay {

inline json with_own_pages(json m);
inline bool has_hud(const json& m);

// What to draw, refreshed from the menu module a few times a second (not every frame).
struct Frame
{
    uint64_t rev = ~0ull;
    ULONGLONG hint_at = 0;
    json menu;
    json hint;
    bool visible = false;
    bool mine = false;  // this renderer is the active one

    void refresh(const char* renderer)
    {
        ULONGLONG now = GetTickCount64();
        uint64_t latest = menu::revision();
        if (latest != rev) {
            rev = latest;
            mine = menu::renderer() == renderer;  // another renderer may have taken over
            menu = mine && menu::layout().value("enabled", false) ? with_own_pages(menu::resolved()) : json();
            visible = mine && menu::visible();
            hint_at = 0;
        }
        if (now - hint_at > 500) {
            hint = mine ? menu::hint() : json();
            hint_at = now;
        }
    }
    bool hint_shown() const { return hint.is_object() && hint.value("visible", false); }
    bool menu_shown() const { return visible && menu.is_object(); }
    bool hud_shown() const { return has_hud(menu); }
};

inline void draw_hint(const json& h)
{
    if (!h.is_object() || !h.value("visible", false)) return;
    std::string text = h.value("text", "");
    std::string tip = "  (" + h.value("tip", "") + ")";
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* f = ImGui::GetFont();
    float size = ImGui::GetFontSize() * 0.9f;
    ImVec2 t1 = f->CalcTextSizeA(size, FLT_MAX, 0, text.c_str());
    ImVec2 t2 = f->CalcTextSizeA(size, FLT_MAX, 0, tip.c_str());
    ImVec2 p(10, 10);
    float dot = 8;
    dl->AddRectFilled(p, ImVec2(p.x + dot + 18 + t1.x + t2.x + 10, p.y + t1.y + 10), IM_COL32(10, 12, 15, 170), 6);
    ImVec4 c = hex(h.value("color", "#3FB950"));
    dl->AddCircleFilled(ImVec2(p.x + 10, p.y + 5 + t1.y / 2), dot / 2, ImGui::ColorConvertFloat4ToU32(c));
    dl->AddText(f, size, ImVec2(p.x + 20, p.y + 5), IM_COL32(235, 238, 242, 255), text.c_str());
    dl->AddText(f, size, ImVec2(p.x + 20 + t1.x, p.y + 5), IM_COL32(150, 156, 164, 255), tip.c_str());
}

// The rows of one menu, and what the player has done that the runtime has not shown yet.
struct Rows
{
    std::function<void(json)> act;
    std::function<void(const std::string&)> probe;  // tests: called after each control with its name
    float base_scale = 0;                           // 0: from the screen's height. Tests set it.
    Atlas atlas;

    // Call between frames, before the renderer's own new frame. True when its font texture is stale.
    bool prepare(const json& m, float screen_h)
    {
        const bool menu = m.is_object();
        read_look(menu ? m.value("look", json()) : json());
        std::map<std::string, int> wanted;
        if (menu) {
            if (!look_.logo.empty()) wanted[look_.logo] = 256;
            const auto tabs = m.find("tabs");
            for (auto& t : tabs != m.end() ? *tabs : json::array())
                if (const std::string icon = t.value("icon", ""); icon.starts_with("file:")) wanted[icon.substr(5)] = std::max(wanted[icon.substr(5)], 64);
            if (!look_.image.empty()) wanted[look_.image] = 1024;
        }
        // Item pictures the grid asked for while drawing.
        for (auto& name : icons_)
            if (wanted.size() < 128) wanted[name] = 64;
        return atlas.build(look_, scale_of(menu ? place_of(m) : json(), screen_h), wanted);
    }

    // The whole menu: its panels, placed and sized as the player left them.
    void window(const json& m, ULONGLONG now)
    {
        now_ = now;
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 screen = io.DisplaySize;
        read_look(m.value("look", json()));
        json place = place_of(m);
        if (grip_) place["scale"] = grip_scale_;
        metrics(m, screen);
        const json& tabs = m.at("tabs");
        tab_ = std::clamp(tab_, 0, std::max(0, (int)tabs.size() - 1));
        body_ = atlas.body ? atlas.body : ImGui::GetFont();
        title_ = atlas.title ? atlas.title : body_;
        small_ = atlas.small_font ? atlas.small_font : body_;
        keys(m);
        const Plan p = arrange(m, screen);
        const ImVec2 at = origin(place, screen, p.size);
        ImGui::SetNextWindowPos(at);
        ImGui::SetNextWindowSize(p.size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
        push_style();
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove
            | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
        if (ImGui::Begin("###loathe_menu", nullptr, flags)) {
            // A first frame has not measured the rows yet, so it draws nothing to see.
            fade_ = content_h_ < 0 ? 0.f : std::min(1.f, fade_ + io.DeltaTime * 12);
            panels(at, p);
            header(m, at, p);
            if (p.tabs) pages(m, at, p);
            content(m, at, p);
            if (look_.details) details(m, at, p);
            grip(place, at, p.size);
        }
        ImGui::End();
        ring();
        pop_style();
        ImGui::PopStyleVar(3);
        typing();
    }

    // Sizes, fonts and the accent for this screen.
    void metrics(const json& m, ImVec2 screen)
    {
        json place = place_of(m);
        if (grip_) place["scale"] = grip_scale_;
        s_ = scale_of(place, screen.y);
        accent_ = hex(m.value("accent", ""));
        body_ = atlas.body ? atlas.body : ImGui::GetFont();
        title_ = atlas.title ? atlas.title : body_;
        small_ = atlas.small_font ? atlas.small_font : body_;
        fs_ = std::round(look_.size * s_);
        small_size_ = std::round(fs_ * .85f);
        key_size_ = std::round(fs_ * .75f);
        title_size_ = std::round(fs_ * 1.35f);
        rr_ = std::min(look_.corners, 10.f) * .8f * s_;
        // Every row and piece is spaced by these, and nothing else.
        px_ = std::round(12 * s_);
        py_ = std::round(8 * s_);
        gap_ = std::round(6 * s_);
        control_ = std::round(fs_ * 1.45f);
    }

    // What a control shows: what the player set, until the runtime's copy catches up.
    // index is -1 for the row's value, else the input's.
    json shown(const std::string& id, int index, const json& copy)
    {
        auto h = find(id, index);
        if (h == held_.end()) return copy;
        // The copy is a moment old: keep what was let go until it shows up there.
        if (h->sent && (h->value == copy || now_ - h->sent > 5000)) {
            held_.erase(h);
            return copy;
        }
        return h->value;
    }

    // The closed dropdown: the choice's name, or the number when it is not in the list.
    static std::string preview(const json& row, const json& value)
    {
        for (auto& c : row.value("choices", json::array()))
            if (c.value("value", json()) == value) return c.value("name", "");
        if (!value.is_number()) return value.is_string() ? value.get<std::string>() : std::string();
        char text[32];
        std::snprintf(text, sizeof text, "%.15g", value.get<double>());
        return text;
    }

private:
    struct Held { std::string id; int index; json value; ULONGLONG sent; };
    // Where the parts go, relative to the menu's top left.
    struct Plan { ImVec2 size; ImRect header, bar, side, body, details; bool tabs = false; float gap = 0; };

    std::vector<Held> held_;
    ULONGLONG now_ = 0, typing_at_ = 0, reset_at_ = 0, pending_at_ = 0;
    bool typing_ = false, drag_ = false, grip_ = false;

    Look look_;
    json look_in_ = json(1);  // never a look, so the first one is read
    ImVec4 accent_;
    ImFont *body_ = nullptr, *title_ = nullptr, *small_ = nullptr;
    float s_ = 1, fs_ = 17, small_size_ = 14, title_size_ = 23, rr_ = 6, fade_ = 0, off_ = 1;
    float pad_ = 0, key_size_ = 13;  // pad_: inside each part, only when they are separate panels
    float px_ = 12, py_ = 8, gap_ = 6, control_ = 25;  // row padding, the gap inside a row, a control's height
    float content_h_ = -1, side_h_ = 0, details_h_ = 0;
    int tab_ = 0;
    std::map<std::string, bool> open_;       // sections the player opened or folded
    std::map<std::string, std::string> sub_;  // the subtab picked on each page
    std::string detail_, edit_;              // the row the details panel shows; the slider being typed into
    bool edit_focus_ = false;
    json pending_;                           // a place just sent, until the menu has it
    ImVec2 grab_;
    float grip_scale_ = 1, grip_w_ = 0;

    // ---- place and size ----

    void read_look(const json& in)
    {
        if (in == look_in_) return;
        look_in_ = in;
        look_.read(in);
        content_h_ = -1;
    }

    json place_of(const json& m)
    {
        json saved = m.value("place", json::object());
        if (!saved.is_object()) saved = json::object();
        if (!pending_.is_null()) {
            auto same = [&](const char* k) { return std::fabs(saved.value(k, -2.0) - pending_.value(k, 0.0)) < 1e-3; };
            if ((same("x") && same("y") && same("scale")) || GetTickCount64() - pending_at_ > 5000) pending_ = json();
            else return pending_;
        }
        return { { "x", saved.value("x", -1.0) }, { "y", saved.value("y", -1.0) }, { "scale", saved.value("scale", 1.0) } };
    }

    float scale_of(const json& place, float screen_h) const
    {
        const float base = base_scale > 0 ? base_scale : std::clamp(screen_h / 1080.f, .75f, 2.5f);
        return base * (float)(place.is_object() ? std::clamp(place.value("scale", 1.0), .6, 1.6) : 1.0);
    }

    void save_place(double x, double y, double scale)
    {
        pending_ = { { "x", x }, { "y", y }, { "scale", scale } };
        pending_at_ = GetTickCount64();
        act({ { "op", "place" }, { "x", x }, { "y", y }, { "scale", scale } });
    }

    ImVec2 origin(const json& place, ImVec2 screen, ImVec2 size)
    {
        const ImVec2 free(std::max(0.f, screen.x - size.x), std::max(0.f, screen.y - size.y));
        const float x = (float)place.value("x", -1.0), y = (float)place.value("y", -1.0);
        ImVec2 at(x < 0 ? 40 * s_ : x * free.x, y < 0 ? 60 * s_ : y * free.y);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (drag_ && ImGui::IsMousePosValid()) at = ImVec2(mouse.x - grab_.x, mouse.y - grab_.y);
        if (grip_) at = grab_;
        return ImVec2(std::round(std::clamp(at.x, 0.f, free.x)), std::round(std::clamp(at.y, 0.f, free.y)));
    }

    // The parts as the Menu Builder's preview lays them out: 10 between them, 12 of padding
    // around all of them, or inside each when they are separate panels.
    Plan arrange(const json& m, ImVec2 screen)
    {
        const float s = s_;
        const json& tabs = m.at("tabs");
        Plan p;
        p.tabs = tabs.size() > 1;
        const bool side = p.tabs && (look_.pages == "left" || look_.pages == "right");
        const bool bar = p.tabs && !side;
        const float gap = std::round(10 * s), edge = look_.split ? 0 : std::round(12 * s);
        pad_ = look_.split ? std::round(12 * s) : 0;
        float side_w = side ? std::round(150 * s) : 0, det_w = look_.details ? std::round(210 * s) : 0;
        const float gaps = gap * ((side ? 1 : 0) + (look_.details ? 1 : 0)) + edge * 2;
        float w = (float)std::clamp(m.value("width", 380), 240, 1600) * s;
        w = std::max(w, side_w + det_w + gaps + 260 * s);
        w = std::round(std::min(w, screen.x - 16));
        if (w - side_w - det_w - gaps < 200 * s && side_w + det_w > 0) {
            const float k = std::max(.3f, (w - gaps - 200 * s) / (side_w + det_w));
            side_w = std::round(side_w * k), det_w = std::round(det_w * k);
        }

        const float logo = atlas.picture(look_.logo) ? 32 * s : 0;
        const float header_h = std::round(std::max(logo, title_size_ * 1.35f) + pad_ * 2);
        const float bar_h = bar ? std::round(lay_tabs(tabs, w - edge * 2 - pad_ * 2).second + pad_ * 2) : 0;
        const float credit = m.contains("credit") && m["credit"].is_string() ? small_size_ + 8 * s : 0;
        float natural = std::max(0.f, content_h_) + pad_ * 2 + credit;
        if (side) natural = std::max(natural, side_h_);
        if (look_.details) natural = std::max(natural, details_h_);
        const float rows = edge * 2 + header_h + gap + (bar ? bar_h + gap : 0);
        float h = look_.height > 0 ? look_.height * s : std::min(rows + natural, 900 * s);
        if (content_h_ < 0 && look_.height <= 0) h = screen.y;
        h = std::round(std::max(rows + 80 * s, h));
        h = std::min(h, screen.y - 16);
        p.size = ImVec2(w, h);

        p.header = ImRect(edge, edge, w - edge, edge + header_h);
        float top = p.header.Max.y + gap, bottom = h - edge;
        if (bar && look_.pages == "top") {
            p.bar = ImRect(edge, top, w - edge, top + bar_h);
            top += bar_h + gap;
        } else if (bar) {
            p.bar = ImRect(edge, bottom - bar_h, w - edge, bottom);
            bottom -= bar_h + gap;
        }
        float left = edge, right = w - edge;
        if (side && look_.pages == "left") {
            p.side = ImRect(left, top, left + side_w, bottom);
            left += side_w + gap;
        } else if (side) {
            p.side = ImRect(right - side_w, top, right, bottom);
            right -= side_w + gap;
        }
        if (look_.details) {
            const bool first = side && look_.pages == "right";
            p.details = first ? ImRect(left, top, left + det_w, bottom) : ImRect(right - det_w, top, right, bottom);
            if (first) left += det_w + gap;
            else right -= det_w + gap;
        }
        p.body = ImRect(left, top, right, bottom);
        return p;
    }

    // ---- drawing helpers ----

    ImU32 col(ImVec4 c, float a = 1) const { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * a * fade_ * off_)); }
    ImVec4 on_accent() const { return on_color(accent_); }

    ImVec2 measure(ImFont* f, float size, const std::string& t, float wrap = 0) const
    {
        const ImVec2 v = f->CalcTextSizeA(size, FLT_MAX, wrap, t.c_str());
        return ImVec2(std::ceil(v.x), std::ceil(v.y));
    }

    void write(ImFont* f, float size, ImVec2 at, ImU32 color, const std::string& t, float wrap = 0) const
    {
        ImGui::GetWindowDrawList()->AddText(f, size, ImVec2(std::round(at.x), std::round(at.y)), color, t.c_str(), nullptr, wrap);
    }

    // Heavier text without a second font: the same again, a little to the right.
    void bold(ImFont* f, float size, ImVec2 at, float width, ImU32 color, const std::string& t) const
    {
        write_fit(f, size, at, width, color, t);
        write_fit(f, size, ImVec2(at.x + std::max(1.f, std::round(.6f * s_)), at.y), width, color, t);
    }

    // One line, ending in "..." when it does not fit.
    void write_fit(ImFont* f, float size, ImVec2 at, float width, ImU32 color, std::string t) const
    {
        if (measure(f, size, t).x > width + .5f) {
            while (!t.empty() && measure(f, size, t + "...").x > width) {
                while (!t.empty() && (t.back() & 0xC0) == 0x80) t.pop_back();
                if (!t.empty()) t.pop_back();
            }
            t += "...";
        }
        write(f, size, at, color, t);
    }

    void rect(const ImRect& r, ImU32 color, float rounding) const { ImGui::GetWindowDrawList()->AddRectFilled(r.Min, r.Max, color, rounding); }
    void outline(const ImRect& r, ImU32 color, float rounding, float width = 1) const
    {
        ImGui::GetWindowDrawList()->AddRect(r.Min, r.Max, color, rounding, 0, std::max(1.f, std::round(width * s_)));
    }

    // An invisible button where something is drawn. The keyboard reaches it too.
    // adjust: Left and Right change its value (side_) instead of moving the focus.
    bool hit(const char* id, const ImRect& r, bool adjust = false)
    {
        focused_ = std::strcmp(id, "##move") && std::strcmp(id, "##size") && keys_on(ImGui::GetID(id), r, adjust);
        ImGui::SetCursorScreenPos(r.Min);
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(std::max(1.f, r.GetWidth()), std::max(1.f, r.GetHeight())));
        return clicked || (focused_ && press_);
    }

    // ---- the keyboard ----

    struct Key { ImGuiID id; ImRect r, clip; bool adjust, popup; };

    // Lists a control for the arrow keys. True when it has the focus.
    bool keys_on(ImGuiID id, const ImRect& r, bool adjust)
    {
        if (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) return false;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        items_.push_back({ id, r, ImRect(dl->GetClipRectMin(), dl->GetClipRectMax()), adjust,
            (ImGui::GetCurrentWindow()->Flags & ImGuiWindowFlags_Popup) != 0 });
        if (!ring_ || id != focus_) return false;
        if (scroll_ && (r.Min.y < dl->GetClipRectMin().y || r.Max.y > dl->GetClipRectMax().y)) ImGui::SetScrollFromPosY(r.GetCenter().y - ImGui::GetWindowPos().y, .5f);
        scroll_ = false;
        return true;
    }

    // Reads this frame's keys against what the last frame drew.
    void keys(const json& m)
    {
        const ImGuiIO& io = ImGui::GetIO();
        std::vector<Key> drawn;
        drawn.swap(items_);
        press_ = false;
        side_ = 0;
        // Coming back after a while (the menu was closed) starts without a ring.
        if (now_ - keys_at_ > 500 || io.MouseClicked[0]) ring_ = false;
        keys_at_ = now_;
        // While a box is being typed in, the keys are its own, and so is the Escape or Enter that leaves it.
        const bool text = io.WantTextInput, was = text_;
        text_ = text;
        if (text || was) return;
        const bool popup = std::any_of(drawn.begin(), drawn.end(), [](const Key& k) { return k.popup; });
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            if (popup) escape_popup_ = true;
            else act({ { "op", "close" } });
            return;
        }
        if (ring_) ImGui::SetNextFrameWantCaptureKeyboard(true);  // the game must not move along
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const bool left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow), right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        if (popup) std::erase_if(drawn, [](const Key& k) { return !k.popup; });
        auto at = std::find_if(drawn.begin(), drawn.end(), [&](const Key& k) { return k.id == focus_; });
        if (up || down || left || right) {
            if (!ring_ || at == drawn.end()) {
                // The first arrow only shows where the focus is.
                if (!drawn.empty()) focus_ = at == drawn.end() ? drawn.front().id : at->id, ring_ = scroll_ = true;
                return;
            }
            if ((left || right) && at->adjust) {
                side_ = right ? 1 : -1;
                return;
            }
            const ImVec2 from = at->r.GetCenter();
            const Key* best = nullptr;
            float best_score = FLT_MAX;
            for (const Key& k : drawn) {
                if (k.id == focus_) continue;
                const ImVec2 to = k.r.GetCenter();
                const float low = std::min(at->r.GetHeight(), k.r.GetHeight()) / 2;
                const float x_gap = std::max({ 0.f, k.r.Min.x - at->r.Max.x, at->r.Min.x - k.r.Max.x });
                float score;
                if (up || down) {
                    const float dy = down ? to.y - from.y : from.y - to.y;
                    if (dy <= low) continue;
                    score = dy + x_gap * 2 + std::fabs(to.x - from.x) * .01f;
                } else {
                    const float dx = right ? to.x - from.x : from.x - to.x;
                    if (dx <= 0 || std::fabs(to.y - from.y) > std::max(at->r.GetHeight(), k.r.GetHeight()) / 2) continue;
                    score = dx;
                }
                if (score < best_score) best = &k, best_score = score;
            }
            if (best) focus_ = best->id, scroll_ = true;
        }
        press_ = ring_ && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false));
    }

    // The accent ring around the focused control, over everything, cut off where its panel ends.
    void ring() const
    {
        if (!ring_) return;
        for (const Key& k : items_) {
            if (k.id != focus_) continue;
            ImDrawList* dl = ImGui::GetForegroundDrawList();
            const float out = std::round(2 * s_) + 1;
            ImRect clip = k.clip;
            clip.Expand(out);
            dl->PushClipRect(clip.Min, clip.Max);
            dl->AddRect(ImVec2(k.r.Min.x - out, k.r.Min.y - out), ImVec2(k.r.Max.x + out, k.r.Max.y + out), ImGui::ColorConvertFloat4ToU32(accent_),
                rr_ + out, 0, std::max(2.f, std::round(2 * s_)));
            dl->PopClipRect();
            return;
        }
    }

    // Moves toward target a little each frame, for hover and switch motion.
    static float ease(const char* key, float target)
    {
        float* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(key), target);
        const float step = ImGui::GetIO().DeltaTime * 9;
        *v += std::clamp(target - *v, -step, step);
        return *v;
    }

    // Text input, scrollbars, popups and tooltips are ImGui's own, dressed as the menu.
    void push_style() const
    {
        const ImVec4 clear(0, 0, 0, 0);
        const ImVec4 back(look_.color.x, look_.color.y, look_.color.z, .98f);
        const std::pair<ImGuiCol, ImVec4> colors[] = {
            { ImGuiCol_Text, look_.text }, { ImGuiCol_TextDisabled, look_.dim }, { ImGuiCol_PopupBg, back }, { ImGuiCol_Border, look_.line },
            { ImGuiCol_FrameBg, look_.field }, { ImGuiCol_FrameBgHovered, look_.field }, { ImGuiCol_FrameBgActive, look_.field },
            { ImGuiCol_TextSelectedBg, ImVec4(accent_.x, accent_.y, accent_.z, .4f) }, { ImGuiCol_ScrollbarBg, clear },
            { ImGuiCol_ScrollbarGrab, look_.line }, { ImGuiCol_ScrollbarGrabHovered, look_.dim }, { ImGuiCol_ScrollbarGrabActive, accent_ },
        };
        for (auto& [which, color] : colors) ImGui::PushStyleColor(which, color);
        const float round = std::min(look_.corners, 10.f) * .8f * s_;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, round);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, round);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, std::round(8 * s_));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, std::min(look_.corners, 4.f) * s_);
    }
    static void pop_style()
    {
        ImGui::PopStyleVar(6);
        ImGui::PopStyleColor(12);
    }

    // ---- panels, header, pages ----

    void panels(ImVec2 at, const Plan& p)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float radius = look_.corners * s_;
        auto shifted = [&](const ImRect& r) { return ImRect(at.x + r.Min.x, at.y + r.Min.y, at.x + r.Max.x, at.y + r.Max.y); };
        auto panel = [&](const ImRect& r) {
            paint_background(dl, look_, atlas, r, radius, s_, fade_);
            if (look_.border > 0) outline(r, col(look_.line), radius, look_.border);
        };
        if (!look_.split) {
            panel(ImRect(at.x, at.y, at.x + p.size.x, at.y + p.size.y));
            return;
        }
        for (const ImRect* r : { &p.header, &p.bar, &p.side, &p.body, &p.details })
            if (r->GetWidth() > 0) panel(shifted(*r));
    }

    void key_cap(ImVec2 at, const std::string& key, float height) const
    {
        const float w = std::max(height, measure(small_, key_size_, key).x + 12 * s_);
        const ImRect r(at.x, at.y, at.x + w, at.y + height);
        const float round = std::min(rr_, 5 * s_);
        rect(r, col(look_.field), round);
        outline(r, col(look_.line), round);
        rect(ImRect(r.Min.x + std::min(round, 2 * s_), r.Max.y - std::max(2.f, 2 * s_), r.Max.x - std::min(round, 2 * s_), r.Max.y), col(look_.line), 0);
        write(small_, key_size_, ImVec2(r.Min.x + (w - measure(small_, key_size_, key).x) / 2, r.Min.y + (height - key_size_) / 2 - 1),
            col(look_.text), key);
    }
    float key_cap_width(const std::string& key, float height) const { return std::max(height, measure(small_, key_size_, key).x + 12 * s_); }

    void header(const json& m, ImVec2 at, const Plan& p)
    {
        const float s = s_, h = p.header.GetHeight();
        const ImRect r(at.x + p.header.Min.x, at.y + p.header.Min.y, at.x + p.header.Max.x, at.y + p.header.Max.y);
        const std::string key = m.value("hotkey", "Insert");
        const float cap_h = std::round(key_size_ + 8 * s);
        const float close_w = measure(body_, fs_, "Close").x, cap_w = key_cap_width(key, cap_h);
        const ImRect close(r.Max.x - pad_ - close_w - cap_w - 16 * s, r.Min.y + (h - cap_h) / 2 - 4 * s, r.Max.x - pad_ + 4 * s, r.Min.y + (h + cap_h) / 2 + 4 * s);

        // The header moves the menu. The close button sits on top of it.
        ImGui::SetNextItemAllowOverlap();
        hit("##move", r);
        mark("header");
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (ImGui::IsItemActivated()) grab_ = ImVec2(mouse.x - at.x, mouse.y - at.y);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 3)) drag_ = true;
        if (drag_ && !ImGui::IsMouseDown(0)) {
            drag_ = false;
            const ImVec2 screen = ImGui::GetIO().DisplaySize, free(screen.x - p.size.x, screen.y - p.size.y);
            save_place(free.x > 0 ? std::clamp(at.x / free.x, 0.f, 1.f) : 0, free.y > 0 ? std::clamp(at.y / free.y, 0.f, 1.f) : 0,
                place_of(m).value("scale", 1.0));
        }

        float x = r.Min.x + pad_;
        if (const Picture* logo = atlas.picture(look_.logo)) {
            float lh = 32 * s, lw = lh * logo->w / logo->h;
            if (lw > 160 * s) lw = 160 * s, lh = lw * logo->h / logo->w;
            const ImVec2 min(std::round(x), std::round(r.Min.y + (h - lh) / 2));
            ImGui::GetWindowDrawList()->AddImage(ImGui::GetIO().Fonts->TexID, min, ImVec2(min.x + lw, min.y + lh), logo->uv0, logo->uv1,
                col(ImVec4(1, 1, 1, 1)));
            x += lw + 10 * s;
        }
        bold(title_, title_size_, ImVec2(x, r.Min.y + (h - title_size_) / 2), close.Min.x - x - 8 * s, col(look_.text), m.value("title", "Mod menu"));

        ImGui::PushID("close");
        if (hit("##close", close)) act({ { "op", "close" } });
        mark("close");
        const float hot = ease("h", ImGui::IsItemHovered() ? 1.f : 0.f);
        ImGui::PopID();
        if (hot > 0) rect(close, col(look_.row, .1f * hot), rr_);
        key_cap(ImVec2(close.Min.x + 4 * s, r.Min.y + (h - cap_h) / 2), key, cap_h);
        write(body_, fs_, ImVec2(close.Max.x - 4 * s - close_w, r.Min.y + (h - fs_) / 2),
            col(ImLerp(look_.dim, look_.text, hot)), "Close");
    }

    static std::string tab_name(const json& t)
    {
        const std::string n = t.value("name", "Tab");
        return n.empty() ? "Tab" : n;
    }

    // Page names side by side, on as many lines as they need. Returns where each goes and the height.
    std::pair<std::vector<ImRect>, float> lay_tabs(const json& tabs, float width) const
    {
        std::vector<ImRect> out;
        const float h = std::round(fs_ * 2.1f), gap = std::round(4 * s_);
        float x = 0, y = 0;
        for (auto& t : tabs) {
            const float icon = t.value("icon", "").empty() ? 0 : fs_ * 1.2f + 8 * s_;
            const float w = std::min(width, std::round(measure(body_, fs_, tab_name(t)).x + icon + 24 * s_));
            if (x > 0 && x + w > width) x = 0, y += h + gap;
            out.push_back(ImRect(x, y, x + w, y + h));
            x += w + gap;
        }
        return { std::move(out), y + h };
    }

    // A page's button: accent behind the picked one.
    void tab_box(const ImRect& r, bool picked)
    {
        const float hot = ease("h", ImGui::IsItemHovered() ? 1.f : 0.f);
        const float on = ease("s", picked ? 1.f : 0.f);
        if (hot > 0) rect(r, col(look_.row, (look_.row_opacity + .04f) * hot), rr_);
        if (on > 0) rect(r, col(accent_, .2f * on), rr_);
    }

    void tab_item(const json& t, int i, const ImRect& r)
    {
        ImGui::PushID(i);
        if (hit("##tab", r)) tab_ = i, content_h_ = std::max(content_h_, 0.f);
        mark("tab:" + std::to_string(i));
        tab_box(r, tab_ == i);
        ImGui::PopID();
        const ImVec4 ink = tab_ == i ? accent_ : look_.text;
        const std::string icon = t.value("icon", ""), name = tab_name(t);
        const float size = std::round(fs_ * 1.2f);
        float x = r.Min.x + 12 * s_;
        const ImVec2 at(std::round(x), std::round(r.Min.y + (r.GetHeight() - size) / 2));
        if (!icon.empty()) {
            if (icon.starts_with("file:")) {
                if (const Picture* pic = atlas.picture(icon.substr(5)))
                    ImGui::GetWindowDrawList()->AddImage(ImGui::GetIO().Fonts->TexID, at, ImVec2(at.x + size, at.y + size), pic->uv0, pic->uv1,
                        col(ImVec4(1, 1, 1, 1)));
            } else {
                paint_icon(ImGui::GetWindowDrawList(), icon, at, size, col(ink));
            }
            x += size + 8 * s_;
        }
        const ImVec2 where(x, r.Min.y + (r.GetHeight() - fs_) / 2);
        if (tab_ == i) bold(body_, fs_, where, r.Max.x - x - 4 * s_, col(ink), name);
        else write_fit(body_, fs_, where, r.Max.x - x - 4 * s_, col(ink), name);
    }

    void pages(const json& m, ImVec2 at, const Plan& p)
    {
        const json& tabs = m.at("tabs");
        if (p.bar.GetWidth() > 0) {
            const auto [where, h] = lay_tabs(tabs, p.bar.GetWidth() - pad_ * 2);
            const ImVec2 o(at.x + p.bar.Min.x + pad_, at.y + p.bar.Min.y + pad_);
            int i = 0;
            for (const ImRect& r : where) {
                tab_item(tabs[i], i, ImRect(o.x + r.Min.x, o.y + r.Min.y, o.x + r.Max.x, o.y + r.Max.y));
                ++i;
            }
            return;
        }
        const float h = std::round(fs_ * 2.1f), gap = std::round(4 * s_);
        side_h_ = tabs.size() * (h + gap) - gap + pad_ * 2;
        ImGui::SetCursorScreenPos(ImVec2(at.x + p.side.Min.x + pad_, at.y + p.side.Min.y + pad_));
        if (ImGui::BeginChild("pages", ImVec2(p.side.GetWidth() - pad_ * 2, p.side.GetHeight() - pad_ * 2), 0, ImGuiWindowFlags_NoBackground)) {
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            for (size_t i = 0; i < tabs.size(); i++)
                tab_item(tabs[i], (int)i, ImRect(o.x, o.y + i * (h + gap), o.x + w, o.y + i * (h + gap) + h));
        }
        ImGui::EndChild();
    }

    void grip(const json& place, ImVec2 at, ImVec2 size)
    {
        const float side = std::round(14 * s_);
        const ImRect r(at.x + size.x - side, at.y + size.y - side, at.x + size.x, at.y + size.y);
        hit("##size", r);
        mark("grip");
        const ImGuiIO& io = ImGui::GetIO();
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            grip_ = false;
            save_place(-1, -1, 1);
        } else if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 3) && !grip_) {
            grip_ = true;
            grab_ = at;  // the top left stays put while sizing
            grip_scale_ = (float)place.value("scale", 1.0);
            grip_w_ = size.x / grip_scale_;
        }
        if (grip_ && ImGui::IsMouseDown(0)) {
            const float want = (io.MousePos.x - at.x) / std::max(1.f, grip_w_);
            grip_scale_ = std::clamp(want, .6f, 1.6f);
        } else if (grip_) {
            grip_ = false;
            const ImVec2 free(io.DisplaySize.x - size.x, io.DisplaySize.y - size.y);
            save_place(free.x > 0 ? std::clamp(at.x / free.x, 0.f, 1.f) : 0, free.y > 0 ? std::clamp(at.y / free.y, 0.f, 1.f) : 0, grip_scale_);
        }
        const ImU32 ink = col(hot ? accent_ : look_.dim, hot ? 1.f : .6f);
        const float in = std::max(3.f, look_.corners * s_ * .3f);
        for (int i = 1; i <= 2; i++) {
            const float d = i * 4 * s_;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(r.Max.x - in - d, r.Max.y - in), ImVec2(r.Max.x - in, r.Max.y - in - d), ink, std::max(1.f, 1.5f * s_));
        }
    }

    // ---- rows ----

    void content(const json& m, ImVec2 at, const Plan& p)
    {
        const ImRect body(at.x + p.body.Min.x + pad_, at.y + p.body.Min.y + pad_, at.x + p.body.Max.x - pad_, at.y + p.body.Max.y - pad_);
        float bottom = body.Max.y;
        if (m.contains("credit") && m["credit"].is_string()) {
            bottom -= small_size_ + 8 * s_;
            write_fit(small_, small_size_, ImVec2(body.Min.x, bottom + 8 * s_), body.GetWidth() - 14 * s_, col(look_.dim), m["credit"].get<std::string>());
        }
        ImGui::SetCursorScreenPos(body.Min);
        const json& tabs = m.at("tabs");
        // Each page scrolls on its own.
        const std::string name = "content" + std::to_string(tab_);
        const ImVec2 size(body.GetWidth(), std::max(1.f, bottom - body.Min.y));
        if (ImGui::BeginChild(name.c_str(), size, 0, ImGuiWindowFlags_NoBackground)) {
            ImGui::PushFont(body_);
            ImGui::SetWindowFontScale(fs_ / body_->FontSize);
            const ImVec2 start = ImGui::GetCursorScreenPos();
            float y = start.y;
            const float w0 = ImGui::GetContentRegionAvail().x;
            if (!tabs.empty()) {
                const float h = std::round(fs_ * 1.45f);
                search_box("##search", "Search", search_, ImRect(start.x, y, start.x + w0, y + h));
                mark("search");
                y += h + std::round(look_.spacing * s_);
            }
            if (!search_.empty()) {
                const auto hits = found(tabs);
                if (hits.empty()) {
                    write(body_, fs_, ImVec2(start.x, y), col(look_.dim), "Nothing matches.");
                    y += fs_;
                } else {
                    run(hits, start.x, y, w0);
                }
            } else if (tabs.empty()) {
                const std::string t = "Nothing here yet. Build the menu in the dashboard.";
                const float w = ImGui::GetContentRegionAvail().x;
                write(body_, fs_, ImVec2(start.x, y), col(look_.dim), t, w);
                y += measure(body_, fs_, t, w).y;
            } else if (tabs[tab_].at("items").empty()) {
                write(body_, fs_, ImVec2(start.x, y), col(look_.dim), "This tab is empty.");
                y += fs_;
            } else {
                page(tabs[tab_].at("items"), start.x, y, ImGui::GetContentRegionAvail().x);
            }
            content_h_ = std::max(0.f, y - start.y - look_.spacing * s_);
            ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + content_h_));
            ImGui::Dummy(ImVec2(1, 0));
            ImGui::PopFont();
        }
        ImGui::EndChild();
    }

    // Rows above the first subtab show on every page.
    void page(const json& items, float x, float& y, float w)
    {
        auto is_subtab = [](const json& it) { return it.value("type", "") == "subtab"; };
        auto first = std::find_if(items.begin(), items.end(), is_subtab);
        auto list = [](json::const_iterator a, json::const_iterator b) {
            std::vector<const json*> out;
            for (; a != b; ++a) out.push_back(&*a);
            return out;
        };
        run(list(items.begin(), first), x, y, w);
        if (first == items.end()) return;

        const std::string page_id = std::to_string(tab_);
        std::vector<json::const_iterator> subs;
        for (auto it = first; it != items.end(); ++it)
            if (is_subtab(*it)) subs.push_back(it);
        auto key_of = [](const json& it) { return it.value("key", json()).dump(); };
        std::string& picked = sub_[page_id];
        size_t on = 0;
        for (size_t i = 0; i < subs.size(); i++)
            if (key_of(*subs[i]) == picked) on = i;

        const float h = std::round(fs_ * 2.1f), gap = std::round(4 * s_);
        float cx = x;
        for (size_t i = 0; i < subs.size(); i++) {
            const std::string name = subs[i]->value("text", "Page");
            const float bw = std::min(w, measure(body_, fs_, name).x + 24 * s_);
            if (cx > x && cx + bw > x + w) cx = x, y += h + gap;
            const ImRect r(cx, y, cx + bw, y + h);
            ImGui::PushID((int)i + 1000);
            if (hit("##sub", r)) picked = key_of(*subs[i]), on = i;
            mark("subtab:" + subs[i]->value("key", std::string()));
            tab_box(r, on == i);
            ImGui::PopID();
            const ImVec2 where(cx + 12 * s_, y + (h - fs_) / 2);
            if (on == i) bold(body_, fs_, where, bw - 18 * s_, col(accent_), name);
            else write_fit(body_, fs_, where, bw - 18 * s_, col(look_.text), name);
            cx += bw + gap;
        }
        y += h + std::round(look_.spacing * s_);
        ImGui::PushID((int)on + 2000);
        run(list(subs[on] + 1, on + 1 < subs.size() ? subs[on + 1] : items.end()), x, y, w);
        ImGui::PopID();
    }

    // What one cell of the grid drew, waiting for its neighbour so both get the same height.
    struct Cell { float x, height; std::string id; bool dim, box; };

    void run(const std::vector<const json*>& list, float x, float& y, float w)
    {
        const float gap = std::round(look_.spacing * s_);
        const int columns = look_.columns == 2 && w >= 300 * s_ ? 2 : 1;
        const float cw = std::floor((w - gap * (columns - 1)) / columns);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImDrawListSplitter split;
        split.Split(dl, 2);
        split.SetCurrentChannel(dl, 1);
        std::vector<Cell> cells;
        auto flush = [&] {
            if (cells.empty()) return;
            float h = 0;
            for (auto& c : cells) h = std::max(h, c.height);
            split.SetCurrentChannel(dl, 0);
            for (auto& c : cells) {
                if (!c.box) continue;
                const ImRect r(c.x, y, c.x + cw, y + h);
                const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(r.Min, r.Max);
                if (over) detail_ = c.id;
                ImGui::PushID(c.id.c_str());
                const float hot = ease("row", over && !c.dim ? 1.f : 0.f);
                ImGui::PopID();
                rect(r, col(look_.row, (look_.row_opacity + .045f * hot) * (c.dim ? .6f : 1.f)), rr_);
            }
            split.SetCurrentChannel(dl, 1);
            y += h + gap;
            cells.clear();
        };
        bool open = true;
        for (size_t n = 0; n < list.size(); n++) {
            const json* const it = list[n];
            const std::string type = it->value("type", "");
            if (type == "section") {
                flush();
                open = section(*it, x, y, w);
                y += gap;
            } else if (!open) {
                continue;
            } else if (type == "grid" || type == "spots" || type == "esp" || type == "radar" || type == "aim" || type == "profiles") {
                flush();
                ImGui::PushID((int)n + 3000);
                split.SetCurrentChannel(dl, 1);
                const float h = type == "grid" ? grid(*it, x, y, w) : type == "spots" ? spots(*it, x, y, w) : type == "profiles" ? profiles(*it, x, y, w) : world_row(*it, x, y, w);
                split.SetCurrentChannel(dl, 0);
                rect(ImRect(x, y, x + w, y + h), col(look_.row, look_.row_opacity), rr_);
                split.SetCurrentChannel(dl, 1);
                ImGui::PopID();
                y += h + gap;
            } else if (type == "header" || type == "separator") {
                flush();
                span(*it, type, x, y, w);
                y += gap;
            } else {
                const std::string id = it->value("id", "");
                const bool box = type != "text";
                if (box && id.empty() && type != "reset") continue;
                const float cx = x + cells.size() * (cw + gap);
                float bottom = y;
                if (box && type != "reset") bottom += row(*it, id, cx, y, cw);
                else span(*it, type, cx, bottom, cw);
                cells.push_back({ cx, bottom - y, id, !it->value("available", true), box });
                if ((int)cells.size() == columns) flush();
            }
        }
        flush();
        split.Merge(dl);
    }

    bool section(const json& it, float x, float& y, float w)
    {
        const std::string key = it.value("key", json()).dump(), where = std::to_string(tab_) + ":" + key;
        auto [open, added] = open_.try_emplace(where, !it.value("folded", false));
        const ImRect r(x, y, x + w, y + std::round(fs_ * 1.9f));
        ImGui::PushID(("s" + key).c_str());
        if (hit("##section", r)) open->second = !open->second;
        mark("section:" + it.value("key", std::string()));
        const float hot = ease("h", ImGui::IsItemHovered() ? 1.f : 0.f);
        ImGui::PopID();
        if (hot > 0) rect(r, col(accent_, .08f * hot), rr_);
        const float cy = std::round((r.Min.y + r.Max.y) / 2);
        arrow(ImVec2(r.Max.x - px_ - 5 * s_, cy), open->second, col(accent_));
        bold(body_, fs_, ImVec2(r.Min.x + px_, cy - fs_ / 2), w - px_ * 2 - fs_, col(accent_), it.value("text", ""));
        rect(ImRect(r.Min.x, r.Max.y - std::max(1.f, std::round(s_)), r.Max.x, r.Max.y), col(look_.line), 0);
        y = r.Max.y;
        return open->second;
    }

    // A button with a label: filled with the accent, or only outlined.
    bool button(const char* id, const ImRect& r, const std::string& label, bool filled)
    {
        const bool pressed = hit(id, r);
        ImGui::PushID(id);
        const float hot = ease("h", ImGui::IsItemHovered() ? 1.f : 0.f);
        ImGui::PopID();
        const float down = ImGui::IsItemActive() ? .85f : 1.f;
        rect(r, filled ? col(accent_, down) : col(look_.field, down), rr_);
        if (!filled) outline(r, col(ImLerp(look_.line, accent_, hot)), rr_);
        const float tw = std::min(measure(body_, fs_, label).x, r.GetWidth() - 8 * s_);
        write_fit(body_, fs_, ImVec2(r.Min.x + (r.GetWidth() - tw) / 2, r.Min.y + (r.GetHeight() - fs_) / 2), tw,
            col(filled ? on_accent() : look_.text), label);
        return pressed;
    }

    // Rows that take the whole width and have no box of their own.
    void span(const json& it, const std::string& type, float x, float& y, float w)
    {
        const std::string text = it.value("text", "");
        const float line = std::max(1.f, std::round(s_));
        if (type == "header") {
            y += 4 * s_;
            bold(body_, fs_, ImVec2(x, y), w, col(look_.text), text);
            y += fs_ + 2 * s_;
        } else if (type == "text") {
            const float h = measure(body_, fs_, text, w).y, pad = std::max(0.f, std::round((std::round(fs_ * 2.1f) - h) / 2));
            write(body_, fs_, ImVec2(x, y + pad), col(look_.text), text, w);
            y += h + pad * 2;
        } else if (type == "separator") {
            y += 2 * s_;
            rect(ImRect(x, y, x + w, y + line), col(look_.line), 0);
            y += line + 2 * s_;
        } else {
            // A row like any other: the name, and a button that asks to be clicked twice.
            const bool armed = reset_at_ && now_ - reset_at_ < 3000;
            const float bw = std::round(fs_ * 4), right = x + w - px_;
            const ImRect r(right - bw, y + py_, right, y + py_ + control_);
            write_fit(body_, fs_, ImVec2(x + px_, y + py_ + (control_ - fs_) / 2), r.Min.x - gap_ - x - px_, col(look_.text), text.empty() ? "Reset" : text);
            if (button("##reset", r, armed ? "Sure?" : "Reset", armed)) {
                if (armed) act({ { "op", "reset" } });
                reset_at_ = armed ? 0 : now_;
            }
            mark("reset");
            y = r.Max.y + py_;
        }
    }

    void toggle(const ImRect& r, bool on)
    {
        const float t = ease("on", on ? 1.f : 0.f), hot = ImGui::IsItemHovered() ? 1.f : 0.f;
        const float round = std::min(r.GetHeight() / 2, rr_ * 1.6f);
        rect(r, col(ImLerp(look_.field, accent_, t)), round);
        outline(r, col(ImLerp(ImLerp(look_.line, look_.dim, .5f * hot), accent_, t)), round);
        const float k = std::round(fs_ * .9f), in = std::round((r.GetHeight() - k) / 2);
        const float kx = r.Min.x + in + (r.GetWidth() - in * 2 - k) * t;
        rect(ImRect(kx, r.Min.y + in, kx + k, r.Min.y + in + k), col(ImLerp(look_.dim, on_accent(), t)), std::min(rr_, k / 2));
    }

    // One row with a box: the name on the left, then hotkey, the value's control and the switch or
    // button. Star and pin show under the mouse or the ring, in front of those, and move nothing.
    float row(const json& it, const std::string& id, float x, float y, float w)
    {
        const float s = s_, px = px_, py = py_, gap = gap_, control = control_;
        const float mark_w = std::round(fs_ * 1.1f);
        const float left = x + px, right = x + w - px, inner = right - left;
        const bool available = it.value("available", true);
        const bool action = it.value("button", false) || it.value("isAction", false);
        const std::string text = it.value("text", ""), key = it.value("hotkey", ""), kind = it.value("control", "none");
        const size_t first = items_.size();

        ImGui::PushID(id.c_str());
        off_ = available ? 1.f : .55f;
        ImGui::BeginDisabled(!available);

        const bool bare = it.value("bare", false);  // neither switch nor button: only its value
        const float switch_w = bare ? 0 : std::round(fs_ * (action ? 4.f : 2.3f)), switch_h = std::round(fs_ * 1.3f);
        const float cap_h = std::round(key_size_ + 6 * s);
        const float key_w = key.empty() ? 0 : key_cap_width(key, cap_h);
        const float ends = (bare ? 0 : switch_w + gap) + (key_w > 0 ? key_w + gap : 0);
        // A narrow row gives the value's control a full line of its own.
        const bool beside = kind != "none" && inner >= fs_ * 23;
        float value_w = 0;
        if (beside && kind == "slider") value_w = std::floor(fs_ * 9 + std::max(0.f, inner - ends - gap - fs_ * 13) / 2);
        else if (beside) value_w = std::round(fs_ * (kind == "dropdown" ? 9.f : 8.f));
        const float name_w = std::max(fs_ * 3, inner - ends - (beside ? value_w + gap : 0));

        const ImVec2 name = measure(body_, fs_, text, name_w);
        const float line = std::max(control, name.y);
        const float mid = y + py + line / 2;
        const float main_h = action ? control : switch_h;
        const ImRect main(right - switch_w, std::round(mid - main_h / 2), right, std::round(mid - main_h / 2) + main_h);
        if (bare) {
        } else if (action) {
            if (button("##run", main, "Run", false)) ask_or(it.value("ask", false), id, { { "op", "trigger" }, { "id", id } });
        } else {
            const bool on = it.value("enabled", false);
            if (hit("##on", main)) ask_or(!on && it.value("ask", false), id, { { "op", "enabled" }, { "id", id }, { "on", !on } });
            toggle(main, on);
        }
        if (!bare) {
            mark(id);
            tooltip(it.value("tip", ""));
        }

        float edge = bare ? right : main.Min.x - gap;
        if (beside) {
            value(it, id, ImRect(edge - value_w, std::round(mid - control / 2), edge, std::round(mid - control / 2) + control));
            edge -= value_w + gap;
        }
        if (key_w > 0) {
            key_cap(ImVec2(edge - key_w, std::round(mid - cap_h / 2)), key, cap_h);
            edge -= key_w + gap;
        }
        float cy = y + py + line;
        if (kind != "none" && !beside) {
            cy += gap;
            value(it, id, ImRect(left, cy, right, cy + control));
            cy += control;
        }

        int index = 0;
        for (auto& in : it.value("inputs", json::array())) {
            cy += gap;
            input(in, id, index++, left + px, right, cy, control);
            cy += control;
        }

        if (confirm_ == id && now_ <= confirm_until_) {
            cy += gap;
            cy += confirm_row(id, left, right, cy, control);
        }

        const std::string help = it.value("help", "");
        if (!help.empty() && !look_.details) {
            cy += gap;
            cy += note("help:" + id, help, ImVec2(left, cy), inner, col(look_.dim));
        }
        ImGui::EndDisabled();
        off_ = 1;
        if (!available) {
            cy += gap;
            cy += note("reason:" + id, it.value("reason", "Not available."), ImVec2(left, cy), inner, col(look_.text));
        }
        const float height = std::max(std::round(fs_ * 2.1f), cy + py - y);

        // Star and pin work even for a row that cannot be used. A script's controls have neither.
        float room = name_w;
        bool show = false;
        if (!id.starts_with("script:")) {
            const bool fav = it.value("favorite", false), pin = it.value("pinned", false);
            const ImRect at(edge - mark_w * 2, std::round(mid - mark_w / 2), edge - mark_w, std::round(mid - mark_w / 2) + mark_w);
            const ImRect next(at.Max.x, at.Min.y, at.Max.x + mark_w, at.Max.y);
            if (hit("##fav", at)) act({ { "op", "favorite" }, { "id", id }, { "on", !fav } });
            const bool fav_over = ImGui::IsItemHovered();
            mark(id + ":star");
            tooltip(fav ? "Remove from Favorites" : "Add to Favorites");
            if (hit("##pin", next)) act({ { "op", "pin" }, { "id", id }, { "on", !pin } });
            const bool pin_over = ImGui::IsItemHovered();
            mark(id + ":pin");
            tooltip(pin ? "Take off the quick panel" : "Pin: keep on screen when the menu is closed");
            show = under(first, ImRect(x, y, x + w, y + height));
            if (show) {
                star(at, fav, false, fav_over);
                star(next, pin, true, pin_over);
                if (probe) probe(id + ":marks");
                room = std::min(name_w, at.Min.x - gap - left);
            }
        }
        const ImU32 ink = col(look_.text, available ? 1.f : .55f);
        const ImVec2 where(left, mid - name.y / 2);
        if (show && name.x > room) write_fit(body_, fs_, ImVec2(left, mid - fs_ / 2), room, ink, text);
        else write(body_, fs_, where, ink, text, name_w);
        ImGui::PopID();
        return height;
    }

    // The mouse or the keyboard ring is on this row. first: items_.size() before its controls.
    bool under(size_t first, const ImRect& r) const
    {
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(r.Min, r.Max)) return true;
        return ring_ && std::any_of(items_.begin() + first, items_.end(), [&](const Key& k) { return k.id == focus_; });
    }

    // Right when folded, down when open.
    void arrow(ImVec2 c, bool open, ImU32 color) const
    {
        const float a = 4.5f * s_;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (open) dl->AddTriangleFilled(ImVec2(c.x - a, c.y - a * .5f), ImVec2(c.x + a, c.y - a * .5f), ImVec2(c.x, c.y + a * .7f), color);
        else dl->AddTriangleFilled(ImVec2(c.x - a * .5f, c.y - a), ImVec2(c.x + a * .7f, c.y), ImVec2(c.x - a * .5f, c.y + a), color);
    }

    float note(const std::string& name, const std::string& text, ImVec2 at, float w, ImU32 color)
    {
        const ImVec2 size = measure(small_, small_size_, text, w);
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy(ImVec2(w, size.y));
        mark(name);
        write(small_, small_size_, at, color, text, w);
        return size.y;
    }

    void tooltip(const std::string& tip) const
    {
        if (!tip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * s_, 6 * s_));
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1);
            ImGui::SetTooltip("%s", tip.c_str());
            ImGui::PopStyleVar(2);
        }
    }

    // A slider, stepper, number box or dropdown in the given space.
    void value(const json& it, const std::string& id, const ImRect& r)
    {
        const std::string kind = it.value("control", "none");
        if (kind == "dropdown") {
            choose(it, id, -1, shown(id, -1, it.value("value", json(0))), r);
            return;
        }
        double v = real(shown(id, -1, it.value("value", json(0))));
        const double lo = it.value("min", 0.0), hi = it.value("max", 100.0), step = it.value("step", 1.0);
        if (kind == "slider") {
            slider(id, r, v, lo, hi, step);
        } else if (kind == "stepper") {
            // Right aligned: a button, the number, a button.
            const float b = std::round(fs_ * 2.1f), gap = std::round(6 * s_);
            char t[32];
            std::snprintf(t, sizeof t, "%.15g", v);
            const float mid = std::max(std::round(fs_ * 3), measure(body_, fs_, t).x);
            const ImRect more(r.Max.x - b, r.Min.y, r.Max.x, r.Max.y), less(more.Min.x - gap * 2 - mid - b, r.Min.y, more.Min.x - gap * 2 - mid, r.Max.y);
            if (step_button("##less", less, false)) set(id, -1, number(std::max(lo, v - step)));
            if (focused_ && side_) set(id, -1, number(std::clamp(v + side_ * step, lo, hi)));
            mark(id + ":minus");
            if (step_button("##more", more, true)) set(id, -1, number(std::min(hi, v + step)));
            if (focused_ && side_) set(id, -1, number(std::clamp(v + side_ * step, lo, hi)));
            mark(id + ":plus");
            centered(ImRect(less.Max.x, r.Min.y, more.Min.x, r.Max.y), t);
        } else if (kind == "number") {
            number_box(id, -1, v, ImRect(std::max(r.Min.x, r.Max.x - std::round(fs_ * 8)), r.Min.y, r.Max.x, r.Max.y));
            mark(id + ":value");
        }
    }

    void centered(const ImRect& r, const std::string& t) const
    {
        const float w = std::min(measure(body_, fs_, t).x, r.GetWidth());
        write_fit(body_, fs_, ImVec2(r.Min.x + (r.GetWidth() - w) / 2, r.Min.y + (r.GetHeight() - fs_) / 2), w, col(look_.text), t);
    }

    bool step_button(const char* id, const ImRect& r, bool plus)
    {
        const bool pressed = hit(id, r, true);
        rect(r, col(look_.field), rr_);
        outline(r, col(ImGui::IsItemHovered() ? accent_ : look_.line), rr_);
        const ImVec2 c = r.GetCenter();
        const float a = std::round(r.GetHeight() * .2f), t = std::max(1.f, std::round(2 * s_));
        const ImU32 ink = col(look_.text);
        rect(ImRect(c.x - a, c.y - t / 2, c.x + a, c.y + t / 2), ink, 0);
        if (plus) rect(ImRect(c.x - t / 2, c.y - a, c.x + t / 2, c.y + a), ink, 0);
        return pressed;
    }

    void slider(const std::string& id, const ImRect& r, double v, double lo, double hi, double step, const char* unit = "")
    {
        const bool whole = std::floor(step) == step && std::floor(lo) == lo && std::floor(v) == v;
        const ImRect number_at(r.Max.x - std::round(fs_ * 3), r.Min.y, r.Max.x, r.Max.y), track(r.Min.x, r.Min.y, number_at.Min.x - 8 * s_, r.Max.y);
        const std::string mine = std::to_string(tab_) + ":" + id;
        // Ctrl and click types the number, as ImGui's own sliders do.
        if (edit_ == mine) {
            if (edit_focus_) ImGui::SetKeyboardFocusHere();
            edit_focus_ = false;
            number_box(id, -1, v, r);
            mark(id + ":value");
            if (ImGui::IsItemDeactivated()) edit_.clear();
            return;
        }
        hit("##v", track, true);
        mark(id + ":value");
        if (focused_ && side_) set(id, -1, number(std::clamp(v + side_ * step, lo, hi)));
        const float knob = std::round(10 * s_);
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemActivated() && io.KeyCtrl) {
            edit_ = mine;
            edit_focus_ = true;
        } else if (ImGui::IsItemActive() && edit_ != mine && hi > lo) {
            const float t = std::clamp((io.MousePos.x - track.Min.x - knob / 2) / std::max(1.f, track.GetWidth() - knob), 0.f, 1.f);
            double next = lo + (hi - lo) * t;
            next = whole ? std::round(next) : std::round(next * 100) / 100;
            if (next != v) hold(id, -1, number(v = next));
        }
        if (ImGui::IsItemDeactivated()) {
            auto h = find(id, -1);
            if (h != held_.end() && !h->sent) send(id, -1);
        }
        const float t = hi > lo ? (float)std::clamp((v - lo) / (hi - lo), 0.0, 1.0) : 0.f;
        const float hot = ease("v", ImGui::IsItemHovered() || ImGui::IsItemActive() ? 1.f : 0.f);
        const float cy = std::round((track.Min.y + track.Max.y) / 2), half = std::round(3 * s_);
        const float round = look_.corners > 0 ? half : 0;
        const float kx = std::round(track.Min.x + (track.GetWidth() - knob) * t);
        rect(ImRect(track.Min.x, cy - half, track.Max.x, cy + half), col(look_.field), round);
        outline(ImRect(track.Min.x, cy - half, track.Max.x, cy + half), col(look_.line, .7f), round);
        rect(ImRect(track.Min.x, cy - half, kx + knob / 2, cy + half), col(accent_), round);
        const float kh = std::round(8 * s_ + hot * s_);
        rect(ImRect(kx, cy - kh, kx + knob, cy + kh), col(look_.text), std::min(look_.corners, 4.f) * s_);
        char text[32];
        int n = std::snprintf(text, sizeof text, whole ? "%.0f" : "%.2f", v);
        if (!whole) {  // 1.50 reads as 1.5, and 1.00 as 1
            while (text[n - 1] == '0') text[--n] = 0;
            if (text[n - 1] == '.') text[--n] = 0;
        }
        std::snprintf(text + std::strlen(text), sizeof text - std::strlen(text), "%s", unit);
        const float tw = std::min(measure(body_, fs_, text).x, number_at.GetWidth());
        write_fit(body_, fs_, ImVec2(number_at.Max.x - tw, r.Min.y + (r.GetHeight() - fs_) / 2), tw, col(look_.text), text);
    }

    // ImGui's text input, at the menu's size.
    void text_frame(const ImRect& r)
    {
        focused_ = keys_on(ImGui::GetID("##box"), r, false);
        if (focused_ && press_) ImGui::SetKeyboardFocusHere();
        ImGui::SetCursorScreenPos(r.Min);
        ImGui::SetNextItemWidth(r.GetWidth());
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::round(8 * s_), std::max(0.f, (r.GetHeight() - ImGui::GetFontSize()) / 2)));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade_ * off_);
    }

    void number_box(const std::string& id, int index, double v, const ImRect& r)
    {
        text_frame(r);
        if (ImGui::InputDouble("##n", &v, 0, 0, "%.15g")) hold(id, index, number(v));
        ImGui::PopStyleVar(2);
        if (ImGui::IsItemDeactivatedAfterEdit()) send(id, index);
    }

    void choose(const json& row, const std::string& id, int index, const json& current, const ImRect& r)
    {
        const bool pressed = hit("##c", r, true);
        if (focused_ && side_) {
            const json all = row.value("choices", json::array());
            for (int i = 0; i < (int)all.size(); i++)
                if (all[i].value("value", json(0)) == current) {
                    set(id, index, all[std::clamp(i + side_, 0, (int)all.size() - 1)].value("value", json(0)));
                    break;
                }
        }
        mark(index < 0 ? id + ":value" : id + ":input:" + std::to_string(index));
        const bool hot = ImGui::IsItemHovered();
        rect(r, col(look_.field), rr_);
        outline(r, col(hot ? accent_ : look_.line), rr_);
        write_fit(body_, fs_, ImVec2(r.Min.x + 8 * s_, r.Min.y + (r.GetHeight() - fs_) / 2), r.GetWidth() - 30 * s_, col(look_.text), preview(row, current));
        const ImVec2 c(r.Max.x - 13 * s_, (r.Min.y + r.Max.y) / 2);
        const float a = 4 * s_;
        const ImVec2 chevron[] = { { c.x - a, c.y - a / 2 }, { c.x, c.y + a / 2 }, { c.x + a, c.y - a / 2 } };
        ImGui::GetWindowDrawList()->AddPolyline(chevron, 3, col(look_.dim), 0, std::max(1.f, 1.5f * s_));
        if (pressed) ImGui::OpenPopup("##list");

        if (!ImGui::IsPopupOpen("##list")) return;
        const json choices = row.value("choices", json::array());
        const float h = std::round(fs_ * 1.8f), pad = std::round(4 * s_);
        const float tall = std::min(choices.size() * h, h * 8) + pad * 2;
        const float screen = ImGui::GetIO().DisplaySize.y;
        const float top = r.Max.y + 2 + tall <= screen ? r.Max.y + 2 : std::max(0.f, r.Min.y - 2 - tall);
        ImGui::SetNextWindowPos(ImVec2(r.Min.x, top));
        ImGui::SetNextWindowSize(ImVec2(r.GetWidth(), tall));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 1);
        if (ImGui::BeginPopup("##list", ImGuiWindowFlags_NoMove)) {
            if (escape_popup_) ImGui::CloseCurrentPopup(), escape_popup_ = false;
            const ImVec2 o = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            int i = 0;
            for (auto& choice : choices) {
                const std::string name = choice.value("name", "");
                const json v = choice.value("value", json(0));
                const ImRect item(o.x, o.y + i * h, o.x + w, o.y + (i + 1) * h);
                ImGui::PushID(i++);
                if (hit("##choice", item)) {
                    set(id, index, v);
                    ImGui::CloseCurrentPopup();
                }
                mark(id + ":choice:" + name);
                if (ImGui::IsItemHovered()) rect(item, col(look_.row, look_.row_opacity + .08f), rr_);
                if (v == current) rect(item, col(accent_, .2f), rr_);
                write_fit(body_, fs_, ImVec2(item.Min.x + 8 * s_, item.Min.y + (h - fs_) / 2), w - 12 * s_, col(v == current ? accent_ : look_.text), name);
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(3);
    }

    void input(const json& in, const std::string& id, int index, float left, float right, float y, float control)
    {
        const std::string kind = in.value("kind", ""), name = in.value("name", "");
        ImGui::PushID(index);
        const json v = shown(id, index, in.value("value", json()));
        const float label = std::round(std::clamp(measure(body_, fs_, name).x, fs_ * 6, (right - left) * .5f));
        write_fit(body_, fs_, ImVec2(left, y + (control - fs_) / 2), label, col(look_.dim), name);
        const ImRect r(left + label + std::round(8 * s_), y, right, y + control);
        const std::string mine = id + ":input:" + std::to_string(index);
        if (kind == "bool") {
            const float h = std::round(fs_ * 1.3f);
            const ImRect box(right - std::round(fs_ * 2.3f), std::round(y + (control - h) / 2), right, std::round(y + (control - h) / 2) + h);
            const bool on = real(v) != 0;
            if (hit("##b", box)) set(id, index, !on);
            mark(mine);
            toggle(box, on);
        } else if (kind == "enum") {
            choose(in, id, index, v, r);
        } else if (kind == "string") {
            char text[1025]{};
            if (v.is_string()) std::strncpy(text, v.get_ref<const std::string&>().c_str(), sizeof text - 1);
            text_frame(r);
            if (ImGui::InputText("##t", text, sizeof text)) hold(id, index, first_chars(text, 256));
            ImGui::PopStyleVar(2);
            if (ImGui::IsItemDeactivatedAfterEdit()) send(id, index);
            mark(mine);
        } else {
            number_box(id, index, real(v), r);
            mark(mine);
        }
        ImGui::PopID();
    }

    // ---- the details panel ----

    void details(const json& m, ImVec2 at, const Plan& p)
    {
        ImGui::SetCursorScreenPos(ImVec2(at.x + p.details.Min.x + pad_, at.y + p.details.Min.y + pad_));
        const ImVec2 size(p.details.GetWidth() - pad_ * 2, std::max(1.f, p.details.GetHeight() - pad_ * 2));
        if (ImGui::BeginChild("details", size, 0, ImGuiWindowFlags_NoBackground)) {
            const json* row = nullptr;
            const json& tabs = m.at("tabs");
            if (tab_ < (int)tabs.size())
                for (auto& it : tabs[tab_].at("items"))
                    if (!detail_.empty() && it.value("id", "") == detail_) row = &it;
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            float y = start.y;
            auto para = [&](ImFont* f, float size_px, const std::string& t, ImU32 color, float after) {
                write(f, size_px, ImVec2(start.x, y), color, t, w);
                y += measure(f, size_px, t, w).y + after * s_;
            };
            if (!row) {
                para(small_, small_size_, "Point at a row to read about it.", col(look_.dim), 0);
            } else {
                para(body_, std::round(fs_ * 1.15f), row->value("text", ""), col(look_.text), 8);
                rect(ImRect(start.x, y, start.x + 28 * s_, y + std::max(2.f, 2 * s_)), col(accent_), 0);
                y += 10 * s_;
                const std::string help = row->value("help", ""), tip = row->value("tip", "");
                if (!help.empty()) para(small_, small_size_, help, col(look_.dim), 14);
                else if (!tip.empty()) para(small_, small_size_, tip, col(look_.dim), 14);
                const std::string key = row->value("hotkey", "");
                if (!key.empty()) {
                    para(small_, small_size_, "Hotkey", col(look_.dim), 4);
                    const float h = std::round(key_size_ + 8 * s_);
                    key_cap(ImVec2(start.x, y), key, h);
                    y += h + 14 * s_;
                }
                const std::string value_text = state(*row);
                if (!value_text.empty()) {
                    para(small_, small_size_, "Value", col(look_.dim), 4);
                    para(body_, fs_, value_text, col(accent_), 14);
                }
                if (!row->value("available", true)) para(small_, small_size_, row->value("reason", "Not available."), col(look_.text, .75f), 0);
                ImGui::SetCursorScreenPos(start);
                ImGui::Dummy(ImVec2(w, y - start.y));
                mark("details:" + detail_);
            }
            details_h_ = y - start.y + pad_ * 2;
            ImGui::SetCursorScreenPos(start);
            ImGui::Dummy(ImVec2(1, y - start.y));
        }
        ImGui::EndChild();
    }

    // On or off, and the value, as the details panel words them.
    std::string state(const json& row)
    {
        const std::string id = row.value("id", ""), kind = row.value("control", "none");
        std::string out;
        if (!row.value("button", false) && !row.value("isAction", false)) out = row.value("enabled", false) ? "On" : "Off";
        if (kind == "none") return out;
        const json v = shown(id, -1, row.value("value", json(0)));
        std::string text = kind == "dropdown" ? preview(row, v) : std::string();
        if (kind != "dropdown") {
            char t[32];
            std::snprintf(t, sizeof t, "%.15g", real(v));
            text = t;
        }
        return out.empty() ? text : out + ", " + text;
    }

    // ---- what goes to the runtime ----

    // Hotkeys stay off while a text or number box has the keyboard.
    void typing()
    {
        if (ImGui::GetIO().WantTextInput) {
            if (!typing_ || now_ - typing_at_ >= 300) {
                act({ { "op", "typing" }, { "on", true } });
                typing_ = true;
                typing_at_ = now_;
            }
        } else if (typing_) {
            typing_ = false;
            act({ { "op", "typing" }, { "on", false } });
        }
    }

    std::vector<Held>::iterator find(const std::string& id, int index)
    {
        return std::find_if(held_.begin(), held_.end(), [&](auto& h) { return h.index == index && h.id == id; });
    }

    void hold(const std::string& id, int index, json value)
    {
        if (auto h = find(id, index); h != held_.end()) *h = { id, index, std::move(value), 0 };
        else held_.push_back({ id, index, std::move(value), 0 });
    }

    // Sends what is held, once the player lets go, so a drag does not write the file every frame.
    void send(const std::string& id, int index)
    {
        auto h = find(id, index);
        if (h == held_.end()) return;
        h->sent = now_;
        json a = { { "op", index < 0 ? "value" : "input" }, { "id", id }, { "value", h->value } };
        if (index >= 0) a["index"] = index;
        act(std::move(a));
    }

    void set(const std::string& id, int index, json value)
    {
        hold(id, index, std::move(value));
        send(id, index);
    }

    // Whole numbers go as integers.
    static json number(double v)
    {
        if (std::floor(v) == v && std::fabs(v) < 9.2e18) return static_cast<int64_t>(v);
        return v;
    }

    static double real(const json& v) { return v.is_number() ? v.get<double>() : v.is_boolean() ? double(v.get<bool>()) : 0.0; }

public:
    // Drawn in pieces.hpp.
    void hud(const json& m, bool menu_open, ULONGLONG now);
    bool search_box(const char* id, const char* hint, std::string& value, const ImRect& r);
    std::vector<const json*> found(const json& tabs) const;
    void star(const ImRect& r, bool on, bool is_pin, bool over);
    void ask_or(bool ask, const std::string& key, json action);
    float confirm_row(const std::string& key, float left, float right, float y, float control, const char* question = "Are you sure?");
    bool fold(const std::string& key, const std::string& name, float x, float& cy, float w, const json* switched = nullptr, bool forced = false);
    void saved_line(const std::string& key, const std::string& name, const char* label, const json& go, json remove, const std::string& mark_go,
        const std::string& mark_remove, float left, float right, float y);
    void write_two(ImVec2 at, float width, ImU32 color, const std::string& t, bool centered_lines) const;
    float grid(const json& it, float x, float y, float w);
    float spots(const json& it, float x, float y, float w);
    float world_row(const json& it, float x, float y, float w);
    float profiles(const json& it, float x, float y, float w);

    std::vector<Key> items_;
    ImGuiID focus_ = 0;
    ULONGLONG keys_at_ = 0;
    int side_ = 0;
    bool ring_ = false, scroll_ = false, press_ = false, focused_ = false, text_ = false, escape_popup_ = false;

    std::string search_, profile_name_, confirm_;
    json confirm_action_;
    ULONGLONG confirm_until_ = 0;
    std::map<std::string, std::string> grid_search_;
    std::map<std::string, int> grid_pick_;
    std::set<std::string> pictured_;  // item lists that have had a picture, so they show tiles
    bool ask_focus_ = false;          // the ring moves to Cancel when an x starts asking
    std::set<std::string> icons_;

    std::string focused_name;  // tests: the control the ring is on

    void mark(const std::string& name)
    {
        if (ring_ && focused_) focused_name = name;
        if (probe) probe(name);
    }

    // The first n characters of UTF-8 text.
    static std::string first_chars(const char* s, int n)
    {
        const char* p = s;
        for (; *p; ++p)
            if ((*p & 0xC0) != 0x80 && n-- == 0) break;
        return std::string(s, p);
    }
};
}

#include "pieces.hpp"
