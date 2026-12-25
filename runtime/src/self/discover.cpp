// Search and Discover for engines that do not have their own (IL2CPP, Unreal, Godot).
// Works only from classes() and class_info(), so it is slower and simpler than the
// Unity Mono version, but needs nothing engine specific.
#include "self/self.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <map>
#include <set>

namespace loathe::self {

// "m_maxHealth" -> {"max","health"}
std::vector<std::string> words_of(const std::string& name)
{
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) out.push_back(util::lower(cur));
        cur.clear();
    };
    std::string n = name;
    if (n.rfind("m_", 0) == 0) n = n.substr(2);
    for (size_t i = 0; i < n.size(); i++) {
        char c = n[i];
        if (!isalnum((unsigned char)c)) { flush(); continue; }
        if (isupper((unsigned char)c) && !cur.empty() && (islower((unsigned char)cur.back()) || (i + 1 < n.size() && islower((unsigned char)n[i + 1]))))
            flush();
        cur += c;
    }
    flush();
    // "NoClip" is one thing, not a clip of ammo.
    for (size_t i = 0; i + 1 < out.size(); i++)
        if (out[i] == "no" && out[i + 1] == "clip") out[i] = "noclip", out.erase(out.begin() + i + 1);
    return out;
}

namespace {
struct Cat
{
    const char* id;
    const char* label;
    const char* hint;
    std::vector<std::string> words;
    bool actions = false;
};

const std::vector<Cat>& cats()
{
    static const std::vector<Cat> c = {
        { "health", "Health", "Freeze it to stop taking damage", { "health", "hp", "hitpoints", "life" } },
        { "stamina", "Stamina and energy", "Freeze it to never get tired", { "stamina", "energy", "fatigue" } },
        { "mana", "Mana and magic", "Freeze it for unlimited spells", { "mana", "magic" } },
        { "speed", "Movement speed", "Raise it to move faster", { "speed", "sprint", "walk", "acceleration" } },
        { "jump", "Jumping", "Raise it to jump higher", { "jump" } },
        { "carry", "Carry weight", "Raise it to carry more", { "carry", "weight", "encumbrance", "capacity" } },
        { "money", "Money", "Set it to what you want", { "gold", "money", "coins", "coin", "cash", "currency", "credits" } },
        { "damage", "Damage", "Scale it to hit harder", { "damage", "attack" } },
        { "defense", "Armor and defense", "Raise it to take less damage", { "armor", "armour", "defense", "defence", "resist" } },
        { "xp", "Experience and skills", "Raise it to level up", { "xp", "experience", "exp", "skill", "level" } },
        { "ammo", "Ammo", "Freeze it for unlimited ammo", { "ammo", "bullets", "magazine", "clip" } },
        { "cooldown", "Cooldowns", "Set to 0 for no waiting", { "cooldown", "recharge" } },
        { "cheats", "Built-in cheats and debug", "Developers often leave these in",
          { "god", "invincible", "invulnerable", "immortal", "noclip", "fly", "debug", "cheat", "ghost" }, true },
        { "time", "Time of day", "Change the time or stop it", { "timeofday", "daytime", "daylength" } },
        { "gravity", "Gravity", "Lower it to float", { "gravity" } },
    };
    return c;
}

bool has_word(const std::vector<std::string>& ws, std::initializer_list<const char*> any)
{
    return std::any_of(ws.begin(), ws.end(), [&](auto& w) { return std::any_of(any.begin(), any.end(), [&](const char* a) { return w == a; }); });
}

// A matched word that means something else here: LifeSpan, NearClipPlane, JumpExpCurve.
bool lookalike(const std::string& word, const std::vector<std::string>& ws)
{
    if (word == "life") return has_word(ws, { "span", "time", "sec", "seconds" });
    if (word == "clip") return has_word(ws, { "plane" });
    if (word == "level") return has_word(ws, { "lod", "previous" });
    if (word == "weight") return has_word(ws, { "blend", "pose", "animation", "anim" });
    if (word == "speed") return has_word(ws, { "interp", "blend", "rotation", "camera", "anim", "animation" });
    if (word == "exp") return has_word(ws, { "upper", "lower", "curve" });
    return false;
}

// A getter or a debug printout does nothing worth a button.
bool useless_action(const std::vector<std::string>& ws, const json& m)
{
    if (ws.size() < 2 || !m.value("params", json::array()).empty()) return false;
    const std::string returns = m.value("type", "");
    if (has_word({ ws[0] }, { "is", "has", "get", "in", "can", "should" }) && !returns.empty() && returns != "void") return true;
    if (ws[0] == "display") return ws[1] == "debug";
    return ws[0] == "debug" && has_word({ ws[1] }, { "draw", "log", "info", "print", "dump", "display", "break" });
}

// Whole type names, so a Waypoint or an FIntPoint is not an int.
bool numeric(const std::string& t)
{
    std::string l = util::lower(t);
    if (l.rfind("system.", 0) == 0) l = l.substr(7);
    if (l.size() > 8 && l.ends_with("property")) l.resize(l.size() - 8);  // Unreal's FloatProperty
    if (l.size() > 2 && l.ends_with("_t")) l.resize(l.size() - 2);
    static const std::set<std::string> names{ "int", "uint", "int8", "int16", "int32", "int64", "uint8", "uint16", "uint32", "uint64",
                                              "float", "double", "single", "real", "bool", "boolean", "byte", "sbyte", "short", "ushort", "long", "ulong" };
    return names.contains(l);
}

json class_list(Engine& e, const std::string& filter, size_t limit = 500)
{
    try {
        json r = e.classes({ { "filter", filter }, { "limit", limit } });
        return r.is_object() && r.contains("classes") ? r["classes"] : json::array();
    } catch (...) {
        return json::array();
    }
}
}

std::string reason::needs(const std::string& type)
{
    return "Needs a value Seer cannot supply: " + type + ".";
}

// Engine and network callbacks. Calling them from outside does nothing useful or breaks state.
bool callback_name(const std::string& name)
{
    if (name.rfind("RPC_", 0) == 0) return true;
    const auto ws = words_of(name);
    return !ws.empty() && has_word({ ws[0] }, { "update", "setup", "awake", "start", "on", "fixed", "late", "reset", "init", "load", "save", "destroy", "create" });
}

json discover_split(json reply, size_t keep)
{
    json unusable = json::array();
    if (!reply.contains("categories")) return reply;
    for (auto& category : reply["categories"]) {
        json good = json::array();
        // The engines build and limit these two themselves.
        const std::string id = category.value("id", "");
        const bool whole = id == "localPlayer" || id == "nested";
        for (auto& row : category["items"]) {
            if (!row.contains("usable")) row["usable"] = row.contains("ref") && row.value("live", false);
            if (row["usable"].get<bool>()) {
                row["reason"] = "";
                if (whole || good.size() < keep) good.push_back(row);
                continue;
            }
            if (row.value("reason", "").empty()) row["reason"] = reason::no_object;
            unusable.push_back(row);
        }
        category["items"] = good;
    }
    std::stable_sort(unusable.begin(), unusable.end(), [](const json& x, const json& y) { return x.value("score", 0) > y.value("score", 0); });
    if (unusable.size() > 40) unusable.erase(unusable.begin() + 40, unusable.end());
    reply["unusable"] = unusable;
    return reply;
}

json search_generic(Engine& e, const json& a)
{
    std::string q = util::trim(a.value("query", ""));
    if (q.size() < 2) throw std::runtime_error("type at least 2 letters");
    std::string lq = util::lower(q);
    json results = json::array();
    json cls = class_list(e, q);
    int n = 0;
    for (auto& c : cls) {
        if (n++ >= 60) break;
        results.push_back({ { "group", "class" }, { "id", c.value("id", "") }, { "title", c.value("name", "") },
                            { "subtitle", c.value("ns", "") + (c.value("assembly", "").empty() ? "" : " in " + c.value("assembly", "")) },
                            { "kind", "class" } });
    }
    // Members: look inside the classes a game usually keeps its state in.
    std::set<std::string> seen;
    int members = 0;
    for (auto* f : { "Player", "Character", "Pawn", "Hero", "Game", "Manager", "Stats", "Inventory" }) {
        for (auto& c : class_list(e, f)) {
            std::string id = c.value("id", "");
            if (!seen.insert(id).second || seen.size() > 80) continue;
            json info;
            try { info = e.class_info({ { "id", id } }); } catch (...) { continue; }
            for (const char* sec : { "fields", "methods" })
                if (info.contains(sec))
                    for (auto& m : info[sec]) {
                        std::string name = m.value("name", "");
                        if (util::lower(name).find(lq) == std::string::npos || members >= 150) continue;
                        members++;
                        results.push_back({ { "group", "member" }, { "id", id }, { "member", name },
                                            { "title", c.value("name", "") + "." + name },
                                            { "subtitle", std::string(sec) == "fields" ? m.value("type", "") : "method" },
                                            { "kind", std::string(sec) == "fields" ? "field" : "method" } });
                    }
        }
    }
    return { { "results", results }, { "partial", true },
             { "note", "This engine searches class names, and members of player and game classes. Objects are not searched." } };
}

json discover_generic(Engine& e, const json&, size_t keep)
{
    std::vector<Candidate> list;
    std::set<std::string> seen;
    int scanned = 0;
    // shortcut: stops reading after 10 seconds, raise it if a game is too big to finish.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for (auto* f : { "Player", "Character", "Pawn", "Hero", "Health", "Stats", "Attribute", "Inventory", "Wallet", "Currency",
                     "Movement", "Weapon", "Cheat", "Debug", "Time", "Weather" }) {
        for (auto& c : class_list(e, f, 100000)) {
            std::string id = c.value("id", ""), cname = c.value("name", "");
            // "<" marks classes the compiler made, like Player.<>c__DisplayClass5_0.
            if (cname.find('<') != std::string::npos || !seen.insert(id).second) continue;
            if (std::chrono::steady_clock::now() > deadline) break;
            json info;
            try { info = e.class_info({ { "id", id } }); } catch (...) { continue; }
            scanned++;
            if (info.contains("fields"))
                for (auto& m : info["fields"]) {
                    if (m.value("const", false)) continue;
                    json extra;
                    if (!m.value("writable", true)) extra = { { "usable", false }, { "reason", reason::read_only } };
                    list.push_back({ cname, id, m, false, extra });
                }
            if (info.contains("methods"))
                for (auto& m : info["methods"]) list.push_back({ cname, id, m, true });
        }
    }
    return discover_rank(list, scanned, keep);
}

json discover_rank(const std::vector<Candidate>& list, int scanned, size_t keep)
{
    struct Item
    {
        json row;
        int score;
    };
    std::map<std::string, std::vector<Item>> found;
    for (auto& [cname, id, m, is_method, extra, bonus, cheat] : list) {
        std::string lc = util::lower(cname);
        int owner_bonus = lc.find("player") != std::string::npos ? 30 : lc.find("character") != std::string::npos || lc.find("pawn") != std::string::npos ? 15 : 0;
        std::string name = m.value("name", "");
        auto ws = words_of(name);
        if (is_method && useless_action(ws, m)) continue;
        for (auto& cat : cats()) {
            if (is_method && !cat.actions) continue;
            if (!is_method && !numeric(m.value("type", ""))) continue;
            bool hit = false;
            for (auto& w : ws)
                for (auto& k : cat.words)
                    if (w == k && !lookalike(k, ws)) hit = true;
            const bool command = cheat && is_method && std::string(cat.id) == "cheats";
            if (!hit && !command) continue;
            int score = 50 + owner_bonus + bonus - (int)ws.size() * 3;
            // Cheat manager commands named after something Discover looks for come first.
            if (command)
                for (auto& other : cats())
                    if (std::any_of(ws.begin(), ws.end(), [&](auto& w) { return std::find(other.words.begin(), other.words.end(), w) != other.words.end(); })) {
                        score += 15;
                        break;
                    }
            for (auto& w : ws)
                if (w == "max" || w == "base" || w == "current") score += 5;
            found[cat.id].push_back({ { { "category", cat.id }, { "label", cname + "." + name }, { "owner", cname }, { "member", name },
                                        { "kind", is_method ? "method" : "field" }, { "type", m.value("type", "") },
                                        { "action", is_method }, { "score", score }, { "classId", id },
                                        { "offset", m.value("offset", "") }, { "live", false } },
                                      score });
            if (extra.is_object()) found[cat.id].back().row.update(extra);
        }
    }
    json out = json::array();
    for (auto& cat : cats()) {
        auto& list = found[cat.id];
        std::sort(list.begin(), list.end(), [](auto& x, auto& y) {
            const bool a = x.row.value("usable", true), b = y.row.value("usable", true);
            return a != b ? a : x.score > y.score;  // unusable rows never take a usable row's place
        });
        json items = json::array();
        for (size_t i = 0; i < list.size() && i < keep; i++) items.push_back(list[i].row);
        out.push_back({ { "id", cat.id }, { "label", cat.label }, { "hint", cat.hint }, { "items", items } });
    }
    return { { "categories", out }, { "scanned", scanned }, { "partial", true },
             { "note", "Found by name only. Open one in the Explorer to see its live value." } };
}

}
