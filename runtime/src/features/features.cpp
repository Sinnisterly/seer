#include "core/unity_close.hpp"
#include "loathe/features.hpp"
#include "core/internal.hpp"
#include "core/main_thread.hpp"
#include "features/hotkey.hpp"
#include "loathe/engine.hpp"
#include "loathe/files.hpp"
#include "loathe/guard.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/menu.hpp"
#include "loathe/paths.hpp"
#include "loathe/scan.hpp"
#include "loathe/symbols.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"

#include <regex>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace loathe::features {

namespace {

const char* kFile = "mod_features.json";
const std::set<std::string> kKinds = { "toggle", "freeze", "set", "patch", "call", "scale", "clamp" };

struct State
{
    json def;
    bool enabled = false;
    bool available = true;
    std::string reason;
    bool healed_once = false;   // one targeted rescan per session before giving up
    mem::Patch patch;
    // Session-only owner. Never serialize a live instance into a definition.
    std::string owner;
    uint64_t owner_check_at = 0;
    bool owner_missing = false;
    bool has_base = false;
    double base = 0, last_written = 0;
    bool toggled = false;        // a toggle's on value has been written (or its method called)
    bool waiting = false;        // a patch that is on but cannot go in yet
    int busy = 0;                // engine calls for this feature that are still running
    std::optional<bool> heading; // on or off, while it is being switched
    std::optional<bool> asked;   // a switch requested by one of those calls, done after them
    uint64_t retry_at = 0;       // next try for a toggle that is waiting for the game
    bool told_waiting = false;   // logged once that a saved toggle is waiting
    hotkey::Key key;
    hotkey::Watch watch;
    // off_after, repeat, ask and every
    uint64_t on_since = 0, next_run = 0, confirm_until = 0;
    // old: what the object held before the first write, so turning off gives each its own value back.
    struct Each { json old; double base = 0, last = 0; bool has_base = false, written = false; };
    std::map<std::string, Each> each;  // "every": what was done to each live object, by key
    std::vector<std::string> objects;  // "every": the live objects, listed once a second
    uint64_t objects_at = 0, each_at = 0;
};

// Held across engine calls that need the game's thread, which may call back in here.
main_thread::Mutex g_mutex;
std::vector<std::string> g_order;
std::map<std::string, State> g_items;
std::set<std::string> g_opened;  // ids from the last opened menu that have not been deleted
json& g_choices = *new json(json::object());  // the player's menu choices, saved with the rest
void (*g_aim)() = nullptr;
std::atomic<uint64_t> g_rev{ 1 };
std::atomic<bool> g_run{ false };
// Never destroyed: at process exit Windows has already killed this thread, and
// destroying a joinable std::thread would call std::terminate.
std::thread& g_thread = *new std::thread;

void changed()
{
    g_rev++;
    detail::emit("features", json{ { "revision", g_rev.load() } });
}

// Saving. A change puts a fresh copy of what goes on disk in g_pending while it holds
// g_mutex, and the saver thread writes that copy a moment later. Writing never needs
// g_mutex, and every write takes the newest copy, so an older one cannot replace it.
// Lock order: g_mutex, g_file_mutex, g_pending_mutex.
const char* kPlayerFile = "seer_player.json";
constexpr ULONGLONG kSaveDelay = 300;  // ms, so quick changes become one write
std::mutex g_file_mutex, g_pending_mutex;
json& g_pending = *new json;
uint64_t g_version = 0;             // of g_pending, guarded by g_pending_mutex
ULONGLONG g_pending_since = 0;      // oldest change nobody has tried to write yet, same
uint64_t g_written = 0;             // on disk, guarded by g_file_mutex
std::atomic<bool> g_save_failed{ false };
std::thread& g_saver = *new std::thread;

// What a menu slider and the player's file hold: a clamp's lower limit, any other feature's value.
const char* slider_key(const State& s) { return s.def.value("kind", "") == "clamp" ? "clamp_min" : "value"; }
double slider_value(const State& s) { return s.def.value(slider_key(s), s.def.value("value", 0.0)); }

// What Reset goes back to. "value" is what the slider holds, so a clamp's lower limit.
void keep_defaults(json& def)
{
    json d = json::object();
    const char* key = def.value("kind", "") == "clamp" ? "clamp_min" : "value";
    if (def.contains(key)) d["value"] = def[key];
    if (def.contains("args")) d["args"] = def["args"];
    def["defaults"] = std::move(d);
}

// The value as an input of this kind stores it, or nothing when it does not fit.
std::optional<json> fit(const json& param, const json& value)
{
    const std::string kind = param.value("kind", "");
    if (kind == "bool" && value.is_boolean()) return value;
    if (kind == "string" && value.is_string()) return json(util::cut(value.get_ref<const std::string&>(), 256));
    if (kind == "number" && value.is_number()) {
        const double d = value.get<double>();
        if (!std::isfinite(d)) return std::nullopt;
        // A native call skips 5.0 where it takes 5.
        if (value.is_number_float() && d == std::trunc(d) && std::abs(d) < 9e15) return json((int64_t)d);
        return value;
    }
    if (kind == "enum")
        for (auto& c : param.value("choices", json::array()))
            if (c["value"] == value) return c["value"];
    return std::nullopt;
}

json blank(const json& param)
{
    const std::string kind = param.value("kind", "");
    if (kind == "bool") return false;
    if (kind == "string") return "";
    if (kind == "enum")
        if (auto c = param.value("choices", json::array()); !c.empty()) return c[0]["value"];
    return 0;
}

// What the input at this position holds now: the argument if it fits, else the default.
json arg_at(const json& def, size_t pos, const json& param)
{
    for (const json& args : { def.value("args", json::array()), def.value("defaults", json::object()).value("args", json::array()) })
        if (args.is_array() && pos < args.size())
            if (auto v = fit(param, args[pos])) return *v;
    return blank(param);
}

void put_arg(json& def, size_t pos, json value)
{
    json& args = def["args"];
    if (!args.is_array()) args = json::array();
    for (size_t i = args.size(); i < pos; i++) args.push_back(blank(def["params"][i]));
    args[pos] = std::move(value);
}

// Saved inputs belong to these names and kinds. If a function's inputs change, they are dropped.
json signature(const json& def)
{
    json out = json::array();
    for (auto& p : def.value("params", json::array())) out.push_back({ p.value("name", ""), p.value("kind", "") });
    return out;
}

// What goes on disk: each def plus whether it was on. Runtime state such as
// "available" and "reason" is worked out again on every load. An exported menu only
// keeps the player's choices.
json file_doc()
{
    json doc = { { "version", 1 }, { "features", json::array() } };
    std::lock_guard lock(g_mutex);
    if (detail::player()) {
        doc["features"] = json::object();
        for (auto& id : g_order) {
            auto& st = g_items[id];
            json& entry = doc["features"][id] = { { "enabled", st.enabled }, { "hotkey", hotkey::format(st.key) } };
            if (const char* key = slider_key(st); st.def.contains(key)) entry[key] = st.def[key];
            // Only changed inputs, so a new export's own values are not hidden by old ones.
            if (st.def.contains("params") && st.def.contains("args") && st.def["args"] != st.def["defaults"].value("args", json())) {
                entry["args"] = st.def["args"];
                entry["params"] = signature(st.def);
            }
        }
        if (!g_choices.empty()) doc["menu"] = g_choices;
        return doc;
    }
    for (auto& id : g_order) {
        json f = g_items[id].def;
        f["enabled"] = g_items[id].enabled;
        doc["features"].push_back(f);
    }
    if (!g_choices.empty()) doc["menu"] = g_choices;
    return doc;
}

// Called with g_mutex held, after a change.
void queue_save()
{
    json doc = file_doc();
    std::lock_guard lock(g_pending_mutex);
    g_pending = std::move(doc);
    g_version++;
    if (!g_pending_since) g_pending_since = GetTickCount64();
}

// Writes the newest copy unless it is on disk already. The caller holds g_file_mutex,
// except at process exit, when whoever held a lock is gone. keep_trying is false for
// a change that will be rolled back if it cannot be written.
bool write_pending(bool at_exit, bool keep_trying = true)
{
    json doc;
    uint64_t version;
    {
        std::unique_lock lock(g_pending_mutex, std::defer_lock);
        if (at_exit) (void)lock.try_lock();
        else lock.lock();
        version = g_version;
        if (version == g_written) return true;
        doc = g_pending;
        g_pending_since = 0;  // a failed write waits for the next change
    }
    const bool quiet = keep_trying && g_save_failed;  // logged once
    const auto path = paths::file(detail::player() ? kPlayerFile : kFile);
    const bool ok = files::write_atomic(path, doc.dump(2), quiet);
    if (ok) {
        g_written = version;
        if (!detail::player()) files::keep_backup(path);
    }
    if (ok) {
        if (g_save_failed.exchange(false)) log::info("Features", "Feature changes are saved again");
    } else if (keep_trying && !g_save_failed.exchange(true)) {
        log::warn("Features", "Feature changes are active in the game but not saved. Seer tries again after the next change and on exit.");
    }
    return ok;
}

void saver()
{
    while (g_run) {
        Sleep(50);
        try {
            {
                std::lock_guard lock(g_pending_mutex);
                if (!g_pending_since || GetTickCount64() - g_pending_since < kSaveDelay) continue;
            }
            const bool failed = g_save_failed;
            {
                std::lock_guard lock(g_file_mutex);
                write_pending(false);
            }
            if (g_save_failed != failed) changed();  // the Features tab shows or clears its warning
        } catch (const std::exception& e) {
            log::warn("Features", "Save failed: {}", e.what());
        }
    }
}

std::string kind_of(const State& s) { return s.def.value("kind", ""); }
bool is_action(const std::string& k) { return k == "call" || k == "set"; }
// A button. With "repeat" it is a switch instead: while on, it runs every that many seconds.
bool is_button(const State& s) { return is_action(s.def.value("kind", "")) && !s.def.contains("repeat"); }
const json& ref_of(const State& s)
{
    static const json empty = json::object();
    return s.def.contains("target") && s.def["target"].is_object() ? s.def["target"] : empty;
}
Engine* engine_of(const json& ref)
{
    std::string id = ref.value("engine", "native");
    return id == "native" ? nullptr : engines::get(id);
}

// Resolves a native ref to an address. Sets why on failure.
std::optional<uintptr_t> native_address(const json& ref, std::string& why)
{
    std::string type = ref.value("type", "target");
    uintptr_t base = 0;
    std::vector<int64_t> offsets;
    if (ref.contains("offsets") && ref["offsets"].is_array())
        for (auto& o : ref["offsets"]) {
            auto v = o.is_string() ? util::parse_hex(o.get<std::string>()) : std::optional<uint64_t>(o.get<int64_t>());
            if (!v) { why = "bad offset in the pointer chain"; return std::nullopt; }
            offsets.push_back((int64_t)*v);
        }
    if (type == "target") {
        std::string name = ref.value("name", "");
        base = targets::address(name);
        if (!base) {
            auto t = targets::get(name);
            why = t ? std::format("target {} is {}", name, targets::status_name(t->status)) : std::format("target {} does not exist", name);
            return std::nullopt;
        }
        // RVA targets can carry their own chain.
        if (offsets.empty())
            if (auto t = targets::get(name); t && t->extra.contains("chain"))
                for (auto& o : t->extra["chain"]) offsets.push_back((int64_t)util::parse_hex(o.get<std::string>()).value_or(0));
    } else if (type == "address") {
        base = (uintptr_t)util::parse_hex(ref.value("address", "")).value_or(0);
    } else if (type == "module") {
        auto m = scan::module(ref.value("module", ""));
        if (!m) { why = "module is not loaded"; return std::nullopt; }
        base = m->base + (uintptr_t)util::parse_hex(ref.value("rva", "0")).value_or(0);
    } else {
        why = "unknown target type " + type;
        return std::nullopt;
    }
    if (!base) { why = "no address"; return std::nullopt; }
    auto a = mem::chain(base, offsets);
    if (!a) { why = "the pointer chain is broken right now (maybe not in game yet)"; return std::nullopt; }
    return a;
}

symbols::Type value_type(const State& s)
{
    return symbols::type_from(s.def.value("value_type", "float")).value_or(symbols::Type::F32);
}

json guarded_ref(const State& s)
{
    auto ref = ref_of(s);
    if (!s.owner.empty() && s.owner != "static") ref["_seerOwner"] = s.owner;
    return ref;
}

// Reapply persistent state only when the actual managed instance changes.
// Never send an old off action or scale baseline to a new character.
enum class OwnerState { current, missing, replaced, error };
OwnerState refresh_owner(State& s)
{
    const auto& ref = ref_of(s);
    auto* engine = engine_of(ref);
    if (!engine || s.owner == "static") return OwnerState::current;
    json result;
    try {
        result = engine->ref_owner(ref);
    } catch (const std::exception&) {
        return OwnerState::error;
    }
    if (result.is_null()) return OwnerState::current;
    if (!result.is_string()) return OwnerState::error;
    auto next = result.get<std::string>();
    if (next.empty()) return OwnerState::missing;
    if (next == s.owner) return OwnerState::current;
    s.owner = std::move(next);
    s.has_base = false;
    s.toggled = false;
    s.told_waiting = false;
    s.retry_at = 0;
    return OwnerState::replaced;
}

std::optional<double> read_num(State& s, std::string& why)
{
    const json& ref = ref_of(s);
    json v;
    if (auto* e = engine_of(ref)) v = e->read_ref(guarded_ref(s));
    else if (auto a = native_address(ref, why)) v = symbols::read_value(*a, value_type(s));
    else return std::nullopt;
    if (v.is_number()) return v.get<double>();
    if (v.is_boolean()) return v.get<bool>() ? 1.0 : 0.0;
    if (why.empty()) why = "value could not be read";
    return std::nullopt;
}

bool write_num(State& s, const json& number, std::string& why)
{
    const json& ref = ref_of(s);
    auto t = value_type(s);
    // A saved 64-bit integer goes through as it is. A double would round it.
    const bool exact = (t == symbols::Type::I64 || t == symbols::Type::U64) && number.is_number_integer();
    const double value = number.get<double>();
    json v = exact ? number : (t == symbols::Type::F32 || t == symbols::Type::F64) ? json(value) : t == symbols::Type::Bool ? json(value != 0) : json((int64_t)std::llround(value));
    if (auto* e = engine_of(ref)) {
        if (e->write_ref(guarded_ref(s), v)) return true;
        why = "the engine could not write it";
        return false;
    }
    auto a = native_address(ref, why);
    if (!a) return false;
    if (!symbols::write_value(*a, t, v)) { why = "memory write failed"; return false; }
    return true;
}

// Checks the target; on failure tries one rescan of that target, then marks it unavailable.
bool check(State& s)
{
    const json& ref = ref_of(s);
    std::string why;
    bool ok = false;
    if (auto* e = engine_of(ref)) {
        ok = e->ready();
        if (!ok) why = std::format("{} is not ready", ref.value("engine", "engine"));
        else if (ref.contains("binding") && ref["binding"].is_string()) {
            auto t = targets::get(ref["binding"].get<std::string>());
            if (t && t->status == targets::Status::Pending) {
                ok = false;
                why = std::format("{} needs your approval in Offsets & Log ({})", t->name, t->reason);
            }
        }
    } else if (!ref.contains("engine") && ref.empty()) {
        why = "no target";
    } else if (kind_of(s) == "patch" || kind_of(s) == "call") {
        ok = native_address(ref, why).has_value();
    } else {
        ok = native_address(ref, why).has_value();
    }
    if (!ok && !s.healed_once && ref.value("type", "") == "target") {
        s.healed_once = true;
        log::info("Features", "{}: target missing, trying a rescan", s.def.value("name", "?"));
        targets::rescan(ref.value("name", ""));
        why.clear();
        ok = native_address(ref, why).has_value();
    }
    bool was = s.available;
    s.available = ok;
    s.reason = ok ? "" : why;
    if (was != ok) {
        if (!ok) log::warn("Features", "{} is unavailable: {}", s.def.value("name", "?"), why);
        changed();
    }
    return ok;
}

// Marks a feature as in use, so that a call made from inside it cannot free it,
// and switches it only once the engine is done with it.
struct Busy
{
    State& s;
    explicit Busy(State& state) : s(state) { s.busy++; }
    ~Busy() { s.busy--; }
};

bool do_patch(State& s, bool on, std::string& why)
{
    const json& ref = ref_of(s);
    if (auto* e = engine_of(ref)) {
        // Managed "patch" skips the method (Harmony prefix returning false).
        try {
            if (e->skip_method(ref, on)) return true;
            why = "the engine could not patch this method";
        } catch (const std::exception& ex) {
            why = ex.what();
        }
        return false;
    }
    if (on) {
        auto a = native_address(ref, why);
        if (!a) return false;
        std::vector<uint8_t> bytes;
        for (auto& tok : util::split(s.def.value("bytes", "90"), ' ')) {
            if (tok.empty()) continue;
            auto b = util::parse_hex(tok);
            if (!b || *b > 0xFF) { why = "bytes are not valid hex"; return false; }
            bytes.push_back((uint8_t)*b);
        }
        s.patch.restore();  // one a failed tick left behind must not stay under the new one
        s.patch = mem::Patch(*a + s.def.value("patch_offset", 0), bytes);
        if (!s.patch.apply()) { why = "could not write the patch"; return false; }
        return true;
    }
    if (!s.patch.restore()) { why = "could not restore the original bytes"; return false; }
    return true;
}

json call_once(State& s, const json& args, std::string& why)
{
    const json& ref = ref_of(s);
    if (auto* e = engine_of(ref)) {
        try {
            return e->call_ref(guarded_ref(s), args);
        } catch (const std::exception& ex) {
            why = ex.what();
            return nullptr;
        }
    }
    auto a = native_address(ref, why);
    if (!a) return nullptr;
    // Native calls take up to 6 integer or pointer arguments.
    uintptr_t v[6] = {};
    for (size_t i = 0; i < std::min<size_t>(6, args.size()); i++) {
        if (args[i].is_number_integer()) v[i] = (uintptr_t)args[i].get<int64_t>();
        else if (args[i].is_boolean()) v[i] = args[i].get<bool>();
        else if (args[i].is_string()) v[i] = (uintptr_t)util::parse_hex(args[i].get<std::string>()).value_or(0);
    }
    using Fn = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    auto fn = reinterpret_cast<Fn>(*a);
    uintptr_t result = 0;
    auto g = guarded([&] { result = fn(v[0], v[1], v[2], v[3], v[4], v[5]); });
    if (!g.ok) {
        why = "the call crashed (" + exception_name(g.code) + "), caught safely";
        return nullptr;
    }
    return util::hex(result);
}

// A method or engine function target: toggled by calling it, not by writing a value.
bool calls_method(const State& s)
{
    const json& ref = ref_of(s);
    return ref.contains("method") || ref.contains("function");
}

// "toggle": on writes on_value (or calls with on_args, default [true]),
// off writes off_value (or calls with off_args, default [false]).
bool do_toggle(State& s, bool on, std::string& why)
{
    if (calls_method(s)) {
        call_once(s, s.def.value(on ? "on_args" : "off_args", json::array({ on })), why);
        return why.empty();
    }
    return write_num(s, s.def.value(on ? "on_value" : "off_value", on ? 1.0 : 0.0), why);
}

// ---- every: the same thing done to all live objects of the feature's class ----

bool every(const State& s) { return s.def.value("every", false) && engine_of(ref_of(s)); }

json one_of(const State& s, const std::string& key)
{
    json ref = ref_of(s);
    ref["instance"] = "object:" + key;
    return ref;
}

// shortcut: 500 objects, one engine call each. Engines would need a batch write to be faster.
bool list_objects(State& s, std::string& why)
{
    const json& ref = ref_of(s);
    std::vector<std::string> out;
    try {
        const json page = engine_of(ref)->rows({ { "source", { { "kind", "objects" }, { "engine", ref.value("engine", "") }, { "ref", ref },
                                                               { "skip_player", s.def.value("skip_player", true) } } } });
        if (!page.is_object() || !page.contains("rows") || !page["rows"].is_array()) { why = "this game cannot list the objects"; return false; }
        for (auto& row : page["rows"]) {
            if (out.size() >= 500) break;
            if (!row.is_object() || !row.contains("value") || !row["value"].is_object()) continue;
            const json key = row["value"].value("object", json());
            if (key.is_string()) out.push_back(key.get<std::string>());
            else if (key.is_number_integer()) out.push_back(key.dump());
        }
    } catch (const std::exception& e) {
        why = e.what();
        return false;
    }
    s.objects = std::move(out);
    return true;
}

// Changes one object, or calls its method. False when it could not, for one because the object is gone.
bool each_apply(State& s, const std::string& key, State::Each& e, bool on)
{
    const std::string k = kind_of(s);
    Engine* engine = engine_of(ref_of(s));
    const json ref = one_of(s, key);
    try {
        if (on && !e.written && (k == "freeze" || k == "clamp" || (k == "toggle" && !calls_method(s)))) e.old = engine->read_ref(ref);
        if (k == "call" || (k == "toggle" && calls_method(s))) {
            engine->call_ref(ref, k == "call" ? s.def.value("args", json::array()) : s.def.value(on ? "on_args" : "off_args", json::array({ on })));
            return true;
        }
        if (k == "toggle") return engine->write_ref(ref, s.def.value("on_value", 1.0));
        if (k == "set" || k == "freeze") return engine->write_ref(ref, s.def.value("value", json(0.0)));
        const json v = engine->read_ref(ref);
        if (!v.is_number()) return false;
        const double cur = v.get<double>();
        if (k == "clamp") {
            const double lo = s.def.value("clamp_min", s.def.value("value", -1e300)), hi = s.def.value("clamp_max", 1e300);
            if (cur < lo || cur > hi) return engine->write_ref(ref, std::clamp(cur, lo, std::max(lo, hi)));
            return true;
        }
        if (!e.has_base || std::fabs(cur - e.last) > 1e-6) { e.base = cur; e.has_base = true; }
        double want = e.base * s.def.value("value", 1.0);
        if (v.is_number_integer()) want = std::round(want);
        if (!std::isfinite(want)) return true;
        e.last = want;
        return std::fabs(cur - want) <= 1e-6 || engine->write_ref(ref, v.is_number_integer() ? json((int64_t)want) : json(want));
    } catch (const std::exception& ex) {
        log::debug("Features", "{}: {}", s.def.value("name", "?"), ex.what());
        return false;
    }
}

// Puts every object that was changed back, once. Objects that are gone are skipped.
void each_off(State& s)
{
    const std::string k = kind_of(s);
    Engine* engine = engine_of(ref_of(s));
    for (auto& [key, e] : s.each) {
        if (!e.written && !e.has_base) continue;
        try {
            const json ref = one_of(s, key);
            if (k == "toggle" && calls_method(s)) each_apply(s, key, e, false);
            else if (k == "scale") {
                const json cur = engine->read_ref(ref);
                if (cur.is_number()) engine->write_ref(ref, cur.is_number_integer() ? json((int64_t)std::llround(e.base)) : json(e.base));
            } else if (!e.old.is_null()) engine->write_ref(ref, e.old);
            else if (k == "toggle") engine->write_ref(ref, s.def.value("off_value", 0.0));  // the old value could not be read
        } catch (const std::exception& ex) {
            log::debug("Features", "{}: {}", s.def.value("name", "?"), ex.what());
        }
    }
    s.each.clear();
    s.objects.clear();
    s.objects_at = 0;
}

void each_tick(State& s)
{
    const uint64_t now = GetTickCount64();
    if (now < s.each_at) return;
    s.each_at = now + 250;
    std::string why;
    if (now >= s.objects_at) {
        s.objects_at = now + 1000;
        if (!list_objects(s, why)) {
            if (!s.told_waiting) log::info("Features", "{} is waiting for the game: {}", s.def.value("name", "?"), why);
            s.told_waiting = true;
            return;
        }
        // Gone objects (a new level, a defeated enemy) are forgotten, never written to.
        // One that only fell off a full list keeps its old value, or it could not be put back.
        const std::set<std::string> live(s.objects.begin(), s.objects.end());
        std::erase_if(s.each, [&](auto& it) {
            if (live.count(it.first)) return false;
            try {
                return engine_of(ref_of(s))->read_ref(one_of(s, it.first)).is_null();
            } catch (const std::exception&) {
                return true;
            }
        });
    }
    const std::string k = kind_of(s);
    for (auto& key : s.objects) {
        auto& e = s.each[key];
        if (k == "toggle" && e.written && (!s.def.value("hold", false) || calls_method(s))) continue;
        if (each_apply(s, key, e, true)) e.written = true;
    }
}

bool apply_enabled(State& s, bool on)
{
    std::string why;
    std::string k = kind_of(s);
    s.heading = on;
    struct Settled { State& s; ~Settled() { s.heading.reset(); } } settled{ s };
    if (on && !check(s)) {
        // Value features may wait for a pointer chain to fill in; broken targets may not.
        bool waiting = s.reason.find("right now") != std::string::npos && k != "patch" && k != "call" && k != "toggle";
        if (!waiting) return false;
    }
    bool skip_restore = false;
    if (every(s)) {
        if (!on) each_off(s);
    } else if (k == "toggle" || k == "scale") {
        const auto owner = refresh_owner(s);
        if (on && (owner == OwnerState::error || owner == OwnerState::missing)) return false;
        skip_restore = !on && (owner != OwnerState::current || (k == "toggle" && !s.toggled));
        if (!on && owner == OwnerState::error) log::warn("Features", "{}: the original value was not put back", s.def.value("name", "?"));
    }
    bool ok = true;
    // A waiting patch never went in, so turning it off has nothing to put back.
    if (every(s)) ok = true;
    else if (k == "patch") ok = (!on && s.waiting) || do_patch(s, on, why);
    else if (k == "toggle" && !skip_restore) ok = do_toggle(s, on, why);
    else if (k == "scale" && !on && !skip_restore && s.has_base) ok = write_num(s, s.base, why);
    if (!ok) {
        // A value that cannot be reached must not keep the feature from being turned off.
        // A patch is different: it is never forgotten while its bytes are in the game.
        if (on || k == "patch") {
            log::warn("Features", "{}: {}", s.def.value("name", "?"), why);
            return false;
        }
        log::warn("Features", "{}: {}, the original value was not put back", s.def.value("name", "?"), why);
    }
    s.enabled = on;
    s.waiting = false;
    s.toggled = on && k == "toggle";
    s.on_since = on ? GetTickCount64() : 0;
    s.next_run = s.each_at = 0;
    s.owner_check_at = 0;
    if (!on) s.owner.clear();
    s.has_base = false;
    log::info("Features", "{} {}", s.def.value("name", "?"), on ? "on" : "off");
    return true;
}

// Puts a feature back the way it was: a waiting patch goes back to waiting.
bool resume(State& s, bool waiting)
{
    if (!waiting) return apply_enabled(s, true);
    s.enabled = s.waiting = true;
    return true;
}

bool run_action(State& s);

void tick(State& s)
{
    if (!s.enabled) return;
    std::string k = kind_of(s), why;
    // Saved value features can load before their engine finishes starting.
    if (auto* engine = engine_of(ref_of(s)); engine && !engine->ready()) {
        if (s.available) check(s);
        return;
    }
    if (s.def.contains("repeat")) {
        const uint64_t now = GetTickCount64();
        if (now < s.next_run) return;
        s.next_run = now + (uint64_t)(s.def.value("repeat", 1.0) * 1000);
        run_action(s);
        return;
    }
    if (every(s)) return each_tick(s);
    if (s.waiting) {
        const uint64_t now = GetTickCount64();
        if (now < s.retry_at) return;
        s.retry_at = now + 1000;
        if (check(s) && do_patch(s, true, why)) {
            s.waiting = false;
            log::info("Features", "{} on", s.def.value("name", "?"));
            changed();
        } else if (!s.told_waiting) {
            s.told_waiting = true;
            if (!why.empty()) s.reason = why;
            log::info("Features", "{} is waiting for the game: {}", s.def.value("name", "?"), s.reason);
            changed();
        }
        return;
    }
    if (k == "toggle" || k == "scale") {
        const auto now = GetTickCount64();
        if (now >= s.owner_check_at) {
            auto status = refresh_owner(s);
            if (status == OwnerState::missing || status == OwnerState::error) {
                if (!s.owner_missing) {
                    log::info("Features", "{} waiting for its live target", s.def.value("name", "?"));
                    s.owner_missing = true;
                }
                s.owner_check_at = now + 500;
                return;
            }
            s.owner_missing = false;
            s.owner_check_at = now + 250;
        } else if (s.owner_missing) return;
    }
    // A null pointer in a chain (main menu, loading screen) just waits. A broken
    // target turns the feature off.
    auto fail = [&] {
        if (!check(s) && s.reason.find("right now") == std::string::npos) {
            s.enabled = false;
            log::warn("Features", "{} turned off: {}", s.def.value("name", "?"), s.reason);
            changed();
        }
    };
    if (k == "toggle") {
        if (!s.toggled) {
            // Turned on from the saved file before the game was ready: try again every second.
            uint64_t now = GetTickCount64();
            if (now < s.retry_at) return;
            s.retry_at = now + 1000;
            if (check(s) && do_toggle(s, true, why)) {
                s.toggled = true;
                log::info("Features", "{} on", s.def.value("name", "?"));
            } else if (!s.told_waiting) {
                s.told_waiting = true;
                log::info("Features", "{} is waiting for the game: {}", s.def.value("name", "?"), why.empty() ? s.reason : why);
            }
            return;
        }
        // "hold": keep writing the on value, for games that reset it (respawn, level load).
        if (s.def.value("hold", false) && !calls_method(s) && !write_num(s, s.def.value("on_value", 1.0), why)) fail();
    } else if (k == "freeze") {
        if (!write_num(s, s.def.value("value", json(0.0)), why)) fail();
        else if (!s.available) check(s);
    } else if (k == "scale") {
        auto cur = read_num(s, why);
        if (!cur) { fail(); return; }
        if (!s.has_base || std::fabs(*cur - s.last_written) > 1e-6) { s.base = *cur; s.has_base = true; }
        double want = s.base * s.def.value("value", 1.0);
        auto type = value_type(s);
        if (type == symbols::Type::F32) want = static_cast<float>(want);
        else if (type != symbols::Type::F64) want = std::round(want);
        if (!std::isfinite(want)) { s.has_base = false; return; }
        if (std::fabs(*cur - want) > 1e-6 && !write_num(s, want, why)) { fail(); return; }
        s.last_written = want;
    } else if (k == "clamp") {
        auto cur = read_num(s, why);
        if (!cur) { fail(); return; }
        double lo = s.def.value("clamp_min", s.def.value("value", -1e300)), hi = s.def.value("clamp_max", 1e300);
        if (*cur < lo) write_num(s, lo, why);
        else if (*cur > hi) write_num(s, hi, why);
    }
}

bool run_action(State& s)
{
    std::string k = kind_of(s), why;
    if (!check(s)) return false;
    if (every(s)) {
        if (!list_objects(s, why)) {
            log::warn("Features", "{}: {}", s.def.value("name", "?"), why);
            menu::notify(s.def.value("name", "?") + ": " + why, "bad");
            return false;
        }
        size_t done = 0;
        for (auto& key : s.objects) {
            State::Each e;
            done += each_apply(s, key, e, true);
        }
        if (!s.def.contains("repeat")) log::info("Features", "{} ran on {} of {} objects", s.def.value("name", "?"), done, s.objects.size());
        return true;
    }
    if (k == "set") {
        bool ok = write_num(s, s.def.value("value", json(0.0)), why);
        if (!s.def.contains("repeat") || !ok) log::info("Features", "{}: {}", s.def.value("name", "?"), ok ? "set" : why);
        return ok;
    }
    json r = call_once(s, s.def.value("args", json::array()), why);
    if (!why.empty()) {
        log::warn("Features", "{}: {}", s.def.value("name", "?"), why);
        return false;
    }
    if (!s.def.contains("repeat")) log::info("Features", "{} ran, returned {}", s.def.value("name", "?"), r.dump());
    return true;
}

std::string make_id(const std::string& name)
{
    std::string id;
    for (char c : util::lower(name)) id += isalnum((unsigned char)c) ? c : '-';
    if (id.empty()) id = "feature";
    // LoatheFeature.id is char[64] in the C API. 58 leaves room for the "-2" that keeps ids unique.
    id = util::cut(id, 58);
    std::string out = id;
    for (int n = 2; g_items.count(out); n++) out = std::format("{}-{}", id, n);
    return out;
}

bool valid(const json& f, std::string& why)
{
    if (!f.is_object()) { why = "not an object"; return false; }
    if (!f.contains("name") || !f["name"].is_string() || f["name"].get<std::string>().empty()) { why = "missing name"; return false; }
    if (f["name"].get<std::string>().size() > 80) { why = "name is longer than 80 characters"; return false; }
    if (!f.contains("kind") || !f["kind"].is_string() || !kKinds.count(f["kind"].get<std::string>())) {
        why = "kind must be toggle, freeze, set, patch, call, scale or clamp";
        return false;
    }
    if (!f.contains("target") || !f["target"].is_object()) { why = "missing target"; return false; }
    for (const char* k : { "on_args", "off_args" })
        if (f.contains(k) && (!f[k].is_array() || f[k].size() > 6)) { why = std::string(k) + " must be a list of up to 6 values"; return false; }
    for (const char* k : { "hold", "enabled", "ask", "every", "skip_player" })
        if (f.contains(k) && !f[k].is_boolean()) { why = std::string(k) + " must be true or false"; return false; }
    const std::string kind = f["kind"].get<std::string>();
    auto seconds = [&](const char* k, double lo) {
        if (!f.contains(k)) return true;
        if (!f[k].is_number()) return false;
        const double d = f[k].get<double>();
        return std::isfinite(d) && d >= lo && d <= 3600;
    };
    if (!seconds("repeat", 0.1)) { why = "repeat must be from 0.1 to 3600 seconds"; return false; }
    if (!seconds("off_after", 1)) { why = "off_after must be from 1 to 3600 seconds"; return false; }
    if (f.contains("repeat") && !is_action(kind)) { why = "only call and set features can repeat"; return false; }
    if (f.value("every", false) && (kind == "patch" || f["target"].value("engine", json("native")) == "native")) {
        why = "every one needs an object in a game engine, and does not work with patch";
        return false;
    }
    if (f.contains("patch_offset") && !f["patch_offset"].is_number_integer()) { why = "patch_offset must be a whole number"; return false; }
    auto choice_list = [](const json& list, bool numbers) {
        return list.is_array() && std::all_of(list.begin(), list.end(), [&](const json& c) {
            return c.is_object() && c.contains("name") && c["name"].is_string() && c.contains("value") && (!numbers || c["value"].is_number());
        });
    };
    if (f.contains("choices") && (!choice_list(f["choices"], true) || f["choices"].size() > 64)) {
        why = "choices must be a list of up to 64 names with numbers";
        return false;
    }
    if (f.contains("params")) {
        bool ok = f["params"].is_array();
        if (ok)
            for (auto& p : f["params"]) {
                const std::string kind = p.is_object() && p.contains("kind") && p["kind"].is_string() ? p["kind"].get<std::string>() : "";
                ok = ok && (kind == "number" || kind == "bool" || kind == "string" || kind == "enum") && p.contains("name") && p["name"].is_string() &&
                     (!p.contains("ask") || p["ask"].is_boolean()) && (!p.contains("choices") || choice_list(p["choices"], false));
            }
        if (!ok) { why = "params must be a list of inputs, each with a name and a kind of number, bool, string or enum"; return false; }
    }
    if (f.contains("defaults")) {
        const json& d = f["defaults"];
        if (!d.is_object() || (d.contains("value") && !d["value"].is_number()) || (d.contains("args") && !d["args"].is_array())) {
            why = "defaults must hold a number value and a list of args";
            return false;
        }
    }
    for (const char* k : { "value", "min", "max", "step", "clamp_min", "clamp_max", "on_value", "off_value" })
        if (f.contains(k) && !f[k].is_number()) { why = std::string(k) + " must be a number"; return false; }
    for (const char* k : { "group", "description", "hotkey", "value_type", "id" })
        if (f.contains(k) && !f[k].is_string()) { why = std::string(k) + " must be text"; return false; }
    if (f["kind"] == "patch") {
        // "90 90 C3": 1 to 64 hex bytes. No wildcards: a patch writes exact bytes.
        std::string b = f.contains("bytes") && f["bytes"].is_string() ? f["bytes"].get<std::string>() : "";
        static const std::regex re("^\\s*[0-9A-Fa-f]{2}(\\s+[0-9A-Fa-f]{2}){0,63}\\s*$");
        if (!std::regex_match(b, re)) { why = "bytes must be 1 to 64 hex bytes like 90 90 C3"; return false; }
    }
    return true;
}

// Turns a feature on or off and queues the save. Called with g_mutex held and s marked busy.
bool switch_to(State& s, bool on)
{
    if (s.enabled == on) return true;
    if (!apply_enabled(s, on)) return false;
    queue_save();
    changed();
    return true;
}

// Does the switch that was asked for while the feature was busy, now that no engine call is running.
void settle(const std::string& id, State& s)
{
    if (s.busy > 1 || !s.asked) return;
    const bool on = *s.asked;
    s.asked.reset();
    if (!switch_to(s, on)) log::warn("Features", "{} could not be turned {}", s.def.value("name", id), on ? "on" : "off");
}

// For log messages about entries whose name may be missing or not text.
std::string label(const json& f)
{
    return f.is_object() && f.contains("name") && f["name"].is_string() ? f["name"].get<std::string>() : "?";
}

std::string add_state(json def, bool enabled)
{
    State s;
    std::string id = def.value("id", "");
    if (id.empty() || g_items.count(id)) id = make_id(def.value("name", ""));
    def["id"] = id;
    if (!def.contains("defaults")) keep_defaults(def);  // saved before Reset existed
    s.key = hotkey::parse(def.value("hotkey", ""));
    s.def = std::move(def);
    s.enabled = false;
    g_order.push_back(id);
    auto& st = g_items[id] = std::move(s);
    if (enabled && !is_button(st)) {
        // Patches go in now if they can. Everything else starts ticking and waits for its pointers.
        Busy busy(st);
        if (kind_of(st) != "patch") {
            st.enabled = true;
            st.on_since = GetTickCount64();
        }
        else if (!apply_enabled(st, true)) st.enabled = st.waiting = true;
        settle(id, st);
    }
    return id;
}

void loop()
{
    int n = 0;
    while (g_run && !detail::shutting_down()) {
        if (detail::unity_closing()) { Sleep(50); continue; }
        {
            std::lock_guard lock(g_mutex);
            // Over a copy: a call made from an engine can add or remove features.
            for (auto& id : std::vector<std::string>(g_order)) {
                auto it = g_items.find(id);
                if (it == g_items.end()) continue;
                auto& s = it->second;
                Busy busy(s);  // the reference stays good until the next feature
                try {
                    if (s.key.valid() && s.watch.pressed(s.key)) {
                        const std::string name = s.def.value("name", id);
                        // "ask": the first press only asks, a second one within 3 seconds does it.
                        if (s.def.value("ask", false) && !s.enabled && GetTickCount64() >= s.confirm_until) {
                            s.confirm_until = GetTickCount64() + 3000;
                            menu::notify("Press " + hotkey::format(s.key) + " again to use " + name);
                        } else if (is_button(s)) {
                            s.confirm_until = 0;
                            if (!run_action(s)) menu::notify(name + " did not work", "bad");
                        } else if (!switch_to(s, !s.enabled)) {
                            log::warn("Features", "{} could not be switched by its hotkey", name);
                            menu::notify(name + " could not be switched", "bad");
                        } else {
                            s.confirm_until = 0;
                            menu::notify(name + (s.enabled ? " on" : " off"), s.enabled ? "good" : "info");
                        }
                        changed();
                    }
                    const double after = s.def.value("off_after", 0.0);
                    if (s.enabled && after > 0 && GetTickCount64() - s.on_since >= (uint64_t)(after * 1000))
                        if (switch_to(s, false)) menu::notify(s.def.value("name", id) + " turned itself off");
                    tick(s);
                    if (n % 40 == 0 && !s.enabled) check(s);  // refresh "unavailable" every 2 s
                    settle(id, s);
                } catch (const std::exception& e) {
                    // One bad feature turns itself off; the others and the game keep going.
                    s.enabled = false;
                    s.available = false;
                    s.reason = std::string("stopped after an error: ") + e.what();
                    log::warn("Features", "{} {}", s.def.value("name", id), s.reason);
                    menu::notify(s.def.value("name", id) + " " + s.reason, "bad");
                    changed();
                } catch (...) {
                    s.enabled = false;
                    s.available = false;
                    s.reason = "stopped after an error";
                    log::warn("Features", "{} {}", s.def.value("name", id), s.reason);
                    changed();
                }
            }
        }
        // Outside the lock: aim reads the menu, which reads the features.
        if (g_aim) {
            try {
                g_aim();
            } catch (const std::exception& e) {
                log::debug("Features", "Aim: {}", e.what());
            }
        }
        n++;
        Sleep(50);
    }
}

}

}

// ---- opening a shared menu ----

namespace loathe::detail {

bool valid_feature(const json& def, std::string& why) { return features::valid(def, why); }

std::vector<std::string> add_features(const std::vector<json>& defs)
{
    using namespace features;
    std::lock_guard lock(g_mutex);
    std::vector<std::string> ids;
    auto drop = [&] {
        for (auto& id : ids) std::erase(g_order, id), g_items.erase(id);
        queue_save();
    };
    try {
        for (auto& def : defs) {
            std::string why;
            if (!features::valid(def, why)) throw std::runtime_error(why);
            json d = def;
            for (const char* k : { "id", "enabled", "available", "reason" }) d.erase(k);
            keep_defaults(d);
            ids.push_back(add_state(std::move(d), false));
        }
        for (auto& id : ids) {
            auto it = g_items.find(id);
            if (it == g_items.end()) continue;  // removed by a call made from an engine
            auto& s = it->second;
            Busy busy(s);
            try {
                check(s);
            } catch (const std::exception& e) {
                s.available = false;
                s.reason = e.what();
            }
            settle(id, s);
        }
        if (!features::save()) throw std::runtime_error("Could not save the features. Check folder permissions. Nothing was changed.");
    } catch (...) {
        drop();
        throw;
    }
    g_opened = { ids.begin(), ids.end() };
    changed();
    return ids;
}

bool opened_feature(const std::string& id)
{
    std::lock_guard lock(features::g_mutex);
    return features::g_opened.count(id) > 0;
}

void turn_off_features(const std::vector<std::string>& ids)
{
    using namespace features;
    std::lock_guard lock(g_mutex);
    for (auto& id : ids)
        if (auto it = g_items.find(id); it != g_items.end() && it->second.busy)
            throw std::runtime_error("A feature is busy. Try again.");
    for (auto& id : ids) {
        auto it = g_items.find(id);
        if (it == g_items.end()) continue;
        Busy busy(it->second);
        if (!switch_to(it->second, false))
            throw std::runtime_error(std::format("\"{}\" could not be turned off, so nothing was removed.", it->second.def.value("name", id)));
    }
}

void remove_features(const std::vector<std::string>& ids)
{
    using namespace features;
    std::lock_guard lock(g_mutex);
    turn_off_features(ids);
    const auto order = g_order;
    for (auto& id : ids) std::erase(g_order, id);
    if (!features::save()) {
        g_order = order;
        queue_save();
        throw std::runtime_error("Could not save the features. Check folder permissions.");
    }
    for (auto& id : ids) g_items.erase(id), g_opened.erase(id);
    changed();
}

}

// The native engine reads and writes refs the same way features do.
namespace loathe::detail {
std::optional<uintptr_t> native_ref_address(const json& ref, std::string& why) { return features::native_address(ref, why); }
}

namespace loathe::features {

uint64_t revision() { return g_rev.load(); }

std::vector<View> snapshot()
{
    std::lock_guard lock(g_mutex);
    std::vector<View> out;
    for (auto& id : g_order) {
        auto& s = g_items[id];
        View v;
        v.id = id;
        v.name = s.def.value("name", id);
        v.description = s.def.value("description", "");
        v.group = s.def.value("group", "");
        v.kind = kind_of(s);
        v.value_type = s.def.value("value_type", "float");
        v.enabled = s.asked.value_or(s.enabled);
        v.available = s.available;
        v.reason = s.reason;
        v.is_action = is_button(s);
        v.ask = s.def.value("ask", false);
        v.has_value = v.kind == "freeze" || v.kind == "set" || v.kind == "scale" || v.kind == "clamp";
        v.value = slider_value(s);
        v.min = s.def.value("min", 0.0);
        v.max = s.def.value("max", v.kind == "scale" ? 10.0 : 1000.0);
        v.step = s.def.value("step", v.kind == "scale" ? 0.1 : 1.0);
        v.hotkey = hotkey::format(s.key);
        v.choices = s.def.value("choices", json::array());
        const json params = s.def.value("params", json::array());
        for (size_t i = 0; v.kind == "call" && i < params.size(); i++) {
            if (!params[i].value("ask", false)) continue;
            json in = { { "name", params[i]["name"] }, { "kind", params[i]["kind"] }, { "value", arg_at(s.def, i, params[i]) } };
            if (in["kind"] == "enum") in["choices"] = params[i].value("choices", json::array());
            v.inputs.push_back(std::move(in));
        }
        out.push_back(v);
    }
    return out;
}

bool set_enabled(const std::string& id, bool on)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) return false;
    auto& s = it->second;
    if (is_button(s)) {
        if (!on) return true;
        Busy busy(s);
        return run_action(s);
    }
    if (s.busy) {
        // Called from inside this feature's own engine call.
        s.asked = on;
        changed();
        return true;
    }
    Busy busy(s);
    const bool ok = switch_to(s, on);
    settle(id, s);
    return ok;
}

bool toggle(const std::string& id)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) return false;
    const auto& s = it->second;
    return set_enabled(id, !s.asked.value_or(s.heading.value_or(s.enabled)));
}

bool set_value(const std::string& id, double value)
{
    return detail::set_feature_value(id, value);
}

bool set_input(const std::string& id, int index, const json& value)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end() || kind_of(it->second) != "call") return false;
    auto& def = it->second.def;
    const json params = def.value("params", json::array());
    for (size_t i = 0; i < params.size(); i++) {
        if (!params[i].value("ask", false) || index-- != 0) continue;
        auto v = fit(params[i], value);
        if (!v) return false;
        put_arg(def, i, std::move(*v));
        queue_save();
        changed();
        return true;
    }
    return false;
}

json choices()
{
    std::lock_guard lock(g_mutex);
    return g_choices;
}

void set_choices(const json& next)
{
    std::lock_guard lock(g_mutex);
    if (g_choices == next) return;
    g_choices = next;
    queue_save();
    changed();
}

bool run_with(const std::string& id, int index, const json& value)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end() || kind_of(it->second) != "call") return false;
    State& s = it->second;
    const json params = s.def.value("params", json::array());
    for (size_t i = 0; i < params.size(); i++) {
        if (!params[i].value("ask", false) || index-- != 0) continue;
        // A list row can hold a game object, or a number as text.
        std::optional<json> v;
        if (value.is_object() && value.contains("object")) v = value;
        else if (params[i].value("kind", "") == "number" && value.is_string()) {
            const std::string text = value.get<std::string>();
            char* end = nullptr;
            const double d = std::strtod(text.c_str(), &end);
            if (!text.empty() && !*end) v = fit(params[i], json(d));
        } else v = fit(params[i], value);
        if (!v) return false;
        // The pick is for this run only: the player's saved inputs stay as they are.
        const json before = s.def.contains("args") ? s.def["args"] : json();
        put_arg(s.def, i, std::move(*v));
        bool ok = false;
        {
            Busy busy(s);
            ok = run_action(s);
            if (before.is_null()) s.def.erase("args");
            else s.def["args"] = before;
            settle(id, s);
        }
        return ok;
    }
    return false;
}

void set_aim_tick(void (*tick_fn)()) { g_aim = tick_fn; }

void reset(const std::vector<std::string>& ids)
{
    std::lock_guard lock(g_mutex);
    for (auto& id : ids) {
        auto it = g_items.find(id);
        if (it == g_items.end()) continue;
        auto& def = it->second.def;
        const json d = def.value("defaults", json::object());
        // Key by key: the caller may be inside an engine call that is reading the rest of def.
        for (auto [key, from] : { std::pair{ slider_key(it->second), "value" }, std::pair{ "args", "args" } }) {
            if (d.contains(from)) def[key] = d[from];
            else def.erase(key);
        }
    }
    queue_save();
    changed();
}

}

bool loathe::detail::feature_save_failed() { return features::g_save_failed; }

void loathe::detail::flush_feature_saves(bool at_exit)
{
    using namespace features;
    try {
        std::unique_lock lock(g_file_mutex, std::defer_lock);
        // At process exit the saver may have been stopped while holding it.
        if (at_exit) (void)lock.try_lock();
        else lock.lock();
        write_pending(at_exit);
    } catch (const std::exception& e) {
        log::warn("Features", "Save failed: {}", e.what());
    }
}

// The dashboard's way in: the number keeps its JSON type, so 64-bit integers stay exact.
bool loathe::detail::set_feature_value(const std::string& id, const json& value)
{
    using namespace features;
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end() || !value.is_number() || !std::isfinite(value.get<double>())) return false;
    // Only this key: the caller may be inside an engine call that is reading the rest of def.
    auto& def = it->second.def;
    const char* key = slider_key(it->second);
    // A clamp's lower limit stays at or below its upper one.
    const json next = kind_of(it->second) == "clamp" && def.contains("clamp_max") && def["clamp_max"] < value ? def["clamp_max"] : value;
    // Same type too: 5 and 5.0 are saved differently.
    if (def.contains(key) && def[key].type() == next.type() && def[key] == next) return true;
    def[key] = next;
    queue_save();
    changed();
    return true;
}

namespace loathe::features {

bool set_hotkey(const std::string& id, const std::string& key)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) return false;
    auto k = hotkey::parse(key);
    if (!key.empty() && !k.valid()) return false;
    auto& def = it->second.def;
    const std::string name = hotkey::format(k);
    if (def.contains("hotkey") && def["hotkey"] == name && hotkey::format(it->second.key) == name) return true;
    def["hotkey"] = name;
    it->second.key = k;  // an exported menu saves this, not def
    queue_save();
    changed();
    return true;
}

bool trigger(const std::string& id)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) return false;
    Busy busy(it->second);
    const bool ok = run_action(it->second);
    settle(id, it->second);
    return ok;
}

// Player mode: features come from the pack. The player's own choices (on or off, value,
// hotkey) are kept in seer_player.json, so deleting that file only resets them.
void load_player()
{
    json choices = json::object();
    auto saved = files::load_json(paths::file(kPlayerFile));
    if (saved.doc.is_object() && saved.doc.contains("features") && saved.doc["features"].is_object()) choices = saved.doc["features"];
    if (saved.doc.is_object() && saved.doc.contains("menu") && saved.doc["menu"].is_object()) g_choices = saved.doc["menu"];
    const json& list = detail::pack_section("features");
    if (list.is_array())
        for (auto f : list) {
            std::string why;
            if (!valid(f, why)) {
                log::warn("Features", "Packed feature {} skipped: {}", label(f), why);
                continue;
            }
            keep_defaults(f);  // an exported menu resets to what was exported
            bool on = false;
            std::string id = f.value("id", "");
            if (choices.contains(id) && choices[id].is_object()) {
                const json& c = choices[id];
                if (c.contains("enabled") && c["enabled"].is_boolean()) on = c["enabled"];
                // Older files hold a clamp's "value", which never moved its limits, so it is not read for one.
                const char* key = f.value("kind", "") == "clamp" ? "clamp_min" : "value";
                if (c.contains(key) && c[key].is_number()) f[key] = c[key];
                if (c.contains("hotkey") && c["hotkey"].is_string()) f["hotkey"] = c["hotkey"];
                const json params = f.value("params", json::array()), args = c.value("args", json::array());
                if (c.value("params", json()) == signature(f) && args.is_array())
                    for (size_t i = 0; i < params.size() && i < args.size(); i++)
                        if (params[i].value("ask", false))
                            if (auto v = fit(params[i], args[i])) put_arg(f, i, std::move(*v));
            }
            add_state(f, on);
        }
    log::info("Features", "{} feature{} in this menu", g_order.size(), g_order.size() == 1 ? "" : "s");
    changed();
}

void load()
{
    std::lock_guard lock(g_mutex);
    g_items.clear();
    g_order.clear();
    g_choices = json::object();
    if (detail::player()) return load_player();
    auto path = paths::file(kFile);
    auto loaded = files::load_json(path);
    if (!loaded.doc.is_object()) return;
    if (loaded.doc.contains("menu") && loaded.doc["menu"].is_object()) g_choices = loaded.doc["menu"];
    std::vector<std::string> problems;
    json list = loaded.doc.value("features", json::array());
    if (!list.is_array()) { problems.push_back("\"features\" must be a list"); list = json::array(); }
    for (auto& f : list) {
        std::string why;
        try {
            if (!valid(f, why)) problems.push_back(std::format("{} skipped: {}", label(f), why));
            else add_state(f, f.value("enabled", false));
        } catch (const std::exception& e) {
            // A wrong type deeper in the target only costs this entry.
            problems.push_back(std::format("{} could not start: {}", label(f), e.what()));
        }
    }
    if (!problems.empty()) {
        for (auto& p : problems) log::warn("Features", "mod_features.json: {}", p);
        files::rewrite_clean(path, file_doc());
    }
    log::info("Features", "{} saved features loaded", g_order.size());
    changed();
}

void start()
{
    if (g_run.exchange(true)) return;
    g_thread = std::thread(loop);
    g_saver = std::thread(saver);
}

void stop()
{
    if (!g_run.exchange(false)) return;
    if (g_thread.joinable()) g_thread.join();
    if (g_saver.joinable()) g_saver.join();
    loathe::detail::flush_feature_saves(false);
}

json list_json()
{
    std::lock_guard lock(g_mutex);
    json out = json::array();
    for (auto& id : g_order) {
        auto& s = g_items[id];
        json f = s.def;
        f["enabled"] = s.asked.value_or(s.enabled);
        f["available"] = s.available;
        f["reason"] = s.reason;
        out.push_back(f);
    }
    return out;
}

json add(const json& def)
{
    std::lock_guard lock(g_mutex);
    std::string why;
    if (!valid(def, why)) throw std::runtime_error(why);
    json d = def;
    d.erase("enabled");
    d.erase("available");
    d.erase("reason");
    keep_defaults(d);
    // By id from here: a call made from an engine can add more behind this one.
    const std::string id = add_state(d, false);
    auto& s = g_items.at(id);
    try {
        Busy busy(s);
        check(s);
        if (!save()) throw std::runtime_error("Creation canceled. Check folder permissions.");
        settle(id, s);
    } catch (...) {
        std::erase(g_order, id);
        g_items.erase(id);
        queue_save();
        throw;
    }
    log::info("Features", "Added feature \"{}\"", def.value("name", "?"));
    changed();
    return s.def;
}

json update(const std::string& id, const json& patch)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) throw std::runtime_error("no feature with that id");
    auto& s = it->second;
    if (s.busy) throw std::runtime_error("This feature is busy, try again.");
    auto candidate = s.def;
    for (auto& [k, v] : patch.items())
        if (k != "id" && k != "enabled" && k != "available" && k != "reason") candidate[k] = v;
    std::string why;
    if (!valid(candidate, why)) throw std::runtime_error(why);
    keep_defaults(candidate);
    const bool was = s.enabled, waited = s.waiting;
    Busy busy(s);
    // A value that is already out of reach stays off if the edit cannot start it.
    const bool lost = was && kind_of(s) != "patch" && !check(s);
    if (was && !apply_enabled(s, false)) throw std::runtime_error("Could not disable the previous feature.");
    State previous = std::move(s);
    s = State{};
    s.busy = previous.busy;
    s.asked = previous.asked;
    try {
        s.def = std::move(candidate);
        s.key = hotkey::parse(s.def.value("hotkey", ""));
        check(s);
        if (was && !is_action(kind_of(s)) && !apply_enabled(s, true)) {
            if (waited && kind_of(s) == "patch") s.enabled = s.waiting = true;
            else if (!lost) throw std::runtime_error("Edited feature could not start.");
        }
        if (!save()) throw std::runtime_error("Edit canceled. Check folder permissions.");
    } catch (...) {
        if (s.enabled && !apply_enabled(s, false)) {
            changed();
            throw std::runtime_error("Rollback failed. The edited feature is still active.");
        }
        s = std::move(previous);
        if (was && !resume(s, waited)) {
            changed();
            queue_save();
            throw std::runtime_error("Rollback restored the definition but could not reactivate it.");
        }
        queue_save();
        throw;
    }
    changed();
    settle(id, s);
    return s.def;
}

bool remove(const std::string& id)
{
    std::lock_guard lock(g_mutex);
    auto it = g_items.find(id);
    if (it == g_items.end()) return false;
    if (it->second.busy) throw std::runtime_error("This feature is busy, try again.");
    bool was = it->second.enabled;
    const bool waited = it->second.waiting;
    {
        Busy busy(it->second);
        if (was && !apply_enabled(it->second, false)) return false;
    }
    auto order = g_order;  // after the engine call, which may have added features
    g_order.erase(std::remove(g_order.begin(), g_order.end(), id), g_order.end());
    if (!save()) {
        g_order.swap(order);
        queue_save();
        if (was && !resume(it->second, waited)) {
            log::warn("Features", "Could not reactivate {} after failed deletion", id);
            changed();
        }
        return false;
    }
    g_items.erase(it);
    g_opened.erase(id);
    changed();
    return true;
}

// Writes now and says whether it worked, for add, edit and delete.
bool save() try
{
    std::lock_guard lock(g_mutex);
    queue_save();
    std::lock_guard file(g_file_mutex);
    const bool ok = write_pending(false, false);
    // The caller rolls back and queues what is left, so this copy must not be written later.
    if (!ok) g_written = g_version;
    return ok;
} catch (const std::exception& e) {
    log::warn("Features", "Save failed: {}", e.what());
    return false;
}

}
