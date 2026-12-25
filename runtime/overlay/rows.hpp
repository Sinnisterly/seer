// The menu as ImGui draws it. The game's own frame and the separate window share
// this, each with its own Rows and Frame.
#pragma once
#include "loathe/menu.hpp"
#include "tab_label.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "imgui.h"

namespace loathe::overlay {

inline ImVec4 hex(const std::string& s, float a = 1.f)
{
    if (s.size() != 7 || s[0] != '#') return ImVec4(0.996f, 0.059f, 0.141f, a);
    unsigned v = strtoul(s.c_str() + 1, nullptr, 16);
    return ImVec4(((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, a);
}

inline void style(const std::string& accent)
{
    // The menu can load before the first frame sets ImGui up. init_common applies it then.
    if (!ImGui::GetCurrentContext()) return;
    ImGui::StyleColorsDark();
    auto& s = ImGui::GetStyle();
    s.WindowRounding = 8;
    s.FrameRounding = 5;
    s.GrabRounding = 5;
    s.TabRounding = 5;
    s.WindowPadding = ImVec2(12, 12);
    s.ItemSpacing = ImVec2(8, 7);
    s.WindowBorderSize = 1;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.067f, 0.078f, 0.094f, 0.96f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.08f);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 0.05f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(1, 1, 1, 0.09f);
    c[ImGuiCol_FrameBgActive] = ImVec4(1, 1, 1, 0.12f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.09f, 0.1f, 0.12f, 1);
    ImVec4 a = hex(accent);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = a;
    c[ImGuiCol_Button] = ImVec4(a.x, a.y, a.z, 0.25f);
    c[ImGuiCol_ButtonHovered] = ImVec4(a.x, a.y, a.z, 0.45f);
    c[ImGuiCol_ButtonActive] = ImVec4(a.x, a.y, a.z, 0.65f);
    c[ImGuiCol_Header] = c[ImGuiCol_Tab] = ImVec4(a.x, a.y, a.z, 0.2f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = ImVec4(a.x, a.y, a.z, 0.4f);
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_TabSelected] = ImVec4(a.x, a.y, a.z, 0.55f);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_ResizeGripHovered] = ImVec4(a.x, a.y, a.z, 0.5f);
}

// A clean system font when there is one. ImGui's built-in pixel font is the fallback.
inline void load_font()
{
    wchar_t win[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win, MAX_PATH);
    for (const wchar_t* name : { L"segoeui.ttf", L"tahoma.ttf", L"arial.ttf" }) {
        std::wstring font = std::wstring(win, n) + L"\\Fonts\\" + name;
        if (!n || GetFileAttributesW(font.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        int len = WideCharToMultiByte(CP_UTF8, 0, font.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string u(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, font.c_str(), -1, u.data(), len, nullptr, nullptr);
        if (ImGui::GetIO().Fonts->AddFontFromFileTTF(u.c_str(), 17.f)) break;
    }
}

// What to draw, refreshed from the menu module a few times a second (not every frame).
struct Frame
{
    uint64_t rev = ~0ull;
    ULONGLONG hint_at = 0;
    json menu;
    json hint;
    bool visible = false;
    bool mine = false;  // this renderer is the active one
    std::string accent;

    void refresh(const char* renderer)
    {
        ULONGLONG now = GetTickCount64();
        uint64_t latest = menu::revision();
        if (latest != rev) {
            rev = latest;
            mine = menu::renderer() == renderer;  // another renderer may have taken over
            menu = mine && menu::layout().value("enabled", false) ? menu::resolved() : json();
            visible = mine && menu::visible();
            std::string next = menu.is_object() ? menu.value("accent", "") : "";
            if (next != accent) {
                accent = next;
                style(accent);
            }
            hint_at = 0;
        }
        if (now - hint_at > 500) {
            hint = mine ? menu::hint() : json();
            hint_at = now;
        }
    }
    bool hint_shown() const { return hint.is_object() && hint.value("visible", false); }
    bool menu_shown() const { return visible && menu.is_object(); }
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

    // The menu window with its title bar and close button.
    void window(const json& m, ULONGLONG now)
    {
        ImGui::SetNextWindowPos(ImVec2(40, 60), ImGuiCond_FirstUseEver);
        // Width is the one set in the Menu Builder. Height follows the content.
        float width = (float)std::clamp(m.value("width", 380), 260, 640);
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, FLT_MAX));
        bool open = true;
        std::string title = m.value("title", "Mod menu") + "###loathe_menu";
        if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) draw(m, now);
        ImGui::End();
        if (!open) act({ { "op", "close" } });
    }

    void draw(const json& m, ULONGLONG now)
    {
        now_ = now;
        const json& tabs = m.at("tabs");
        if (tabs.size() > 1 && ImGui::BeginTabBar("tabs")) {
            for (size_t i = 0; i < tabs.size(); i++) {
                const json& t = tabs[i];
                if (ImGui::BeginTabItem(tab_label(t.value("name", "Tab"), i).c_str())) {
                    page(t.at("items"));
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        } else if (tabs.size() == 1) {
            page(tabs[0].at("items"));
        } else {
            ImGui::TextUnformatted("Nothing here yet. Build the menu in the dashboard.");
        }
        ImGui::Spacing();
        ImGui::TextDisabled("%s hides this menu", m.value("hotkey", "Insert").c_str());
        if (m.contains("credit") && m["credit"].is_string()) ImGui::TextDisabled("%s", m["credit"].get<std::string>().c_str());

        // Hotkeys stay off while a text or number box has the keyboard.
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
    std::vector<Held> held_;
    ULONGLONG now_ = 0, typing_at_ = 0, reset_at_ = 0;
    bool typing_ = false;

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

    void mark(const std::string& name) const
    {
        if (probe) probe(name);
    }

    static void small_text(const std::string& text)
    {
        ImGui::SetWindowFontScale(0.85f);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
        ImGui::SetWindowFontScale(1.f);
    }

    // Rows above the first subtab show on every page.
    void page(const json& items)
    {
        auto is_subtab = [](const json& it) { return it.value("type", "") == "subtab"; };
        auto first = std::find_if(items.begin(), items.end(), is_subtab);
        run(items.begin(), first);
        if (first == items.end() || !ImGui::BeginTabBar("pages")) return;
        size_t i = 0;
        for (auto it = first; it != items.end(); ++i) {
            auto next = std::find_if(it + 1, items.end(), is_subtab);
            std::string key = it->value("key", json()).dump();
            bool open = ImGui::BeginTabItem((it->value("text", "Page") + "###p" + key).c_str());
            mark("subtab:" + it->value("key", std::string()));
            if (open) {
                run(it + 1, next);
                ImGui::EndTabItem();
            }
            it = next;
        }
        ImGui::EndTabBar();
    }

    void run(json::const_iterator from, json::const_iterator to)
    {
        bool open = true;
        for (auto it = from; it != to; ++it) {
            if (it->value("type", "") == "section") {
                ImGui::SetNextItemOpen(!it->value("folded", false), ImGuiCond_Once);
                std::string key = it->value("key", json()).dump();
                open = ImGui::CollapsingHeader((it->value("text", "") + "###s" + key).c_str());
                mark("section:" + it->value("key", std::string()));
            } else if (open) {
                row(*it);
            }
        }
    }

    void row(const json& it)
    {
        std::string type = it.value("type", ""), text = it.value("text", ""), id = it.value("id", "");
        if (type == "header") {
            // Accent text over a full-width line. ImGui's SeparatorText puts a short bar on the left
            // that reads like a switch next to the checkboxes.
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopStyleColor();
            ImGui::Separator();
            return;
        }
        if (type == "text") { ImGui::TextWrapped("%s", text.c_str()); return; }
        if (type == "separator") { ImGui::Separator(); return; }
        if (type == "reset") {
            bool armed = reset_at_ && now_ - reset_at_ < 3000;
            std::string label = (armed ? std::string("Click again to reset") : text.empty() ? std::string("Reset") : text) + "###reset";
            if (ImGui::Button(label.c_str())) {
                if (armed) act({ { "op", "reset" } });
                reset_at_ = armed ? 0 : now_;
            }
            mark("reset");
            return;
        }
        if (id.empty()) return;

        ImGui::PushID(id.c_str());
        bool available = it.value("available", true);
        if (!available) ImGui::BeginDisabled();
        if (it.value("button", false) || it.value("isAction", false)) {
            if (ImGui::Button(text.c_str())) act({ { "op", "trigger" }, { "id", id } });
        } else {
            bool on = it.value("enabled", false);
            if (ImGui::Checkbox(text.c_str(), &on)) act({ { "op", "enabled" }, { "id", id }, { "on", on } });
        }
        mark(id);
        std::string tip = it.value("tip", ""), key = it.value("hotkey", ""), help = it.value("help", "");
        if (!tip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip.c_str());
        if (!key.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("[%s]", key.c_str());
        }
        value(it, id);
        int index = 0;
        for (auto& in : it.value("inputs", json::array())) input(in, id, index++);
        if (!help.empty()) {
            small_text(help);
            mark("help:" + id);
        }
        if (!available) {
            ImGui::EndDisabled();
            small_text(it.value("reason", "Not available."));
            mark("reason:" + id);
        }
        ImGui::PopID();
    }

    void value(const json& it, const std::string& id)
    {
        std::string control = it.value("control", "none");
        if (control == "none") return;
        double v = real(shown(id, -1, it.value("value", json(0))));
        double lo = it.value("min", 0.0), hi = it.value("max", 100.0), step = it.value("step", 1.0);
        if (control == "slider") {
            bool whole = std::floor(step) == step && std::floor(lo) == lo && std::floor(v) == v;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderScalar("##v", ImGuiDataType_Double, &v, &lo, &hi, whole ? "%.0f" : "%.2f"))
                hold(id, -1, number(whole ? std::round(v) : v));
            if (ImGui::IsItemDeactivatedAfterEdit()) send(id, -1);
            mark(id + ":value");
        } else if (control == "stepper") {
            if (ImGui::Button("-##less", ImVec2(ImGui::GetFrameHeight(), 0))) set(id, -1, number(std::max(lo, v - step)));
            mark(id + ":minus");
            ImGui::SameLine();
            ImGui::Text("%.15g", v);
            ImGui::SameLine();
            if (ImGui::Button("+##more", ImVec2(ImGui::GetFrameHeight(), 0))) set(id, -1, number(std::min(hi, v + step)));
            mark(id + ":plus");
        } else if (control == "number") {
            number_box(id, -1, v);
            mark(id + ":value");
        } else if (control == "dropdown") {
            choose(it, id, -1, shown(id, -1, it.value("value", json(0))));
            return;
        }
    }

    void number_box(const std::string& id, int index, double v)
    {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputDouble("##n", &v, 0, 0, "%.15g")) hold(id, index, number(v));
        if (ImGui::IsItemDeactivatedAfterEdit()) send(id, index);
    }

    void choose(const json& row, const std::string& id, int index, const json& current)
    {
        ImGui::SetNextItemWidth(-1);
        bool open = ImGui::BeginCombo("##c", preview(row, current).c_str());
        mark(index < 0 ? id + ":value" : id + ":input:" + std::to_string(index));
        if (!open) return;
        int i = 0;
        for (auto& c : row.value("choices", json::array())) {
            std::string name = c.value("name", "");
            json v = c.value("value", json(0));
            ImGui::PushID(i++);
            if (ImGui::Selectable(name.c_str(), v == current)) set(id, index, v);
            mark(id + ":choice:" + name);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    void input(const json& in, const std::string& id, int index)
    {
        std::string kind = in.value("kind", ""), name = in.value("name", "");
        ImGui::PushID(index);
        json v = shown(id, index, in.value("value", json()));
        if (kind == "bool") {
            bool on = real(v) != 0;
            if (ImGui::Checkbox(name.c_str(), &on)) set(id, index, on);
            mark(id + ":input:" + std::to_string(index));
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine();
            if (kind == "enum") {
                choose(in, id, index, v);
            } else if (kind == "string") {
                char text[1025]{};
                if (v.is_string()) std::strncpy(text, v.get_ref<const std::string&>().c_str(), sizeof text - 1);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::InputText("##t", text, sizeof text)) hold(id, index, first_chars(text, 256));
                if (ImGui::IsItemDeactivatedAfterEdit()) send(id, index);
                mark(id + ":input:" + std::to_string(index));
            } else {
                number_box(id, index, real(v));
                mark(id + ":input:" + std::to_string(index));
            }
        }
        ImGui::PopID();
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
