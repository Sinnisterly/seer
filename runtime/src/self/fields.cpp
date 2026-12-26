// "Find a value" in the game's objects. The engine reads them; this runs one search at a time,
// a few milliseconds of game time per step, so the game keeps drawing.
#include "self/self.hpp"
#include "core/internal.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace loathe::self {

namespace {
std::mutex g_mutex;  // the three below; never held while an engine works
Engine* g_engine = nullptr;  // whose results these are
json g_status = json::object();
std::atomic<bool> g_busy{ false };

constexpr const char* kCannot = "Seer cannot look inside this game's objects. Search everywhere in memory instead.";

json status_of(Engine& e)
{
    {
        std::lock_guard lock(g_mutex);
        if (g_busy && g_engine == &e) {
            json s = g_status;
            s["running"] = true, s["can"] = true, s["engine"] = e.id();
            return s;
        }
    }
    json s;
    try {
        s = e.fields("status", json::object());
        if (s.is_null()) return { { "can", false }, { "running", false }, { "note", kCannot } };
    } catch (const std::exception& ex) {
        return { { "can", false }, { "running", false }, { "note", ex.what() } };
    }
    s["running"] = false, s["can"] = true, s["engine"] = e.id();
    return s;
}

void drive(Engine* e)
{
    std::string failed;
    try {
        for (int last = -1; !detail::shutting_down();) {
            const json s = e->fields("step", json::object());
            if (!s.is_object()) throw std::runtime_error("the engine stopped answering");
            {
                std::lock_guard lock(g_mutex);
                g_status = s;
            }
            if (s.value("done", false)) break;
            if (const int pct = s.value("progress", 0); pct != last) {
                last = pct;
                detail::emit("fields", json{ { "running", true }, { "progress", pct } });
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    } catch (const std::exception& ex) {
        failed = std::string("The search stopped: ") + ex.what();
    }
    g_busy = false;
    if (detail::shutting_down()) return;
    json s = status_of(*e);
    if (!failed.empty()) s["message"] = failed;
    detail::emit("fields", s);
}
}

json fields(const std::string& op, const json& args)
{
    Engine* e = nullptr;
    if (args.contains("engine")) {
        e = engines::get(args.value("engine", ""));
        if (!e) throw std::runtime_error("that engine is not running in this game");
    } else {
        std::lock_guard lock(g_mutex);
        e = g_engine ? g_engine : engines::primary();
    }
    if (!e) throw std::runtime_error(kCannot);
    if (op == "status") return status_of(*e);
    if (op == "results" && g_busy) return { { "total", 0 }, { "offset", 0 }, { "count", 0 }, { "rows", json::array() } };
    if (g_busy) throw std::runtime_error("a search is already running");

    if (op == "first" || op == "next") {
        json a = args;
        // {module, ns, name} of a saved type works as well as a live class id.
        if (a.contains("type") && a["type"].is_object()) {
            const std::string id = e->class_id(a["type"]);
            if (id.empty()) throw std::runtime_error("this game does not have that class now");
            a["type"] = id;
        }
        if (g_busy.exchange(true)) throw std::runtime_error("a search is already running");
        try {
            const json s = e->fields(op == "first" ? "begin" : "next", a);
            if (s.is_null()) throw std::runtime_error(kCannot);
            std::lock_guard lock(g_mutex);
            g_engine = e;
            g_status = s;
        } catch (...) {
            g_busy = false;
            throw;
        }
        json out = status_of(*e);
        std::thread(drive, e).detach();
        return out;
    }

    const json r = e->fields(op, args);
    if (r.is_null()) throw std::runtime_error(kCannot);
    if (op == "set") {
        const json done = e->set({ { "id", r.at("id") }, { "member", r.at("member") }, { "value", args.value("value", json()) } });
        return done;
    }
    if (op == "reset") return status_of(*e);
    return r;
}

}
