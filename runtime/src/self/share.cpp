// Sharing menus: a .seermenu file (or the pack of an exported DLL) holds the menu, the
// features its pages show and the offsets those use. Opening one is all or nothing, every
// feature arrives off, and it can be undone until the next open or restart.
// The pack is somebody else's file, so nothing in it is trusted to have the right type.
#include "self/look.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "features/hotkey.hpp"
#include "loathe/features.hpp"
#include "loathe/files.hpp"
#include "loathe/game.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/script.hpp"
#include "loathe/settings.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>

namespace loathe::self {
namespace {

constexpr size_t kMaxFeatures = 500, kMaxPages = 12;
const char* kDamaged = "This menu file is damaged.";

struct Undo
{
    std::string title;
    json before, after;                 // layouts
    std::map<std::string, json> added;  // feature id -> definition as it arrived
    json offsets = json::object();      // entries the open added
    std::vector<std::string> files;     // pictures and fonts uploaded for it
};
std::mutex g_mutex;  // one open, share or undo at a time
std::optional<Undo> g_undo;

std::string text(const json& o, const char* k)
{
    return o.is_object() && o.contains(k) && o[k].is_string() ? o[k].get<std::string>() : std::string();
}
const json& child(const json& o, const char* k)
{
    static const json empty;
    return o.is_object() && o.contains(k) ? o[k] : empty;
}
json without(json o, std::initializer_list<const char*> keys)
{
    for (auto* k : keys) o.erase(k);
    return o;
}

void need_game()
{
    if (detail::player()) throw std::runtime_error("An exported menu cannot be changed or shared.");
    if (!current_game()) throw std::runtime_error("Seer could not tell which game this is, so it cannot share or open menus here.");
}

// ---------- offsets ----------
// A name in one section. "" is a code target or an RVA, which share their names.
using Ref = std::pair<std::string, std::string>;

// The name a feature's target gets its address by. Empty when it uses none.
Ref ref_of(const json& feature)
{
    const json& t = child(feature, "target");
    const std::string engine = text(t, "engine");
    if (engine.empty() || engine == "native")
        return { "", !t.contains("type") || text(t, "type") == "target" ? text(t, "name") : "" };
    return { engine, text(t, "binding") };
}

std::pair<const json*, const char*> find(const json& doc, const Ref& r)
{
    const auto& [section, name] = r;
    if (section.empty()) {
        if (const json& e = child(child(doc, "rvas"), name.c_str()); e.is_object()) return { &e, "rvas" };
        if (const json& list = child(doc, "targets"); list.is_array())
            for (auto& t : list)
                if (text(t, "name") == name) return { &t, "targets" };
        return { nullptr, "" };
    }
    if (section != "unity" && section != "dotnet" && section != "unreal" && section != "godot") return { nullptr, "" };
    const json& all = section == "unreal" ? child(child(doc, "unreal"), "bindings") : child(doc, section.c_str());
    const json& e = child(all, name.c_str());
    return { e.is_object() ? &e : nullptr, "" };
}

void put(json& doc, const Ref& r, const std::string& kind, const json& entry)
{
    if (kind == "targets") doc["targets"].push_back(entry);
    else if (kind == "rvas") doc["rvas"][r.second] = entry;
    else if (r.first == "unreal") doc["unreal"]["bindings"][r.second] = entry;
    else doc[r.first][r.second] = entry;
}

// Every place an entry names another one: an anchor of kind "target", or an RVA's "from".
template <class F> void each_dep(json& entry, F&& visit)
{
    if (!entry.is_object()) return;
    if (entry.contains("from") && entry["from"].is_string()) visit(entry["from"]);
    if (entry.contains("anchors") && entry["anchors"].is_array())
        for (auto& a : entry["anchors"])
            if (text(a, "kind") == "target" && a.contains("name") && a["name"].is_string()) visit(a["name"]);
}

// Engines that need more than bindings, for example Unreal's GObjects.
bool engine_level(const std::string& engine) { return engine == "unreal" || engine == "godot"; }

// The entries of doc that these features use, in the shape of doc.
json used_offsets(const json& doc, const json& features)
{
    json out = json::object();
    for (const char* k : { "version", "game", "game_build" })
        if (doc.contains(k)) out[k] = doc[k];
    std::vector<Ref> todo;
    std::set<std::string> engines;
    for (auto& f : features) {
        todo.push_back(ref_of(f));
        if (engine_level(todo.back().first)) engines.insert(todo.back().first);
    }
    auto follow = [&](json entry) { each_dep(entry, [&](json& name) { todo.push_back({ "", name.get<std::string>() }); }); };
    for (auto& engine : engines)
        if (const json& all = child(doc, engine.c_str()); all.is_object())
            for (auto& [k, v] : all.items())
                if (k != "bindings") out[engine][k] = v, follow(v);
    std::set<Ref> seen;
    for (size_t i = 0; i < todo.size(); i++) {
        const Ref r = todo[i];
        if (r.second.empty() || !seen.insert(r).second) continue;
        if (auto [entry, kind] = find(doc, r); entry) {
            put(out, r, kind, *entry);
            follow(*entry);
        }
    }
    return out;
}

// What opening a pack would add to my offsets. Mine never change: a different entry
// under a name I have gets a new name, and whatever referred to it follows.
struct Offsets
{
    const json& theirs;
    json merged;  // mine, plus what is added
    json add = json::object();
    std::map<Ref, std::string> names;
    std::set<Ref> visiting;
    int renamed = 0;
    std::vector<std::string> problems;

    static json plain(const json& e) { return without(e, { "seen", "name" }); }

    void rewrite(json& entry, int depth)
    {
        each_dep(entry, [&](json& name) { name = place({ "", name.get<std::string>() }, depth + 1); });
    }

    // Returns the name the entry has here.
    std::string place(const Ref& r, int depth = 0)
    {
        if (auto it = names.find(r); it != names.end()) return it->second;
        // A circle or a very long chain keeps its names: it could not resolve anyway.
        if (r.second.empty() || depth > 16 || visiting.count(r)) return r.second;
        auto [entry, kind] = find(theirs, r);
        if (!entry) return r.second;
        const bool code = std::string(kind) == "targets";
        std::string why;
        if (r.second.size() > 120 || entry->dump().size() > 16384 || (code && (!detail::valid_offset_target(*entry, why) || (*entry)["anchors"].size() > 32))) {
            problems.push_back(std::format("The offset {} in this menu is not valid.", util::cut(r.second, 60)));
            return names[r] = r.second;
        }
        visiting.insert(r);
        json copy = *entry;
        rewrite(copy, depth);
        visiting.erase(r);
        std::string name = r.second;
        for (int n = 2;; n++) {
            const json* mine = find(merged, { r.first, name }).first;
            if (!mine) {
                if (code) copy["name"] = name;
                put(merged, { r.first, name }, kind, copy);
                put(add, { r.first, name }, kind, copy);
                break;
            }
            if (plain(*mine) == plain(copy)) break;
            name = std::format("{}-{}", r.second, n);
        }
        if (name != r.second) renamed++;
        return names[r] = name;
    }

    void engine_entries(const std::string& engine)
    {
        const json& all = child(theirs, engine.c_str());
        if (!all.is_object()) return;
        for (auto& [k, v] : all.items()) {
            if (k == "bindings" || child(merged, engine.c_str()).contains(k) || v.dump().size() > 16384) continue;
            json copy = v;
            rewrite(copy, 0);
            merged[engine][k] = copy;
            add[engine][k] = copy;
        }
    }
};

// ---------- features ----------

std::string feature_problem(const json& f)
{
    std::string why;
    if (!detail::valid_feature(f, why)) return why;
    if (f.dump().size() > 32768) return "it is too large";
    const json& t = f["target"];
    for (const char* k : { "engine", "type", "name", "binding", "address", "module", "rva" })
        if (t.contains(k) && !t[k].is_string()) return "its target is not valid";
    if (const std::string engine = text(t, "engine"); (engine.empty() || engine == "native") && text(t, "type") == "address")
        return "it uses a memory address that only worked on its maker's PC";
    if (t.contains("offsets")) {
        const json& o = t["offsets"];
        if (!o.is_array() || o.size() > 32 || !std::all_of(o.begin(), o.end(), [](const json& v) { return v.is_string() || v.is_number_integer(); }))
            return "its target is not valid";
    }
    if (f.contains("args") && (!f["args"].is_array() || f["args"].size() > 16)) return "args must be a list of up to 16 values";
    return "";
}

// Two features that do the same thing, whatever they are called.
json identity(json f)
{
    for (const char* k : { "id", "hotkey", "enabled", "name", "group", "description", "available", "reason", "defaults" }) f.erase(k);
    if (f.contains("target") && f["target"].is_object()) f["target"].erase("_seerOwner");
    return f;
}

// One spelling per key, or "" when it is not a key.
std::string key_of(const std::string& hotkey_text)
{
    if (hotkey_text.size() > 40) return "";
    const auto k = hotkey::parse(hotkey_text);
    return k.valid() ? hotkey::format(k) : "";
}

// ---------- reading a pack ----------

struct Incoming
{
    std::string old_id, name, problem;
    std::string have;   // the id of the same feature of mine
    std::string taken;  // the hotkey that cannot be kept
    json def;           // ready to add
};

struct Review
{
    Offsets offsets;
    json layout;         // theirs, cleaned
    json mine;           // my layout now
    json mine_features;  // features::list_json()
    std::vector<Incoming> features;
    bool same_game = false;
    std::string menu_hotkey;  // the menu's own key if theirs replaces mine
    std::vector<std::string> problems;
};

Review review(const json& pack)
{
    need_game();
    if (!pack.is_object() || !pack.contains("format") || !pack["format"].is_number()) throw std::runtime_error("That is not a Seer menu.");
    if (pack["format"].get<double>() > 1) throw std::runtime_error("This menu was made with a newer Seer. Update Seer to open it.");
    if (pack["format"] != 1 || (pack.contains("kind") && pack["kind"] != "menu")) throw std::runtime_error("That is not a Seer menu.");
    const json &game = child(pack, "game"), &list = child(pack, "features");
    if (text(game, "id").empty() || !child(pack, "menu").is_object() || !list.is_array()) throw std::runtime_error(kDamaged);
    if (list.size() > kMaxFeatures) throw std::runtime_error("This menu has more than 500 features. Seer cannot open it.");

    static const json no_offsets = json::object();
    const json& theirs = child(pack, "offsets");
    Review r{ { theirs.is_object() ? theirs : no_offsets, targets::document() } };
    r.layout = clean_menu(pack["menu"], &r.problems);
    r.mine = menu::layout();
    r.mine_features = features::list_json();

    r.same_game = text(game, "id") == current_game()->id;
    if (const json& exes = child(game, "exes"); exes.is_array())
        for (auto& e : exes) r.same_game = r.same_game || (e.is_string() && util::iequals(e.get<std::string>(), paths::exe_name()));

    // Engine-wide entries from another version could stop Seer from reading this game.
    const bool same_build = r.same_game && text(game, "build") == detail::game_build();
    const auto s = settings::get();
    std::set<std::string> taken;
    for (auto& k : { s.key_dashboard, s.key_repair, s.key_hint }) taken.insert(key_of(k));
    for (auto& f : r.mine_features) taken.insert(key_of(text(f, "hotkey")));
    taken.erase("");
    r.menu_hotkey = text(r.layout, "hotkey");
    if (taken.count(key_of(r.menu_hotkey))) r.menu_hotkey = text(r.mine, "hotkey");
    taken.insert(key_of(text(r.mine, "hotkey")));

    std::set<std::string> ids;
    for (auto& f : list) {
        Incoming in;
        in.old_id = text(f, "id");
        in.name = util::cut(text(f, "name"), 80);
        if (in.name.empty()) in.name = "?";
        in.problem = feature_problem(f);
        if (!in.old_id.empty() && !ids.insert(in.old_id).second)
            r.problems.push_back(std::format("Two features in this menu share the id {}.", util::cut(in.old_id, 60)));
        if (in.problem.empty()) {
            in.def = without(f, { "id", "enabled", "available", "reason", "defaults" });
            in.def["target"].erase("_seerOwner");
            if (r.same_game) {
                const Ref ref = ref_of(in.def);
                if (engine_level(ref.first) && same_build) r.offsets.engine_entries(ref.first);
                if (!ref.second.empty()) in.def["target"][ref.first.empty() ? "name" : "binding"] = r.offsets.place(ref);
                const json same = identity(in.def);
                for (auto& mine : r.mine_features)
                    if (identity(mine) == same) {
                        in.have = text(mine, "id");
                        break;
                    }
            }
            if (const std::string wanted = text(in.def, "hotkey"); in.have.empty() && !wanted.empty()) {
                const std::string key = key_of(wanted);
                if (key.empty() || !taken.insert(key).second) {
                    in.taken = util::cut(wanted, 40);
                    in.def["hotkey"] = "";
                }
            }
        }
        r.features.push_back(std::move(in));
    }
    r.problems.insert(r.problems.end(), r.offsets.problems.begin(), r.offsets.problems.end());
    return r;
}

// ---------- building the new layout ----------

// Their pages with my ids. "All features" becomes their own list, so it cannot pull mine in.
json their_pages(const json& layout, const std::map<std::string, std::string>& ids, const std::vector<std::pair<std::string, std::string>>& all, bool expand)
{
    json pages = json::array();
    for (auto tab : layout["tabs"]) {
        json items = json::array();
        for (auto& it : tab["items"]) {
            const std::string type = it["type"];
            if (type == "feature") {
                auto to = ids.find(it.value("id", ""));
                if (to == ids.end()) continue;  // skipped, or not in the pack: one of mine must not fill in
                json item = it;
                item["id"] = to->second;
                items.push_back(item);
            } else if (type == "grid") {
                auto to = ids.find(it.value("feature", ""));
                if (to == ids.end()) continue;
                json item = it;
                item["feature"] = to->second;
                items.push_back(item);
            } else if (type == "all-features" && expand) {
                std::vector<std::string> groups{ "" };
                for (auto& [id, group] : all)
                    if (std::find(groups.begin(), groups.end(), group) == groups.end()) groups.push_back(group);
                for (auto& group : groups) {
                    if (!group.empty()) items.push_back({ { "type", "header" }, { "text", group } });
                    for (auto& [id, g] : all)
                        if (g == group) items.push_back({ { "type", "feature" }, { "id", id } });
                }
            } else {
                items.push_back(it);
            }
        }
        tab["items"] = items;
        pages.push_back(tab);
    }
    return pages;
}

// Names inside the pack become the names the dashboard saved the files under.
void remap_files(json& look, json& tabs, const json& files, bool same_game)
{
    auto to = [&](const std::string& name) {
        const std::string now = name.empty() ? "" : text(files, name.c_str());
        return !now.empty() && !file_bytes(now).empty() ? now : std::string();
    };
    look["logo"] = to(text(look, "logo"));
    look["background"]["image"] = to(text(look["background"], "image"));
    json& font = look["font"];
    const std::string kind = text(font, "kind"), name = kind == "file" ? to(text(font, "name")) : text(font, "name");
    // A font inside their game's folder is not in another game.
    if ((kind == "file" && name.empty()) || (kind == "game" && !same_game)) font["kind"] = "system", font["name"] = "Segoe UI";
    else font["name"] = name;
    for (auto& tab : tabs)
        if (const std::string icon = text(tab, "icon"); icon.starts_with("file:")) {
            const std::string now = to(icon.substr(5));
            tab["icon"] = now.empty() ? "" : "file:" + now;
        }
}

json built_from(const json& mine, const json& theirs)
{
    json out = json::array();
    auto add = [&](const json& f) {
        if (std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
    };
    for (auto* list : { &child(mine, "from"), &child(theirs, "from") })
        if (list->is_array())
            for (auto& f : *list) add(f);
    add({ { "title", text(theirs, "title") }, { "by", text(theirs, "by") } });
    while (out.size() > 8) out.erase(out.begin());
    return out;
}

std::optional<std::string> snapshot(const char* file) { return files::read(paths::file(file)); }
// Puts a file back byte for byte after a failed open.
void restore(const char* file, const std::optional<std::string>& bytes)
{
    std::error_code ec;
    if (bytes) files::write_atomic(paths::file(file), *bytes);
    else std::filesystem::remove(paths::file(file), ec);
}

template <class F> json readable(F&& run)
{
    std::lock_guard lock(g_mutex);
    try {
        return run();
    } catch (const json::exception&) {
        throw std::runtime_error(kDamaged);
    }
}

}

json share_get(const json& args)
{
    return readable([&] {
        need_game();
        json layout = menu::layout();
        layout["by"] = util::cut(text(args, "by"), 40);
        layout["note"] = util::cut(text(args, "note"), 300);
        layout = clean_menu(layout, nullptr);
        menu_store(layout);

        std::set<std::string> shown;
        bool all = false;
        for (auto& tab : layout["tabs"])
            for (auto& it : tab["items"]) {
                all = all || it["type"] == "all-features";
                if (it["type"] == "feature") shown.insert(it.value("id", ""));
                if (it["type"] == "grid") shown.insert(it.value("feature", ""));
            }
        json feats = json::array();
        for (auto& f : detail::portable_features())
            if (all || shown.count(text(f, "id"))) feats.push_back(without(f, { "enabled", "available", "reason" }));

        json pack = detail::make_pack(without(layout, { "enabled", "renderer" }), feats, used_offsets(targets::document(), feats));
        pack["kind"] = "menu";
        json names = json::array();
        for (auto& name : files_used(layout))
            if (!file_bytes(name).empty()) names.push_back(name);
        return json{ { "pack", pack }, { "files", names } };
    });
}

json share_check(const json& args)
{
    return readable([&] {
        const json& pack = child(args, "pack");
        const Review r = review(pack);
        const json& game = child(pack, "game");
        const json base = clean_menu(json::object(), nullptr);
        json feats = json::array();
        for (auto& in : r.features) {
            const json f = in.problem.empty() ? in.def : json::object();
            feats.push_back({ { "name", in.name }, { "group", text(f, "group") }, { "kind", text(f, "kind") },
                              { "valueType", f.contains("value_type") ? text(f, "value_type") : "float" },
                              { "hotkey", in.taken.empty() ? text(f, "hotkey") : in.taken }, { "hotkeyTaken", !in.taken.empty() },
                              { "have", !in.have.empty() }, { "code", text(f, "kind") == "patch" || text(f, "kind") == "call" },
                              { "problem", in.problem } });
        }
        json pages = json::array();
        for (auto& t : r.layout["tabs"]) pages.push_back(t["name"]);
        const json& from = child(r.layout, "from");
        json out{ { "title", r.layout["title"] }, { "by", text(r.layout, "by") }, { "note", text(r.layout, "note") },
                     { "from", from.is_array() ? from : json::array() }, { "made", util::cut(text(pack, "made"), 40) }, { "seer", util::cut(text(pack, "seer"), 40) },
                     { "game", { { "display", util::cut(text(game, "display"), 80) }, { "build", util::cut(text(game, "build"), 80) } } },
                     { "sameGame", r.same_game }, { "sameBuild", r.same_game && text(game, "build") == detail::game_build() },
                     { "thisGame", current_game()->display }, { "thisBuild", detail::game_build() },
                     { "features", feats }, { "pages", pages },
                     { "room", r.mine["tabs"].size() + r.layout["tabs"].size() <= kMaxPages },
                     { "hasLook", r.layout["look"] != base["look"] || r.layout["accent"] != base["accent"] || r.layout["width"] != base["width"] },
                     { "problems", r.problems } };
        // Shown in full before the player adds the menu. They arrive turned off.
        if (json scripts = script::in_layout(r.layout); !scripts.empty()) out["scripts"] = std::move(scripts);
        return out;
    });
}

json share_open(const json& args)
{
    return readable([&] {
        const std::string mode = text(args, "mode");
        if (mode != "add" && mode != "replace" && mode != "look") throw std::runtime_error("Choose how to open the menu.");
        const Review r = review(child(args, "pack"));
        const bool look_only = mode == "look";
        const bool look = look_only || (child(args, "look").is_boolean() && child(args, "look").get<bool>());
        if (!r.same_game && !look_only) throw std::runtime_error("This menu was made for another game. You can only use its look.");
        if (mode == "add" && r.mine["tabs"].size() + r.layout["tabs"].size() > kMaxPages)
            throw std::runtime_error("That would make more than 12 pages. Remove some of your pages, or replace your menu.");

        std::vector<json> defs;
        json skipped = json::array(), cleared = json::array(), offsets = json::object();
        int reused = 0;
        if (!look_only) {
            offsets = r.offsets.add;
            for (auto& in : r.features) {
                if (!in.problem.empty()) skipped.push_back({ { "name", in.name }, { "why", in.problem } });
                else if (!in.have.empty()) reused++;
                else {
                    defs.push_back(in.def);
                    if (!in.taken.empty()) cleared.push_back({ { "name", in.name }, { "hotkey", in.taken } });
                    // The menu's own key can differ between adding and replacing.
                    else if (const std::string key = key_of(text(in.def, "hotkey")); mode == "replace" && !key.empty() && key == key_of(r.menu_hotkey)) {
                        cleared.push_back({ { "name", in.name }, { "hotkey", text(in.def, "hotkey") } });
                        defs.back()["hotkey"] = "";
                    }
                }
            }
        }

        const auto old_offsets = snapshot("mod_offsets.json"), old_features = snapshot("mod_features.json");
        std::vector<std::string> ids;
        detail::add_offsets(offsets);
        json d = r.mine;
        try {
            if (!defs.empty()) ids = detail::add_features(defs);

            std::map<std::string, std::string> new_ids;                // theirs -> here
            std::vector<std::pair<std::string, std::string>> all;      // id, group
            size_t next = 0;
            for (auto& in : r.features) {
                if (look_only || !in.problem.empty()) continue;
                const std::string id = in.have.empty() ? ids[next++] : in.have;
                if (!in.old_id.empty()) new_ids.emplace(in.old_id, id);
                if (std::none_of(all.begin(), all.end(), [&](auto& a) { return a.first == id; })) all.push_back({ id, text(in.def, "group") });
            }

            json their_look = r.layout["look"];
            json pages = look_only ? json::array() : their_pages(r.layout, new_ids, all, mode == "add" || !r.mine_features.empty());
            remap_files(their_look, pages, child(args, "files"), r.same_game);
            if (mode == "replace") {
                d = r.layout;
                d["enabled"] = r.mine["enabled"];
                d["renderer"] = r.mine["renderer"];
                d["hotkey"] = r.menu_hotkey;
                d["tabs"] = pages;
                if (!look)
                    for (const char* k : { "look", "accent", "width" }) d[k] = r.mine[k];
            } else {
                for (auto tab : pages) {
                    auto used = [&](const json& name) {
                        return std::any_of(d["tabs"].begin(), d["tabs"].end(), [&](const json& t) { return t["name"] == name; });
                    };
                    const std::string name = tab["name"];
                    for (int n = 2; used(tab["name"]); n++) tab["name"] = std::format("{} {}", util::cut(name, 36), n);
                    d["tabs"].push_back(tab);
                }
            }
            if (look) {
                d["look"] = their_look;
                d["accent"] = r.layout["accent"];
                d["width"] = r.layout["width"];
            }
            d["from"] = built_from(mode == "replace" ? json::object() : r.mine, r.layout);
            d = clean_menu(d, nullptr);
            menu_store(d);
        } catch (...) {
            try {
                if (!ids.empty()) detail::remove_features(ids);
                restore("mod_features.json", old_features);
                if (!offsets.empty()) {
                    detail::remove_offsets(offsets);
                    restore("mod_offsets.json", old_offsets);
                }
            } catch (const std::exception& e) {
                log::warn("Share", "Could not put everything back: {}", e.what());
            }
            throw;
        }
        menu_repick();

        Undo u;
        u.title = r.layout["title"];
        u.before = r.mine;
        u.after = d;
        u.offsets = offsets;
        for (auto& f : features::list_json())
            if (std::find(ids.begin(), ids.end(), text(f, "id")) != ids.end()) u.added[text(f, "id")] = without(f, { "enabled", "available", "reason" });
        // Only files that this open really uploaded, never one of mine.
        const json &files = child(args, "files"), &added = child(args, "added");
        if (files.is_object() && added.is_array())
            for (auto& name : added)
                if (name.is_string() && std::any_of(files.begin(), files.end(), [&](const json& v) { return v == name; })) u.files.push_back(name);
        g_undo = std::move(u);
        log::info("Share", "Opened the menu \"{}\": {} features added", g_undo->title, ids.size());
        return json{ { "layout", d }, { "ids", ids }, { "reused", reused }, { "skipped", skipped }, { "clearedHotkeys", cleared },
                     { "renamedOffsets", look_only ? 0 : r.offsets.renamed } };
    });
}

json share_undo()
{
    return readable([&] {
        need_game();
        if (!g_undo) throw std::runtime_error("There is nothing to undo.");
        const Undo& u = *g_undo;
        // Added features that are still here. One the user deleted is gone already,
        // and a new one that took its id is the user's own.
        std::vector<std::string> ids;
        for (auto& [id, def] : u.added)
            if (detail::opened_feature(id)) ids.push_back(id);
        detail::turn_off_features(ids);  // throws before anything is taken out

        const json now = menu::layout();
        json d = u.before;
        d["enabled"] = now["enabled"];
        d["renderer"] = now["renderer"];
        menu_store(d);
        try {
            detail::remove_features(ids);
        } catch (...) {
            menu_store(now);
            throw;
        }
        menu_repick();

        // An offset that another feature uses by now stays.
        const json used = used_offsets(targets::document(), features::list_json());
        json drop = json::object();
        for (auto& [section, v] : u.offsets.items()) {
            if (section == "targets") {
                for (auto& t : v)
                    if (!find(used, { "", text(t, "name") }).first) drop[section].push_back(t);
                continue;
            }
            for (auto& [name, e] : v.items()) {
                if (section == "unreal" && name == "bindings") {
                    for (auto& [n, b] : e.items())
                        if (!find(used, { section, n }).first) drop[section][name][n] = b;
                } else if (!child(used, section.c_str()).contains(name)) {
                    drop[section][name] = e;
                }
            }
        }
        try {
            detail::remove_offsets(drop);
        } catch (const std::exception& e) {
            log::warn("Share", "Could not take the offsets out again: {}", e.what());
        }
        const auto kept = files_used(d);
        for (auto& name : u.files)
            try {
                if (!kept.count(name)) file_remove(name);
            } catch (const std::exception& e) {
                log::warn("Share", "{}", e.what());
            }
        g_undo.reset();
        return json{ { "layout", d } };
    });
}

json share_undo_info()
{
    std::lock_guard lock(g_mutex);
    if (!g_undo) return nullptr;
    bool edited = without(menu::layout(), { "enabled" }) != without(g_undo->after, { "enabled" });
    for (auto& f : features::list_json()) {
        auto it = g_undo->added.find(text(f, "id"));
        if (it != g_undo->added.end() && without(f, { "enabled", "available", "reason" }) != it->second) edited = true;
    }
    for (auto& [id, def] : g_undo->added) edited = edited || !detail::opened_feature(id);
    return json{ { "title", g_undo->title }, { "edited", edited } };
}

}
