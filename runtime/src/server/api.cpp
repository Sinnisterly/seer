#include "server/api.hpp"
#include "core/internal.hpp"
#include "loathe/dashboard.hpp"
#include "loathe/engine.hpp"
#include "loathe/features.hpp"
#include "loathe/files.hpp"
#include "loathe/guard.hpp"
#include "loathe/hook.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/script.hpp"
#include "loathe/scan.hpp"
#include "loathe/settings.hpp"
#include "loathe/symbols.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "loathe/world.hpp"
#include "self/trace.hpp"
#include "self/code.hpp"
#include "self/look.hpp"
#include "self/self.hpp"
#include "server/sha1.hpp"

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace loathe::api {

namespace {

using Handler = std::function<json(const json&)>;

struct Fail : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

std::string arg_str(const json& a, const char* k)
{
    if (!a.contains(k) || !a[k].is_string()) throw Fail(std::format("missing \"{}\"", k));
    return a[k].get<std::string>();
}

// ---------- address expressions ----------
// "0x7FF61234", "Game.exe+0x1A0", "[Game.exe+0x1A0]+0x18", "target:Player.Health", "Player.Health"
struct Expr
{
    std::string s;
    size_t i = 0;

    void ws() { while (i < s.size() && isspace((unsigned char)s[i])) i++; }

    uintptr_t term()
    {
        size_t start = i;
        while (i < s.size() && s[i] != '+' && s[i] != '-' && s[i] != ']' && !isspace((unsigned char)s[i])) i++;
        std::string tok = s.substr(start, i - start);
        if (tok.empty()) throw Fail("empty address");
        if (tok.rfind("target:", 0) == 0) tok = tok.substr(7);
        if (auto t = targets::get(tok)) {
            if (!t->address) throw Fail(std::format("target {} is {}", tok, targets::status_name(t->status)));
            return t->address;
        }
        if (util::lower(tok).ends_with(".exe") || util::lower(tok).ends_with(".dll")) {
            auto m = scan::module(tok);
            if (!m) throw Fail(std::format("module {} is not loaded", tok));
            return m->base;
        }
        auto v = util::parse_hex(tok);
        if (!v) throw Fail(std::format("\"{}\" is not an address, module or target", tok));
        return (uintptr_t)*v;
    }

    uintptr_t expr()
    {
        // What each open [ interrupted, kept on the heap so deep nesting cannot overflow the stack.
        std::vector<std::pair<uintptr_t, char>> open;
        uintptr_t v = 0;
        char op = '+';
        while (true) {
            ws();
            if (i < s.size() && s[i] == '[') {
                i++;
                open.emplace_back(v, op);
                v = 0;
                op = '+';
                continue;
            }
            uintptr_t r = term();
            while (true) {
                v = op == '+' ? v + r : v - r;
                ws();
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
                    op = s[i++];
                    break;
                }
                if (open.empty()) return v;
                if (i >= s.size() || s[i] != ']') throw Fail("missing ]");
                i++;
                auto p = mem::read_ptr(v);
                if (!p) throw Fail(std::format("could not read a pointer at {}", util::hex(v)));
                r = *p;
                std::tie(v, op) = open.back();
                open.pop_back();
            }
        }
    }
};

uintptr_t eval(const std::string& text)
{
    Expr e{ text };
    uintptr_t v = e.expr();
    e.ws();
    if (e.i != e.s.size()) throw Fail("could not read the end of the address");
    return v;
}

uintptr_t addr_arg(const json& a)
{
    if (a.contains("address") && a["address"].is_number_unsigned()) return a["address"].get<uintptr_t>();
    return eval(a.contains("address") ? arg_str(a, "address") : arg_str(a, "expr"));
}

// ---------- JSON views ----------

json target_json(const targets::Target& t)
{
    json j = { { "name", t.name }, { "section", t.section }, { "module", t.module.empty() ? paths::exe_name() : t.module },
               { "status", targets::status_name(t.status) }, { "via", t.via }, { "reason", t.reason } };
    if (t.address) {
        j["address"] = util::hex(t.address);
        j["rva"] = util::hex(t.rva);
    }
    if (t.seen) j["seen"] = util::hex(*t.seen);
    json cs = json::array();
    for (auto& c : t.candidates)
        cs.push_back({ { "rva", util::hex(c.rva) }, { "address", util::hex(c.address) }, { "votes", c.votes }, { "sources", c.sources },
                       { "verified", c.verified }, { "strong", c.strong }, { "note", c.note }, { "named", !c.entry.is_null() } });
    j["candidates"] = cs;
    if (!t.extra.is_null()) j["extra"] = t.extra;
    return j;
}

json feature_views()
{
    json out = json::array();
    for (auto& v : features::snapshot())
        out.push_back({ { "id", v.id }, { "name", v.name }, { "description", v.description }, { "group", v.group }, { "kind", v.kind },
                        { "valueType", v.value_type }, { "enabled", v.enabled }, { "available", v.available }, { "reason", v.reason },
                        { "hasValue", v.has_value }, { "value", v.value }, { "min", v.min }, { "max", v.max }, { "step", v.step },
                        { "hotkey", v.hotkey }, { "isAction", v.is_action } });
    return out;
}

json settings_json()
{
    auto s = settings::get();
    return { { "accent", s.accent }, { "theme", s.theme }, { "repairPolicy", s.repair_policy }, { "idleMinutes", s.idle_minutes },
             { "keyDashboard", s.key_dashboard }, { "keyRepair", s.key_repair }, { "port", s.port }, { "hint", s.hint },
             { "keyHint", s.key_hint } };
}

Engine* engine_arg(const json& a)
{
    std::string id = a.value("engine", "native");
    Engine* e = engines::get(id);
    if (!e) throw Fail(std::format("engine {} is not running in this game", id));
    return e;
}

// A row from the saved list names its type instead of a live id. Adds the id the game has for
// it now. Without required, a type the game has not loaded is left without one.
json live_args(Engine& e, json a, bool required = true)
{
    const auto type = a.find("type");
    if (type == a.end() || a.contains("id")) return a;
    if (!type->is_object()) throw Fail("type must be an object");
    std::string name;
    for (const char* key : { "name", "full" })
        if (auto it = type->find(key); it != type->end() && it->is_string()) name = it->get<std::string>();
    if (name.empty()) throw Fail("type needs a name");
    const std::string id = e.class_id(*type);
    if (!id.empty()) a["id"] = id;
    else if (required) throw Fail(std::format("The game has not loaded {} right now.", name));
    return a;
}

// ---------- watches ----------

struct Watch
{
    int id;
    std::string label, expr;
    symbols::Type type;
    json engine_ref;  // for engine values
    json last;
};
std::mutex g_wmutex;
std::vector<Watch> g_watches;
int g_next_watch = 1;
std::atomic<bool> g_wrun{ false };
// Never destroyed: at process exit Windows has already killed this thread, and
// destroying a joinable std::thread would call std::terminate.
std::thread& g_wthread = *new std::thread;

json read_watch(Watch& w)
{
    try {
        if (!w.engine_ref.is_null()) {
            if (auto* e = engines::get(w.engine_ref.value("engine", ""))) return e->read_ref(w.engine_ref);
            return nullptr;
        }
        return symbols::read_value(eval(w.expr), w.type);
    } catch (...) {
        return nullptr;
    }
}

void watch_loop()
{
    while (g_wrun) {
        json values = json::array();
        bool moved = false;
        {
            std::lock_guard lock(g_wmutex);
            for (auto& w : g_watches) {
                json v;
                try {
                    v = read_watch(w);  // a bad watch shows null, it never stops the loop
                } catch (...) {
                    v = nullptr;
                }
                if (v != w.last) moved = true;
                w.last = v;
                values.push_back({ { "id", w.id }, { "value", v } });
            }
        }
        if (!values.empty()) {
            detail::emit("watch", { { "t", GetTickCount64() }, { "values", values } });
            if (moved && detail::dashboard_connected()) dashboard::touch();  // live data someone can see counts as activity
        }
        for (int i = 0; i < 5 && g_wrun; i++) Sleep(50);
    }
}

json watches_json()
{
    std::lock_guard lock(g_wmutex);
    json out = json::array();
    for (auto& w : g_watches)
        out.push_back({ { "id", w.id }, { "label", w.label }, { "expr", w.expr }, { "type", symbols::type_name(w.type) },
                        { "engineRef", w.engine_ref }, { "value", w.last } });
    return out;
}

// ---------- handler table ----------

std::map<std::string, Handler>& table()
{
    static std::map<std::string, Handler> t = [] {
        std::map<std::string, Handler> h;

        h["ping"] = [](const json&) { return json{ { "pong", true } }; };

        h["hello"] = [](const json&) {
            auto* g = current_game();
            json engines_list = json::array();
            for (auto* e : engines::all()) engines_list.push_back({ { "id", e->id() }, { "label", e->label() }, { "ready", e->ready() }, { "info", static_cast<const Engine*>(e)->info() } });
            return json{ { "sdk", LOATHE_SDK_VERSION_STR }, { "mod", detail::mod().mod_name },
                         { "game", g ? json{ { "id", g->id }, { "display", g->display }, { "engine", g->engine } } : json(nullptr) },
                         { "exe", paths::exe_name() }, { "build", detail::game_build() }, { "arch", LOATHE_ARCH_NAME },
                         { "pid", GetCurrentProcessId() }, { "hooks", hooks::backend() }, { "engines", engines_list },
                         { "settings", settings_json() }, { "unsaved", targets::unsaved() }, { "mock", false },
                         { "dataDir", util::narrow(paths::data_dir().wstring()) } };
        };

        h["settings.get"] = [](const json&) { return settings_json(); };
        h["settings.set"] = [](const json& a) {
            auto s = settings::get();
            if (a.contains("accent")) {
                std::string c = a["accent"].get<std::string>();
                if (!std::regex_match(c, std::regex("^#[0-9A-Fa-f]{6}$"))) throw Fail("accent must look like #FE0F24");
                s.accent = c;
            }
            if (a.contains("theme")) {
                std::string t = a["theme"].get<std::string>();
                if (t != "dark" && t != "light") throw Fail("theme must be dark or light");
                s.theme = t;
            }
            if (a.contains("hint")) s.hint = a["hint"].get<bool>();
            settings::update(s);
            if (a.contains("repairPolicy")) targets::set_policy(a["repairPolicy"] == "ask" ? targets::Policy::Ask : targets::Policy::Auto);
            return settings_json();
        };

        h["logs.tail"] = [](const json& a) {
            json out = json::array();
            for (auto& e : log::recent(a.value("after", 0ull), a.value("max", 500)))
                out.push_back({ { "seq", e.seq }, { "time", e.time }, { "level", log::level_name(e.level) }, { "tag", e.tag }, { "text", e.text } });
            return out;
        };

        h["modules"] = [](const json&) {
            json out = json::array();
            for (auto& m : scan::modules()) out.push_back({ { "name", m.name }, { "base", util::hex(m.base) }, { "size", util::hex(m.size) } });
            return out;
        };

        h["targets.list"] = [](const json&) {
            json out = json::array();
            for (auto& t : targets::list()) out.push_back(target_json(t));
            return json{ { "targets", out }, { "unsaved", targets::unsaved() }, { "policy", targets::policy() == targets::Policy::Ask ? "ask" : "auto" },
                         { "revision", targets::revision() } };
        };
        h["targets.rescan"] = [](const json& a) { targets::rescan(a.value("name", "")); return json{ { "ok", true } }; };
        h["targets.approve"] = [](const json& a) {
            int index = a.contains("index") && a["index"].is_number_integer() ? a["index"].get<int>() : -1;
            auto rva = util::parse_hex(arg_str(a, "rva"));
            if ((index < 0 && !rva) || !targets::approve(arg_str(a, "name"), rva ? (uint32_t)*rva : 0, index))
                throw Fail("that candidate is not on the list");
            return json{ { "ok", true } };
        };
        h["targets.save"] = [](const json&) {
            if (!targets::save()) throw Fail("could not write mod_offsets.json");
            return json{ { "path", util::narrow(paths::file("mod_offsets.json").wstring()) } };
        };
        h["targets.dump"] = [](const json& a) {
            auto p = targets::dump(a.value("reason", "dashboard"));
            auto text = files::read(p);
            return json{ { "path", util::narrow(p.wstring()) }, { "doc", text ? json::parse(*text, nullptr, false) : json(nullptr) } };
        };
        h["offsets.get"] = [](const json&) { return targets::document(); };
        // The file as it is on disk, before this session's repairs.
        h["offsets.file"] = [](const json&) {
            auto path = paths::file("mod_offsets.json");
            auto text = files::read(path);
            json doc = text ? json::parse(*text, nullptr, false, true) : json(nullptr);
            return json{ { "exists", text.has_value() }, { "path", util::narrow(path.wstring()) }, { "doc", doc.is_discarded() ? json(nullptr) : doc } };
        };
        h["offsets.pin"] = [](const json& a) {
            if (!targets::pin(arg_str(a, "section"), arg_str(a, "name"), a.value("entry", json::object()))) throw Fail("could not pin that entry");
            return json{ { "ok", true } };
        };

        h["engines"] = [](const json&) {
            json out = json::array();
            for (auto* e : engines::all()) out.push_back({ { "id", e->id() }, { "label", e->label() }, { "ready", e->ready() }, { "info", static_cast<const Engine*>(e)->info() } });
            return out;
        };
        h["world.status"] = [](const json&) { return world::status(); };
        h["world.preview"] = [](const json& a) { return world::preview(a.value("groups", json::array())); };
        h["list.rows"] = [](const json& a) { return world::list_rows(a); };
        h["list.icon"] = [](const json& a) { return world::list_icon(a); };
        h["explorer.tree"] = [](const json& a) { return engine_arg(a)->tree(a); };
        h["explorer.inspect"] = [](const json& a) {
            Engine* e = engine_arg(a);
            return e->inspect(live_args(*e, a));
        };
        h["explorer.set"] = [](const json& a) { return engine_arg(a)->set(a); };
        h["explorer.invoke"] = [](const json& a) { return engine_arg(a)->invoke(a); };
        h["explorer.classes"] = [](const json& a) { return engine_arg(a)->classes(a); };
        h["explorer.class"] = [](const json& a) {
            Engine* e = engine_arg(a);
            return e->class_info(live_args(*e, a));
        };
        h["explorer.search"] = [](const json& a) { return self::explorer_search(*engine_arg(a), a); };
        h["explorer.shape"] = [](const json& a) { return self::explorer_shape(*engine_arg(a), a); };

        // ---- the search list and saved versions ----
        h["types.status"] = [](const json& a) { return self::types_status(*engine_arg(a)); };
        h["types.build"] = [](const json& a) { return self::types_build(*engine_arg(a), a); };
        h["versions.list"] = [](const json& a) { return self::versions_list(a.contains("engine") ? *engine_arg(a) : *engines::primary()); };
        h["versions.compare"] = [](const json& a) { return self::versions_compare(a.contains("engine") ? *engine_arg(a) : *engines::primary(), a); };
        h["versions.changes"] = [](const json& a) { return self::versions_changes(a); };

        // Discover rows carry an engine ref. These read and change it without the Explorer.
        h["ref.read"] = [](const json& a) {
            json r = a.value("ref", json::object());
            Engine* e = engines::get(r.value("engine", "native"));
            if (!e) throw Fail("that engine is not running");
            return json{ { "value", e->read_ref(r) } };
        };
        h["ref.write"] = [](const json& a) {
            json r = a.value("ref", json::object());
            Engine* e = engines::get(r.value("engine", "native"));
            if (!e) throw Fail("that engine is not running");
            if (!e->write_ref(r, a.value("value", json()))) throw Fail("the game did not take that value");
            return json{ { "value", e->read_ref(r) } };
        };
        h["ref.many"] = [](const json& a) {
            json refs = a.value("refs", json::array());
            if (!refs.is_array() || refs.size() > 200) throw Fail("refs must be a list of up to 200");
            // Grouped by engine so each engine answers in one go.
            json out = json::array();
            std::map<std::string, std::vector<size_t>> by;
            for (size_t i = 0; i < refs.size(); i++) {
                out.push_back(nullptr);
                by[refs[i].is_object() ? refs[i].value("engine", "native") : "native"].push_back(i);
            }
            for (auto& [id, idx] : by) {
                Engine* e = engines::get(id);
                if (!e) continue;
                json list = json::array();
                for (size_t i : idx) list.push_back(refs[i]);
                json vals = e->read_refs(list);
                for (size_t k = 0; k < idx.size() && vals.is_array() && k < vals.size(); k++) out[idx[k]] = vals[k];
            }
            return json{ { "values", out } };
        };
        h["explorer.code"] = [](const json& a) {
            Engine* e = engine_arg(a);
            json r = e->code(live_args(*e, a, false));
            if (r.is_null()) return json(code::note("", "Seer cannot show code for this kind of game yet."));
            return r;
        };
        h["explorer.usedby"] = [](const json& a) {
            Engine* e = engine_arg(a);
            return self::explorer_used_by(*e, live_args(*e, a, false));
        };
        h["explorer.locate"] = [](const json& a) {
            Engine* e = engines::get(a.value("engine", "native"));
            if (!e) throw Fail("that engine is not running");
            const json args = live_args(*e, a);
            json r = e->locate(args);
            return r.is_null() ? json{ { "id", args.value("id", "") }, { "name", args.value("member", "") }, { "live", false } } : r;
        };
        h["ref.call"] = [](const json& a) {
            json r = a.value("ref", json::object());
            Engine* e = engines::get(r.value("engine", "native"));
            if (!e) throw Fail("that engine is not running");
            return json{ { "result", e->call_ref(r, a.value("args", json::array())) } };
        };

        // ---- call tracing ----
        h["trace.start"] = [](const json& a) {
            Engine* e = engine_arg(a);
            json args = a;
            if (auto it = args.find("functions"); it != args.end()) {
                if (!it->is_array()) throw Fail("functions must be a list");
                for (auto& f : *it) f = live_args(*e, f);
            }
            if (auto it = args.find("class"); it != args.end()) args["id"] = live_args(*e, *it).value("id", "");
            return trace::start(*e, args);
        };
        h["trace.phase"] = [](const json& a) { trace::phase(a.value("phase", 0)); return json::object(); };
        h["trace.status"] = [](const json&) { return trace::status(); };
        h["trace.stop"] = [](const json&) { trace::stop(); return json::object(); };

        // ---- self-finding ----
        h["game.info"] = [](const json&) {
            json r = self::game_info();
            if (json history = self::game_history(); !history.is_null()) r["history"] = std::move(history);
            if (json traced = trace::crashed(); !traced.is_null()) r["trace_crash"] = std::move(traced);
            return r;
        };
        h["game.forget"] = [](const json&) {
            if (!self::forget_game()) throw Fail("Seer could not delete the record of this game.");
            return json{ { "ok", true } };
        };
        h["discover"] = [](const json& a) {
            Engine* e = a.contains("engine") ? engine_arg(a) : engines::primary();
            if (!e || e->id() == "native")
                return json{ { "categories", json::array() }, { "scanned", 0 },
                             { "note", "This game has no class names to go on. Use Find a value instead." } };
            json r = e->discover(a);
            if (r.is_null()) r = self::discover_generic(*e, a);
            r["engine"] = e->id();
            return self::discover_split(std::move(r));
        };
        for (const char* op : { "first", "next", "status", "results", "set", "reset" })
            h[std::string("fields.") + op] = [op](const json& a) { return self::fields(op, a); };
        h["scan.first"] = [](const json& a) { return self::scan_first(a); };
        h["scan.next"] = [](const json& a) { return self::scan_next(a); };
        h["scan.status"] = [](const json&) { return self::scan_status(); };
        h["scan.results"] = [](const json& a) { return self::scan_results(a); };
        h["scan.reset"] = [](const json&) {
            self::scan_reset();
            return self::scan_status();
        };

        // ---- in-game menu ----
        h["script.run"] = [](const json& a) { return script::run(arg_str(a, "text"), a.value("id", "")); };
        h["script.stop"] = [](const json& a) { script::stop(arg_str(a, "id")); return json::object(); };
        h["script.check"] = [](const json& a) { return script::check(a.value("text", "")); };
        h["script.log"] = [](const json& a) { return script::log_since(a.value("since", uint64_t{ 0 })); };
        h["menu.get"] = [](const json&) { return json{ { "layout", menu::layout() }, { "status", menu::status() }, { "hint", menu::hint() }, { "undo", self::share_undo_info() } }; };
        h["share.get"] = [](const json& a) { return self::share_get(a); };
        h["menu.open.check"] = [](const json& a) { return self::share_check(a); };
        h["menu.open"] = [](const json& a) { return self::share_open(a); };
        h["menu.open.undo"] = [](const json&) { return self::share_undo(); };
        h["export.info"] = [](const json&) {
            const GameInfo* g = current_game();
            std::vector<std::string> left_out;
            json feats = detail::portable_features(&left_out);
            json l = menu::layout();
            return json{ { "leftOut", left_out }, { "file", detail::export_file_name() }, { "game", g ? g->display : "" }, { "exe", paths::exe_name() },
                         { "features", feats.size() }, { "title", l.value("title", "Mod menu") }, { "hotkey", l.value("hotkey", "Insert") },
                         { "renderer", l.value("renderer", "auto") }, { "credit", "Made with Seer" } };
        };
        h["menu.set"] = [](const json& a) { return self::menu_set(a.value("layout", json::object()), a.value("send", false)); };
        h["menu.status"] = [](const json&) { return json{ { "status", menu::status() }, { "hint", menu::hint() } }; };
        h["menu.resolved"] = [](const json&) { return self::menu_now(); };
        h["menu.act"] = [](const json& a) {
            menu::act(a);
            return json{ { "ok", true } };
        };
        h["menu.files"] = [](const json&) { return json{ { "files", self::files_list() }, { "gameFonts", self::game_fonts() } }; };
        h["menu.file.get"] = [](const json& a) {
            const std::string bytes = self::file_bytes(a.value("name", ""));
            if (bytes.empty()) throw Fail("that file is not there anymore");
            return json{ { "data", server::base64(bytes) } };
        };
        h["menu.file.add"] = [](const json& a) {
            const bool done = self::file_add(a.value("name", ""), a.value("data", ""), a.value("part", 0), a.value("parts", 1));
            return json{ { "done", done }, { "files", self::files_list() } };
        };
        h["menu.file.remove"] = [](const json& a) {
            self::file_remove(a.value("name", ""));
            return json{ { "files", self::files_list() } };
        };
        h["menu.visible"] = [](const json& a) {
            menu::set_visible(a.value("visible", true));
            return menu::status();
        };

        // ---- dumper ----
        h["dump.run"] = [](const json& a) { return self::dump_start(a); };
        h["dump.status"] = [](const json&) { return self::dump_status(); };
        h["dump.open"] = [](const json&) {
            auto dir = self::dump_dir();
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return json{ { "ok", true } };
        };

        h["mem.resolve"] = [](const json& a) { return json{ { "address", util::hex(addr_arg(a)) } }; };
        h["mem.read"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            size_t n = std::min<size_t>(a.value("size", 256), 4096);
            std::vector<uint8_t> buf(n);
            json readable = json::array();
            // Read in 16 byte rows so one bad page does not hide the rest.
            std::string hex;
            for (size_t i = 0; i < n; i += 16) {
                size_t len = std::min<size_t>(16, n - i);
                bool ok = mem::read(at + i, buf.data() + i, len);
                readable.push_back(ok);
            }
            json info = nullptr;
            for (auto& m : scan::modules())
                if (at >= m.base && at < m.base + m.size) info = { { "module", m.name }, { "rva", util::hex(at - m.base) } };
            return json{ { "address", util::hex(at) }, { "bytes", util::hex_bytes(buf.data(), n) }, { "rows", readable }, { "where", info } };
        };
        h["mem.write"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            auto t = symbols::type_from(a.value("type", "bytes"));
            if (!t) throw Fail("unknown type");
            if (!a.contains("value")) throw Fail("missing \"value\"");
            if (!symbols::write_value(at, *t, a["value"])) throw Fail("write failed (bad address or value)");
            log::info("Explorer", "Wrote {} at {}", a["value"].dump(), util::hex(at));
            return json{ { "ok", true } };
        };
        h["mem.value"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            json out = json::object();
            for (const char* n : { "int8", "uint8", "int16", "int32", "uint32", "int64", "float", "double", "bool", "ptr" })
                out[n] = symbols::read_value(at, *symbols::type_from(n));
            out["string"] = symbols::read_value(at, symbols::Type::CStr, 64);
            out["wstring"] = symbols::read_value(at, symbols::Type::WStr, 64);
            return out;
        };
        h["chain.resolve"] = [](const json& a) {
            uintptr_t base = eval(arg_str(a, "base"));
            std::vector<int64_t> offs;
            for (auto& o : a.value("offsets", json::array())) offs.push_back((int64_t)util::parse_hex(o.get<std::string>()).value_or(0));
            std::vector<uintptr_t> steps;
            auto r = mem::chain(base, offs, &steps);
            json js = json::array();
            for (auto s : steps) {
                auto v = mem::read_ptr(s);
                js.push_back({ { "address", util::hex(s) }, { "value", v ? json(util::hex(*v)) : json(nullptr) } });
            }
            return json{ { "steps", js }, { "address", r ? json(util::hex(*r)) : json(nullptr) },
                         { "error", r ? json(nullptr) : json("a pointer in the chain is null or unreadable") } };
        };
        h["func.call"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            json args = a.value("args", json::array());
            if (args.size() > 6) throw Fail("at most 6 arguments");
            uintptr_t v[6] = {};
            for (size_t i = 0; i < args.size(); i++) {
                const json& x = args[i];
                if (x.is_number_integer()) v[i] = (uintptr_t)x.get<int64_t>();
                else if (x.is_boolean()) v[i] = x.get<bool>();
                else if (x.is_string()) v[i] = eval(x.get<std::string>());
            }
            using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
            uintptr_t result = 0;
            auto fn = reinterpret_cast<Fn>(at);
            log::info("Explorer", "Calling {} with {} args", util::hex(at), args.size());
            auto g = guarded([&] { result = fn(v[0], v[1], v[2], v[3], v[4], v[5]); });
            if (!g.ok) throw Fail("the call crashed (" + exception_name(g.code) + "). It was caught, the game is fine.");
            return json{ { "result", util::hex(result) }, { "resultInt", (int64_t)result } };
        };
        h["disasm"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            auto m = [&]() -> std::optional<scan::Module> {
                for (auto& x : scan::modules()) if (at >= x.base && at < x.base + x.size) return x;
                return std::nullopt;
            }();
            if (!m) throw Fail("address is not inside a module");
            auto img = Image::open(*m);
            if (!img) throw Fail("that module could not be read");
            json out = json::array();
            for (auto& i : img->decode_range(at, at + 512, a.value("count", 24)))
                out.push_back({ { "address", util::hex(i.addr) }, { "text", i.text }, { "len", i.len } });
            return out;
        };

        h["struct.list"] = [](const json&) {
            json out = json::array();
            for (auto& n : symbols::names()) {
                auto* s = symbols::find(n);
                json f = json::array();
                for (auto& x : s->fields) f.push_back({ { "name", x.name }, { "offset", util::hex(x.offset) }, { "type", symbols::type_name(x.type) } });
                out.push_back({ { "name", n }, { "size", s->size }, { "fields", f } });
            }
            return out;
        };
        h["struct.view"] = [](const json& a) {
            uintptr_t at = addr_arg(a);
            auto* s = symbols::find(arg_str(a, "struct"));
            if (!s) throw Fail("no struct with that name");
            json rows = json::array();
            for (auto& f : s->fields)
                rows.push_back({ { "name", f.name }, { "offset", util::hex(f.offset) }, { "type", symbols::type_name(f.type) },
                                 { "address", util::hex(at + f.offset) }, { "value", symbols::read_value(at + f.offset, f.type, f.size) } });
            return json{ { "address", util::hex(at) }, { "rows", rows } };
        };

        h["watches.list"] = [](const json&) { return watches_json(); };
        h["watches.add"] = [](const json& a) {
            Watch w;
            w.label = a.value("label", "");
            w.expr = a.value("expr", "");
            w.type = symbols::type_from(a.value("type", "float")).value_or(symbols::Type::F32);
            if (a.contains("engineRef") && a["engineRef"].is_object()) w.engine_ref = a["engineRef"];
            else eval(w.expr);  // reject bad expressions now
            if (w.label.empty()) w.label = w.expr;
            std::lock_guard lock(g_wmutex);
            w.id = g_next_watch++;
            g_watches.push_back(w);
            return json{ { "id", w.id } };
        };
        h["watches.remove"] = [](const json& a) {
            std::lock_guard lock(g_wmutex);
            int id = a.value("id", 0);
            std::erase_if(g_watches, [&](auto& w) { return w.id == id; });
            return json{ { "ok", true } };
        };

        h["hooks.list"] = [](const json&) {
            json out = json::array();
            for (auto& i : hooks::list()) out.push_back({ { "name", i.name }, { "target", util::hex(i.target) }, { "enabled", i.enabled }, { "error", i.error } });
            return json{ { "backend", hooks::backend() }, { "hooks", out } };
        };
        h["hooks.toggle"] = [](const json& a) {
            const std::string name = arg_str(a, "name");
            const bool on = a.value("on", true);
            // Turning these off leaves a game with no menu and no way to get it back.
            if (!on && name.starts_with("overlay.")) throw Fail("Seer's own menu hooks stay on. Turning one off would break the in-game menu.");
            if (!hooks::enable(name, on)) throw Fail("could not switch that hook");
            return json{ { "ok", true } };
        };

        h["features.list"] = [](const json&) { return json{ { "features", feature_views() }, { "defs", features::list_json() }, { "revision", features::revision() }, { "saveFailed", detail::feature_save_failed() } }; };
        h["features.add"] = [](const json& a) { return features::add(a.value("feature", json::object())); };
        h["features.update"] = [](const json& a) { return features::update(arg_str(a, "id"), a.value("patch", json::object())); };
        h["features.remove"] = [](const json& a) { if (!features::remove(arg_str(a, "id"))) throw Fail("Could not remove or save this feature. Refresh the list and check the log."); return json{ { "ok", true } }; };
        h["features.toggle"] = [](const json& a) {
            if (!features::set_enabled(arg_str(a, "id"), a.value("on", true))) throw Fail("it could not be switched, see the log");
            return json{ { "ok", true } };
        };
        h["features.value"] = [](const json& a) { if (!a.contains("value") || !a["value"].is_number()) throw Fail("A numeric value is required."); if (!detail::set_feature_value(arg_str(a, "id"), a.at("value"))) throw Fail("Could not set or save the value. Refresh the list and check the log."); return json{ { "ok", true } }; };
        h["features.hotkey"] = [](const json& a) {
            if (!features::set_hotkey(arg_str(a, "id"), a.value("hotkey", ""))) throw Fail("Could not set the hotkey. Use a key name like F5 or Ctrl+H, or check that the game folder can be written to.");
            return json{ { "ok", true } };
        };
        h["features.trigger"] = [](const json& a) {
            if (!features::trigger(arg_str(a, "id"))) throw Fail("it did not run, see the log");
            return json{ { "ok", true } };
        };
        return h;
    }();
    return t;
}

}

json handle(const json& req)
{
    json res = json::object();
    try {
        if (!req.is_object()) throw Fail("a request must be a JSON object");
        res["id"] = req.contains("id") ? req["id"] : json(nullptr);
        std::string op = req.contains("op") && req["op"].is_string() ? req["op"].get<std::string>() : "";
        auto& t = table();
        auto it = t.find(op);
        if (it == t.end()) throw Fail("unknown request " + op);
        json args = req.contains("args") && req["args"].is_object() ? req["args"] : json::object();
        res["result"] = it->second(args);
        res["ok"] = true;
    } catch (const std::exception& e) {
        res.erase("result");
        res["ok"] = false;
        res["error"] = e.what();
    } catch (...) {
        res.erase("result");
        res["ok"] = false;
        res["error"] = "request failed";
    }
    return res;
}

void start_watches()
{
    if (g_wrun.exchange(true)) return;
    g_wthread = std::thread(watch_loop);
    // Stream log lines to the dashboard.
    log::set_sink([](const log::Entry& e) {
        detail::emit("log", { { "seq", e.seq }, { "time", e.time }, { "level", log::level_name(e.level) }, { "tag", e.tag }, { "text", e.text } });
    });
}

void stop_watches()
{
    log::set_sink(nullptr);
    if (!g_wrun.exchange(false)) return;
    if (g_wthread.joinable()) {
        if (detail::shutting_down()) g_wthread.detach();
        else g_wthread.join();
    }
}

}
