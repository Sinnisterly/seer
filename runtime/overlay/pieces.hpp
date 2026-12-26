// The parts of Rows that draw the ready-made pieces: search, star and pin, the ask row,
// the item grid, saved spots, ESP/radar/aim rows, profiles, the quick panel and
// notifications. All in the menu's own look. Included at the end of rows.hpp.
#pragma once

#include <cctype>

namespace loathe::overlay {

// The menu with the pages Seer adds to every menu: Favorites (when something is starred) and Profiles.
inline json with_own_pages(json m)
{
    if (!m.is_object() || !m.contains("tabs") || m["tabs"].empty()) return m;
    json starred = json::array();
    std::set<std::string> seen;
    for (auto& tab : m["tabs"])
        for (auto& it : tab["items"])
            if (it.value("type", "") == "feature" && it.value("favorite", false) && seen.insert(it.value("id", "")).second) starred.push_back(it);
    if (!starred.empty()) m["tabs"].push_back({ { "name", "Favorites" }, { "items", std::move(starred) } });
    m["tabs"].push_back({ { "name", "Profiles" }, { "items", json::array({ { { "type", "profiles" }, { "names", m.value("profiles", json::array()) },
                                                                            { "notifications", m.value("notifications", true) } } }) } });
    return m;
}

// Whether anything is on screen while the menu is closed.
inline bool has_hud(const json& m)
{
    if (!m.is_object()) return false;
    if (const auto n = m.find("notices"); n != m.end() && !n->empty()) return true;
    const auto tabs = m.find("tabs");
    if (tabs == m.end()) return false;
    for (auto& tab : *tabs)
        for (auto& it : tab.value("items", json::array())) {
            if (it.value("type", "") == "feature" && it.value("pinned", false)) return true;
            const std::string type = it.value("type", "");
            if ((type == "esp" || type == "radar" || type == "aim") && it.value("on", false)) return true;
        }
    return false;
}

inline bool contains_text(const std::string& hay, const std::string& needle)
{
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
        [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); }) != hay.end();
}

// A text box in the menu's look. True while it changed.
inline bool Rows::search_box(const char* id, const char* hint, std::string& value, const ImRect& r)
{
    char text[121]{};
    std::strncpy(text, value.c_str(), sizeof text - 1);
    text_frame(r);
    const bool changed = ImGui::InputTextWithHint(id, hint, text, sizeof text);
    ImGui::PopStyleVar(2);
    if (changed) value = text;
    return changed;
}

inline std::string piece_name(const json& it)
{
    const std::string title = it.value("title", ""), type = it.value("type", "");
    if (!title.empty()) return title;
    return type == "grid" ? "Items" : type == "spots" ? "Teleport" : type == "esp" ? "ESP" : type == "radar" ? "Radar" : type == "aim" ? "Aim assist"
        : type == "profiles" ? "Profiles" : "";
}

// Every feature whose name matches, and every piece whose name or item list does, from all pages, each once.
inline std::vector<const json*> Rows::found(const json& tabs) const
{
    std::vector<const json*> out;
    std::set<std::string> seen;
    for (auto& tab : tabs)
        for (auto& it : tab.at("items")) {
            const std::string type = it.value("type", "");
            std::string id = it.value("id", "");
            bool match = false;
            if (type == "feature") match = contains_text(it.value("text", ""), search_);
            else if (const std::string name = piece_name(it); !name.empty()) {
                id = type + ":" + it.value("key", "") + id;
                match = contains_text(name, search_);
                if (const auto rows = it.find("rows"); !match && type == "grid" && rows != it.end())
                    match = std::any_of(rows->begin(), rows->end(), [&](const json& r) { return contains_text(r.value("name", ""), search_); });
            }
            if (match && seen.insert(id).second) out.push_back(&it);
        }
    return out;
}

inline void Rows::star(const ImRect& r, bool on, bool is_pin, bool over)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c = r.GetCenter();
    const float a = r.GetWidth() * .45f, t = std::max(1.f, std::round(1.3f * s_));
    const ImU32 ink = col(on ? accent_ : over ? look_.text : look_.dim, on || over ? 1.f : .6f);
    if (is_pin) {
        if (on) dl->AddCircleFilled(ImVec2(c.x, c.y - a * .35f), a * .5f, ink);
        else dl->AddCircle(ImVec2(c.x, c.y - a * .35f), a * .5f, ink, 0, t);
        dl->AddLine(ImVec2(c.x, c.y + a * .15f), ImVec2(c.x, c.y + a), ink, t);
        return;
    }
    ImVec2 p[10];
    for (int i = 0; i < 10; i++) {
        const float angle = -1.5707963f + i * .6283185f, len = i % 2 ? a * .45f : a;
        p[i] = ImVec2(c.x + std::cos(angle) * len, c.y + std::sin(angle) * len);
    }
    if (on)
        for (int i = 0; i < 10; i += 2) dl->AddQuadFilled(c, p[(i + 9) % 10], p[i], p[i + 1], ink);
    else dl->AddPolyline(p, 10, ink, ImDrawFlags_Closed, t);
}

// Does it now, or asks first.
inline void Rows::ask_or(bool ask, const std::string& key, json action)
{
    if (!ask) return act(std::move(action));
    confirm_ = key;
    confirm_action_ = std::move(action);
    confirm_until_ = now_ + 6000;
}

// The line that asks: the question, Yes, Cancel. Returns its height.
inline float Rows::confirm_row(const std::string& key, float left, float right, float y, float control, const char* question)
{
    if (confirm_ != key || now_ > confirm_until_) return 0;
    const float bw = std::round(fs_ * 4);
    const ImRect no(right - bw, y, right, y + control), yes(no.Min.x - gap_ - bw, y, no.Min.x - gap_, y + control);
    write_fit(body_, fs_, ImVec2(left, y + (control - fs_) / 2), yes.Min.x - left - gap_, col(look_.text), question);
    if (button("##yes", yes, "Yes", true)) act(confirm_action_), confirm_.clear();
    mark("confirm:yes");
    if (ask_focus_) focus_ = ImGui::GetID("##no"), ask_focus_ = false;
    if (button("##no", no, "Cancel", false)) confirm_.clear();
    mark("confirm:no");
    return control;
}

// One line, or two broken at a space; the second ends in "..." only when even two are not enough.
inline void Rows::write_two(ImVec2 at, float width, ImU32 color, const std::string& t, bool centered_lines) const
{
    auto put = [&](const std::string& line, float y) {
        const float w = std::min(width, measure(body_, fs_, line).x);
        write_fit(body_, fs_, ImVec2(at.x + (centered_lines ? (width - w) / 2 : 0), y), width, color, line);
    };
    if (measure(body_, fs_, t).x <= width) return put(t, at.y);
    const char* begin = t.c_str();
    const char* end = begin + t.size();
    const char* cut = body_->CalcWordWrapPositionA(fs_ / body_->FontSize, begin, end, width);
    put(std::string(begin, cut), at.y);
    while (cut < end && *cut == ' ') ++cut;
    put(std::string(cut, end), at.y + fs_);
}

// The row every piece starts as: its name, a switch when it has one, and an arrow. A click opens it.
// cy starts inside the row's padding and ends under the line. True while open.
inline bool Rows::fold(const std::string& key, const std::string& name, float x, float& cy, float w, const json* switched, bool forced)
{
    const float left = x + px_, right = x + w - px_, top = cy - py_;
    const float sw = switched ? std::round(fs_ * 2.3f) : 0, sh = std::round(fs_ * 1.3f);
    const float a = std::round(10 * s_), sw_right = right - a - gap_;
    const ImRect line(x, top, switched ? sw_right - sw - gap_ : x + w, cy + control_ + py_);
    bool& open = open_["piece:" + key];
    if (hit("##fold", line) && !forced) open = !open;
    mark("piece:" + key);
    const float hot = ease("fold", ImGui::IsItemHovered() ? 1.f : 0.f);
    const bool shown_open = open || forced;
    if (hot > 0) rect(ImRect(x, top, x + w, line.Max.y), col(look_.row, .045f * hot), rr_);
    arrow(ImVec2(right - a / 2, cy + control_ / 2), shown_open, col(look_.dim));
    write_fit(body_, fs_, ImVec2(left, cy + (control_ - fs_) / 2), (switched ? sw_right - sw : sw_right) - gap_ - left, col(look_.text), name);
    if (switched) {
        const std::string id = switched->value("id", "");
        const bool on = switched->value("on", false);
        const ImRect box(sw_right - sw, std::round(cy + (control_ - sh) / 2), sw_right, std::round(cy + (control_ - sh) / 2) + sh);
        if (hit("##on", box)) act({ { "op", "enabled" }, { "id", id }, { "on", !on } });
        toggle(box, on);
        mark("world:" + id);
    }
    cy += control_;
    return shown_open;
}

inline float Rows::grid(const json& it, float x, float y, float w)
{
    const std::string key = it.value("key", "");
    const float left = x + px_ * 2, right = x + w - px_, inner = right - left;
    const json empty = json::array();
    const json& rows = it.contains("rows") ? it["rows"] : empty;

    // While the search at the top finds items here, the list is open and shows only those.
    std::vector<int> shown;
    const bool searching = !search_.empty();
    if (searching)
        for (int i = 0; i < (int)rows.size(); i++)
            if (contains_text(rows[i].value("name", ""), search_)) shown.push_back(i);
    const bool filtered = !shown.empty(), ok = it.value("available", true);

    float cy = y + py_;
    const bool open = fold("grid:" + key, piece_name(it), x, cy, w, nullptr, filtered);
    if (!ok) cy += gap_ + note("grid:reason:" + key, it.value("reason", "Not available."), ImVec2(x + px_, cy + gap_), w - px_ * 2, col(look_.text));
    if (!open) return cy + py_ - y;
    cy += gap_;

    if (!filtered) {
        const bool own = !searching && rows.size() > 12;
        if (own) {
            search_box("##find", "Search", grid_search_[key], ImRect(left, cy, right, cy + control_));
            mark("grid:search:" + key);
            cy += control_ + gap_;
        }
        const std::string query = own ? grid_search_[key] : std::string();
        for (int i = 0; i < (int)rows.size(); i++)
            if (query.empty() || contains_text(rows[i].value("name", ""), query)) shown.push_back(i);
    }
    if (shown.empty()) {
        const std::string why = !rows.empty() ? "Nothing matches." : it.value("note", "").empty() ? "This list is empty." : it.value("note", "");
        cy += note("grid:note:" + key, why, ImVec2(left, cy), inner, col(look_.dim));
        return cy + py_ - y;
    }

    const auto picked = grid_pick_.find(key);
    const int pick = picked != grid_pick_.end() && picked->second < (int)rows.size() ? picked->second : -1;
    const bool ready = ok && pick >= 0;
    const float use_w = std::round(fs_ * 4);
    auto use = [&](const ImRect& r) {
        ImGui::BeginDisabled(!ready);
        if (button("##grid_run", r, "Use", true)) ask_or(it.value("ask", false), key, { { "op", "grid.run" }, { "item", key }, { "row", pick }, { "name", rows[pick].value("name", "") } });
        mark("grid:run:" + key);
        ImGui::EndDisabled();
    };

    const json source = it.value("source", json::object());
    const bool can_picture = source.contains("icon") || source.value("kind", "") == "objects";
    auto picture_of = [&](int i) -> const Picture* {
        if (!can_picture) return nullptr;
        const std::string icon = self::icon_name(source, rows[i].value("value", json()));
        if (icon.empty()) return nullptr;
        icons_.insert(icon);
        const Picture* pic = atlas.picture(icon);
        if (pic) pictured_.insert(key + source.dump());
        return pic;
    };
    const bool tiles = pictured_.count(key + source.dump()) > 0;

    // Where each line of the list, or each row of tiles, starts. A list line pads its name by gap_,
    // and starts that much early so the names line up with everything else.
    const float lead = tiles ? 0 : gap_, wide = inner + lead;
    const int columns = tiles ? std::max(1, std::min<int>(it.value("columns", 3), (int)(inner / (fs_ * 5.5f)))) : 1;
    const float tw = std::floor((wide - gap_ * (columns - 1)) / columns);
    const float th = std::round(fs_ * 6.2f);
    std::vector<float> top{ 0 };
    if (tiles) {
        for (int n = 0; n < (int)shown.size(); n += columns) top.push_back(top.back() + th + gap_);
    } else {
        // shortcut: every name is measured each frame, cache if thousands of rows ever show up in a profile.
        for (const int i : shown) {
            const float room = wide - gap_ * 2 - (i == pick ? use_w + gap_ : 0);
            const float lines = measure(body_, fs_, rows[i].value("name", "")).x > room ? 2.f : 1.f;
            top.push_back(top.back() + std::max(control_, lines * fs_) + gap_);
        }
    }
    const float full = top.back() - gap_, view = std::min(full, tiles ? (th + gap_) * 2.6f : (control_ + gap_) * 8);
    // The scrollbar sits in the row's padding, so the right edge stays where every other one is.
    const float bar = full > view ? ImGui::GetStyle().ScrollbarSize : 0;
    ImGui::SetCursorScreenPos(ImVec2(left - lead, cy));
    if (ImGui::BeginChild("list", ImVec2(wide + bar, view), 0, ImGuiWindowFlags_NoBackground)) {
        const ImVec2 o = ImGui::GetCursorScreenPos();
        // Only the lines in sight are drawn, so thousands of rows cost nothing to paint.
        const size_t first = std::upper_bound(top.begin(), top.end() - 1, ImGui::GetScrollY()) - top.begin() - 1;
        for (size_t line = first; line + 1 < top.size() && top[line] < ImGui::GetScrollY() + view + gap_; line++) {
            const float ly = o.y + top[line], lh = top[line + 1] - top[line] - gap_;
            for (int c = 0; c < columns && (int)line * columns + c < (int)shown.size(); c++) {
                const int i = shown[line * columns + c];
                const bool on = i == pick;
                const std::string name = rows[i].value("name", "");
                const float lx = o.x + c * (tw + gap_);
                ImRect r(lx, ly, lx + tw, ly + lh);
                const Picture* pic = picture_of(i);
                ImRect click = r;
                if (!tiles && on) click.Max.x -= use_w + gap_;
                ImGui::PushID(i);
                if (hit("##tile", click)) grid_pick_[key] = i;
                const bool hot = ImGui::IsItemHovered();
                if (on) rect(r, col(accent_, .22f), rr_);
                else if (tiles || hot) rect(r, col(look_.row, look_.row_opacity + (hot ? .06f : 0)), rr_);
                if (tiles) {
                    if (pic) {
                        const float side = th - fs_ * 2 - gap_ * 2, k = side / std::max(1.f, (float)std::max(pic->w, pic->h));
                        const ImVec2 at(std::round(lx + (tw - pic->w * k) / 2), std::round(ly + gap_ + (side - pic->h * k) / 2));
                        ImGui::GetWindowDrawList()->AddImage(ImGui::GetIO().Fonts->TexID, at, ImVec2(at.x + pic->w * k, at.y + pic->h * k), pic->uv0, pic->uv1,
                            col(ImVec4(1, 1, 1, 1)));
                    }
                    write_two(ImVec2(lx + gap_, ly + th - fs_ * 2 - gap_ / 2), tw - gap_ * 2, col(look_.text), name, true);
                } else {
                    const float room = tw - gap_ * 2 - (on ? use_w + gap_ : 0);
                    const float tall = measure(body_, fs_, name).x > room ? fs_ * 2 : fs_;
                    write_two(ImVec2(lx + gap_, ly + (lh - tall) / 2), room, col(look_.text), name, false);
                }
                mark("tile:" + std::to_string(i));
                if (!tiles && on) use(ImRect(r.Max.x - use_w, std::round(ly + (lh - control_) / 2), r.Max.x, std::round(ly + (lh - control_) / 2) + control_));
                ImGui::PopID();
            }
        }
        ImGui::SetCursorScreenPos(o);
        ImGui::Dummy(ImVec2(1, top.back() - gap_));
    }
    ImGui::EndChild();
    cy += view;

    if (pick < 0) return cy + py_ - y;
    if (tiles) {
        cy += gap_;
        const std::string name = rows[pick].value("name", "");
        const float room = inner - use_w - gap_, tall = measure(body_, fs_, name).x > room ? fs_ * 2 : fs_, lh = std::max(control_, tall);
        write_two(ImVec2(left, cy + (lh - tall) / 2), room, col(look_.text), name, false);
        use(ImRect(right - use_w, std::round(cy + (lh - control_) / 2), right, std::round(cy + (lh - control_) / 2) + control_));
        cy += lh;
    }
    int n = 0;
    for (auto& in : it.value("inputs", json::array())) {
        cy += gap_;
        input(in, it.value("feature", ""), in.value("index", n++), left, right, cy, control_);
        cy += control_;
    }
    if (const float h = confirm_row(key, left, right, cy + gap_, control_); h > 0) cy += h + gap_;
    return cy + py_ - y;
}

// A saved spot or profile: its name and its button. The x shows under the mouse or the ring, and asks first.
inline void Rows::saved_line(const std::string& key, const std::string& name, const char* label, const json& go, json remove,
    const std::string& mark_go, const std::string& mark_remove, float left, float right, float y)
{
    if (confirm_ == key && now_ <= confirm_until_) {
        confirm_row(key, left, right, y, control_, "Remove?");
        return;
    }
    const float bw = std::round(fs_ * 4);
    const size_t first = items_.size();
    const ImRect at(right - bw, y, right, y + control_), cross(at.Min.x - gap_ - control_, y, at.Min.x - gap_, y + control_);
    if (button("##go", at, label, false)) act(go);
    mark(mark_go);
    if (hit("##remove", cross)) ask_or(true, key, std::move(remove)), ask_focus_ = ring_;
    mark(mark_remove);
    if (under(first, ImRect(left, y, right, y + control_))) {
        const ImVec2 c = cross.GetCenter();
        const float a = 4 * s_, t = std::max(1.f, 1.5f * s_);
        const ImU32 ink = col(ImGui::IsItemHovered() ? look_.text : look_.dim);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x - a, c.y - a), ImVec2(c.x + a, c.y + a), ink, t);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x - a, c.y + a), ImVec2(c.x + a, c.y - a), ink, t);
    }
    write_fit(body_, fs_, ImVec2(left, y + (control_ - fs_) / 2), cross.Min.x - gap_ - left, col(look_.text), name);
}

inline float Rows::spots(const json& it, float x, float y, float w)
{
    const float left = x + px_ * 2, right = x + w - px_;
    const bool ok = it.value("available", true);
    float cy = y + py_;
    const bool open = fold("spots", piece_name(it), x, cy, w);
    if (!ok) cy += gap_ + note("spot:reason", it.value("reason", "Not available."), ImVec2(x + px_, cy + gap_), w - px_ * 2, col(look_.text));
    if (!open) return cy + py_ - y;
    ImGui::BeginDisabled(!ok);
    off_ = ok ? 1.f : .55f;
    cy += gap_;
    const float save_w = std::round(measure(body_, fs_, "Save this spot").x + px_ * 2);
    if (button("##save", ImRect(left, cy, left + save_w, cy + control_), "Save this spot", true)) act({ { "op", "spot.add" } });
    mark("spot:save");
    if (it.value("back", false)) {
        const ImRect back(left + save_w + gap_, cy, std::min(right, left + save_w + gap_ + std::round(measure(body_, fs_, "Go back").x + px_ * 2)), cy + control_);
        if (button("##back", back, "Go back", false)) act({ { "op", "spot.back" } });
        mark("spot:back");
    }
    cy += control_;
    for (auto& s : it.value("spots", json::array())) {
        cy += gap_;
        const int index = s.value("index", 0);
        const std::string map = s.value("map", ""), n = std::to_string(index);
        const std::string name = map.empty() ? s.value("name", "") : s.value("name", "") + "  (" + map + ")";
        ImGui::PushID(index);
        saved_line("spot:" + n + ":" + name, name, "Go", { { "op", "spot.go" }, { "index", index } }, { { "op", "spot.remove" }, { "index", index } },
            "spot:go:" + n, "spot:remove:" + n, left, right, cy);
        ImGui::PopID();
        cy += control_;
    }
    ImGui::EndDisabled();
    off_ = 1;
    return cy + py_ - y;
}

// ESP, radar or aim: a switch, and behind the arrow how far it reaches.
inline float Rows::world_row(const json& it, float x, float y, float w)
{
    const std::string id = it.value("id", ""), type = it.value("type", "");
    const float left = x + px_ * 2, right = x + w - px_;
    const bool ok = it.value("available", true);
    ImGui::PushID(("w" + id).c_str());
    off_ = ok ? 1.f : .55f;
    ImGui::BeginDisabled(!ok);
    float cy = y + py_;
    const bool open = fold(id, piece_name(it), x, cy, w, &it);
    const float label = std::round(fs_ * 5);
    if (open && (type != "radar" || it.contains("range"))) {
        cy += gap_;
        write_fit(body_, fs_, ImVec2(left, cy + (control_ - fs_) / 2), label, col(look_.dim), "Range");
        const json v = shown(id, -1, it.value("range", json(100)));
        slider(id, ImRect(left + label + gap_, cy, right, cy + control_), real(v), 5, std::max(500.0, it.value("range", 100.0)), 1, " m");
        cy += control_;
    }
    if (const std::string key = it.value("key", ""); open && type == "aim" && !key.empty()) {
        cy += gap_;
        const float h = std::round(key_size_ + 6 * s_);
        write_fit(body_, fs_, ImVec2(left, cy + (control_ - fs_) / 2), label, col(look_.dim), "Key");
        key_cap(ImVec2(right - key_cap_width(key, h), std::round(cy + (control_ - h) / 2)), key, h);
        cy += control_;
    }
    ImGui::EndDisabled();
    off_ = 1;
    if (!ok) cy += gap_ + note("world:reason:" + id, it.value("reason", "Not available."), ImVec2(x + px_, cy + gap_), w - px_ * 2, col(look_.text));
    ImGui::PopID();
    return cy + py_ - y;
}

inline float Rows::profiles(const json& it, float x, float y, float w)
{
    const float left = x + px_ * 2, right = x + w - px_, inner = right - left;
    float cy = y + py_;
    if (!fold("profiles", "Profiles", x, cy, w)) return cy + py_ - y;
    cy += gap_;
    const float save_w = std::round(fs_ * 4);
    search_box("##profile", "Name for these settings", profile_name_, ImRect(left, cy, right - save_w - gap_, cy + control_));
    mark("profile:name");
    ImGui::BeginDisabled(profile_name_.empty());
    off_ = profile_name_.empty() ? .55f : 1.f;
    if (button("##psave", ImRect(right - save_w, cy, right, cy + control_), "Save", true)) act({ { "op", "profile.save" }, { "name", profile_name_ } }), profile_name_.clear();
    mark("profile:save");
    ImGui::EndDisabled();
    off_ = 1;
    cy += control_;
    int i = 0;
    for (auto& n : it.value("names", json::array())) {
        const std::string name = n.is_string() ? n.get<std::string>() : "";
        cy += gap_;
        ImGui::PushID(i);
        saved_line("profile:" + name, name, "Load", { { "op", "profile.load" }, { "name", name } }, { { "op", "profile.remove" }, { "name", name } },
            "profile:load:" + std::to_string(i), "profile:remove:" + std::to_string(i), left, right, cy);
        ImGui::PopID();
        cy += control_;
        i++;
    }
    cy += gap_;
    const float sw = std::round(fs_ * 2.3f), sh = std::round(fs_ * 1.3f);
    const ImRect box(right - sw, std::round(cy + (control_ - sh) / 2), right, std::round(cy + (control_ - sh) / 2) + sh);
    write_fit(body_, fs_, ImVec2(left, cy + (control_ - fs_) / 2), inner - sw - gap_, col(look_.text), "Notifications");
    const bool on = it.value("notifications", true);
    if (hit("##notify", box)) act({ { "op", "notifications" }, { "on", !on } });
    toggle(box, on);
    mark("notifications");
    return cy + control_ + py_ - y;
}

// What stays on screen with the menu closed: ESP and radar, the pinned rows and notifications.
inline void Rows::hud(const json& m, bool menu_open, ULONGLONG now)
{
    if (!m.is_object()) return;
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    self::set_screen(screen.x, screen.y);
    now_ = now;
    read_look(m.value("look", json()));
    metrics(m, screen);
    fade_ = off_ = 1;

    WorldPaint p;
    p.dl = ImGui::GetBackgroundDrawList();
    p.font = small_;
    p.size = small_size_;
    p.s = s_;
    p.rounding = rr_;
    p.back = col(look_.color, .75f);
    p.line = col(look_.line);
    p.text = col(look_.text);
    p.accent = col(accent_);
    p.probe = probe;
    draw_world(p, m, screen);
    script::paint_shapes(ImGui::GetBackgroundDrawList());

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float pad = std::round(8 * s_), edge = std::round(16 * s_), line = std::round(fs_ * 1.5f), width = std::round(fs_ * 15);
    auto box = [&](ImVec2 at, ImVec2 size, ImU32 stripe) {
        const ImVec2 end(at.x + size.x, at.y + size.y);
        dl->AddRectFilled(at, end, col(look_.color, .92f), rr_);
        dl->AddRect(at, end, col(look_.line), rr_);
        dl->AddRectFilled(ImVec2(at.x, at.y + rr_), ImVec2(at.x + std::max(2.f, 3 * s_), end.y - rr_), stripe);
    };
    auto fit = [&](ImVec2 at, float room, ImU32 color, std::string t) {
        if (measure(body_, fs_, t).x > room) {
            while (!t.empty() && measure(body_, fs_, t + "...").x > room) {
                while (!t.empty() && (t.back() & 0xC0) == 0x80) t.pop_back();
                if (!t.empty()) t.pop_back();
            }
            t += "...";
        }
        dl->AddText(body_, fs_, ImVec2(std::round(at.x), std::round(at.y)), color, t.c_str());
    };

    if (!menu_open) {
        std::vector<const json*> pinned;
        std::set<std::string> seen;
        const auto tabs = m.find("tabs");
        if (tabs != m.end())
            for (auto& tab : *tabs)
                for (auto& it : tab.at("items"))
                    if (it.value("type", "") == "feature" && it.value("pinned", false) && seen.insert(it.value("id", "")).second) pinned.push_back(&it);
        if (!pinned.empty()) {
            const ImVec2 at(edge, std::round(screen.y * .25f));
            box(at, ImVec2(width, pinned.size() * line + pad * 2), col(accent_));
            float y = at.y + pad;
            for (const json* it : pinned) {
                const bool action = it->value("button", false), on = it->value("enabled", false);
                std::string end = it->value("hotkey", "");
                if (!action) end += (end.empty() ? "" : "  ") + std::string(on ? "On" : "Off");
                const float ew = measure(body_, fs_, end).x;
                fit(ImVec2(at.x + pad * 1.5f, y), width - ew - pad * 4, col(look_.text), it->value("text", ""));
                dl->AddText(body_, fs_, ImVec2(at.x + width - pad - ew, y), col(on ? accent_ : look_.dim), end.c_str());
                mark("quick:" + it->value("id", ""));
                y += line;
            }
        }
    }

    float y = screen.y - edge;
    const json notices = m.value("notices", json::array());
    for (auto it = notices.rbegin(); it != notices.rend(); ++it) {
        const std::string text = it->value("text", ""), kind = it->value("kind", "");
        const float w = std::min(width * 1.4f, measure(body_, fs_, text).x + pad * 3), h = fs_ + pad * 2;
        y -= h;
        const ImVec2 at(screen.x - edge - w, y);
        box(at, ImVec2(w, h), col(kind == "bad" ? ImVec4(.97f, .32f, .29f, 1) : kind == "good" ? ImVec4(.25f, .72f, .31f, 1) : accent_));
        fit(ImVec2(at.x + pad * 1.5f, at.y + pad), w - pad * 2.5f, col(look_.text), text);
        mark("notice");
        y -= pad;
    }
}

}
