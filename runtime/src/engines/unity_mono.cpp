// Unity Mono. Loads the embedded C# bridge (and Harmony when no other mod loaded
// it) into the game's root domain, then forwards every explorer request to
// Loathe.Bridge.Entry.Handle(string json) -> string json. The bridge runs Unity
// calls on the main thread.
#include "core/internal.hpp"
#include "core/main_thread.hpp"
#include "engines/bridge_world.hpp"
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "loathe/guard.hpp"
#include "loathe/log.hpp"
#include "loathe/targets.hpp"
#include "self/code.hpp"

#include <windows.h>

#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

namespace loathe::engines {

namespace {

struct Api
{
#define F(ret, name, ...) ret (*name)(__VA_ARGS__) = nullptr;
    F(void*, get_root_domain)
    F(void*, thread_attach, void*)
    F(void*, image_loaded, const char*)
    F(void*, image_open_from_data, char*, uint32_t, int, int*)
    F(void*, assembly_load_from_full, void*, const char*, int*, int)
    F(void*, assembly_get_image, void*)
    F(void*, class_from_name, void*, const char*, const char*)
    F(void*, class_get_method_from_name, void*, const char*, int)
    F(void*, runtime_invoke, void*, void*, void**, void**)
    F(void*, string_new, void*, const char*)
    F(char*, string_to_utf8, void*)
    F(void*, object_to_string, void*, void**)
    F(void, free, void*)
    F(void*, jit_info_table_find, void*, void*)
    F(void*, jit_info_get_method, void*)
    F(const char*, method_get_name, void*)
    F(void*, method_get_class, void*)
    F(const char*, class_get_name, void*)
#undef F
};

class MonoEngine : public BridgeWorld
{
public:
    explicit MonoEngine(HMODULE mono)
    {
#define L(name) m_api.name = reinterpret_cast<decltype(m_api.name)>(GetProcAddress(mono, "mono_" #name));
        L(get_root_domain) L(thread_attach) L(image_loaded) L(image_open_from_data) L(assembly_load_from_full)
        L(assembly_get_image) L(class_from_name) L(class_get_method_from_name) L(runtime_invoke) L(string_new)
        L(string_to_utf8) L(object_to_string) L(free)
        L(jit_info_table_find) L(jit_info_get_method) L(method_get_name) L(method_get_class) L(class_get_name)
#undef L
        bool ok = m_api.get_root_domain && m_api.thread_attach && m_api.image_loaded && m_api.image_open_from_data &&
                  m_api.assembly_load_from_full && m_api.assembly_get_image && m_api.class_from_name &&
                  m_api.class_get_method_from_name && m_api.runtime_invoke && m_api.string_new && m_api.string_to_utf8;
        if (!ok) {
            log::error("Unity", "a required Mono export is missing, the explorer stays off");
            return;
        }
        m_boot = std::thread([this] {
            try {
                boot();
            } catch (const std::exception& e) {
                log::error("Unity", "bridge start failed: {}", e.what());
            } catch (...) {
                log::error("Unity", "bridge start failed");
            }
        });
    }

    ~MonoEngine() override
    {
        m_stop = true;
        if (m_boot.joinable()) m_boot.join();
    }

    std::string id() const override { return "unity"; }
    std::string label() const override { return "Unity (Mono)"; }
    bool ready() const override { return m_handle != nullptr; }
    json info() const override { return { { "runtime", "mono" }, { "bridge", ready() } }; }

    json bridge(const std::string& op, const json& args) override { return call(op, args); }
    json tree(const json& a) override { return call("tree", a); }
    json inspect(const json& a) override { return call("inspect", a); }
    json set(const json& a) override { return call("set", a); }
    json invoke(const json& a) override { return call("invoke", a); }
    json classes(const json& a) override { return call("classes", a); }
    json live_types(const json& a) override { return call("livetypes", a); }
    json class_info(const json& a) override { return call("class", a); }
    json script_chain(const json& a) override { return call("script.chain", a); }
    json script_find(const json& a) override { return call("script.find", a); }
    json search(const json& a) override { return call("search", a); }
    json used_by(const json& a) override { return call("usedby", a); }
    json code(const json& a) override { return code::from_bridge(call("code", a)); }
    json trace_targets(const json& a) override { return call("trace.targets", a); }

    std::string method_at(uintptr_t address) override
    {
        std::lock_guard lock(m_call_mutex);
        if (!m_api.jit_info_table_find || !m_api.jit_info_get_method || !m_api.method_get_name || !m_api.method_get_class ||
            !m_api.class_get_name || !attach())
            return "";
        std::string name;
        guarded([&] {
            void* info = m_api.jit_info_table_find(m_domain, reinterpret_cast<void*>(address));
            void* method = info ? m_api.jit_info_get_method(info) : nullptr;
            if (method) name = std::string(m_api.class_get_name(m_api.method_get_class(method))) + "." + m_api.method_get_name(method);
        });
        return name.find(".runtime_invoke_") != std::string::npos ? "Unity itself" : name;
    }
    std::string class_id(const json& type) override { return ready() ? call("classid", type).value("id", "") : ""; }
    json discover(const json& a) override { return call("discover", a); }
    json menu(const json& a) override
    {
        if (ready() && a.value("op", "") == "display") return call("display", a);
        if (!ready()) return json{ { "installed", false }, { "error", "the Unity bridge is still starting" } };
        std::string op = a.value("op", "update");
        if (op == "cursor") return call("cursor", a);
        return call(op == "poll" ? "menu.poll" : "menu.update", a);
    }
    bool types(const types::Sink& sink) override
    {
        if (!ready()) return false;
        read_type_pages([&](int64_t from) { return call("types", { { "from", from } }); }, sink);
        return true;
    }
    std::string dump_folder() const override { return "mono"; }
    json dump(const std::filesystem::path& dir) override
    {
        if (!ready()) return json{ { "files", json::array() }, { "notes", { "the Unity bridge did not start, so only the native dump ran" } } };
        // The bridge writes assemblies.txt itself, next to the files made from types().
        return call("dump", { { "dir", util::narrow((dir / L"mono").wstring()) } });
    }

    void resolve_bindings() override
    {
        if (!ready()) return;  // the boot thread binds once the bridge is up
        bind_all();
    }

    json layout_dump() override
    {
        if (!ready()) return json::object();
        try {
            return call("layouts", { { "bindings", targets::section("unity") } });
        } catch (...) {
            return json::object();
        }
    }

    json read_ref(const json& r) override { return ready() ? soft("ref.read", { { "ref", expand_binding(r, "unity") } }) : json(); }
    json ref_owner(const json& r) override { return ready() ? call("ref.owner", { { "ref", expand_binding(r, "unity") } }) : json(); }
    bool write_ref(const json& r, const json& v) override
    {
        return ready() && ok(soft("ref.write", { { "ref", expand_binding(r, "unity") }, { "value", v } }));
    }
    json read_refs(const json& refs) override
    {
        json list = json::array();
        for (auto& r : refs) list.push_back(expand_binding(r, "unity"));
        json out = ready() ? soft("ref.many", { { "refs", list } }) : json();
        return out.is_array() ? out : json::array();
    }
    json locate(const json& args) override { return ready() ? call("locate", args) : json(); }
    json info() override { return ready() ? soft("info", json::object()) : json(); }

    // Throws with the bridge's reason, so the dashboard can say why a call did nothing.
    json call_ref(const json& r, const json& args) override
    {
        if (!ready()) throw std::runtime_error("Unity is not ready yet");
        return call("ref.call", { { "ref", expand_binding(r, "unity") }, { "args", args } });
    }
    bool skip_method(const json& r, bool on) override
    {
        return ready() && ok(soft("ref.skip", { { "ref", expand_binding(r, "unity") }, { "on", on } }));
    }

private:
    Api m_api;
    std::thread m_boot;
    std::atomic<bool> m_stop{ false };
    std::atomic<void*> m_handle{ nullptr };
    void* m_domain = nullptr;
    // Held across the bridge call, which may wait for the game thread. Taken after
    // the features and targets locks, never before them.
    main_thread::Mutex m_call_mutex;

    bool attach()
    {
        thread_local void* attached = nullptr;
        if (attached == m_domain) return true;
        if (!guarded([&] { m_api.thread_attach(m_domain); }).ok) return false;
        attached = m_domain;
        return true;
    }

    void* load_embedded(const char* res, const char* name)
    {
        auto data = detail::resource(res);
        if (!data || data->empty()) {
            log::warn("Unity", "embedded {} is missing", name);
            return nullptr;
        }
        int status = 0;
        void* img = nullptr;
        // need_copy = 1: Mono keeps its own copy of the bytes.
        guarded([&] { img = m_api.image_open_from_data(data->data(), (uint32_t)data->size(), 1, &status); });
        if (!img || status) {
            log::error("Unity", "opening {} failed (status {})", name, status);
            return nullptr;
        }
        void* a = nullptr;
        guarded([&] { a = m_api.assembly_load_from_full(img, name, &status, 0); });
        if (!a || status) {
            log::error("Unity", "loading {} failed (status {})", name, status);
            return nullptr;
        }
        log::info("Unity", "loaded {} ({} bytes)", name, data->size());
        return a;
    }

    void boot()
    {
        // Attaching before Unity loads its assemblies can crash, so wait for them.
        for (int i = 0; i < 1200 && !m_stop && !m_domain; i++) {
            m_domain = m_api.get_root_domain();
            if (!m_domain) Sleep(100);
        }
        if (!m_domain) return log::warn("Unity", "Mono root domain never appeared");
        for (int i = 0; i < 1200 && !m_stop && !m_api.image_loaded("UnityEngine.CoreModule"); i++) Sleep(100);
        if (m_stop) return;

        // Wait for the game's own code. Many games keep it in Assembly-CSharp, others
        // do not (Valheim uses assembly_valheim), so use the assemblies named in the
        // unity offsets and only wait briefly for the default.
        std::set<std::string> want;
        json sec = targets::section("unity");
        if (sec.is_object())
            for (auto& [name, e] : sec.items())
                if (e.is_object() && e.contains("assembly") && e["assembly"].is_string() && !e["assembly"].get<std::string>().empty())
                    want.insert(e["assembly"].get<std::string>());
        int limit = want.empty() ? 150 : 600;  // 15 or 60 seconds
        if (want.empty()) want.insert("Assembly-CSharp");
        std::vector<std::string> missing;
        for (int i = 0; i < limit && !m_stop; i++) {
            missing.clear();
            for (auto& a : want) if (!m_api.image_loaded(a.c_str())) missing.push_back(a);
            if (missing.empty()) break;
            Sleep(100);
        }
        if (m_stop) return;
        for (auto& a : missing) log::info("Unity", "{} is not loaded yet, starting without waiting for it", a);
        Sleep(750);  // a loaded image is not always safe to attach to right away
        if (!attach()) return log::error("Unity", "attaching to Mono crashed");

        if (m_api.image_loaded("0Harmony")) log::info("Unity", "0Harmony already loaded by another mod, using that copy");
        else if (!load_embedded("HARMONY", "0Harmony")) log::warn("Unity", "Harmony did not load, method skips stay off");

        void* bridge = load_embedded("BRIDGE", "LoatheBridge");
        if (!bridge) return;
        void* klass = m_api.class_from_name(m_api.assembly_get_image(bridge), "Loathe.Bridge", "Entry");
        void* start = klass ? m_api.class_get_method_from_name(klass, "Start", 0) : nullptr;
        void* handle = klass ? m_api.class_get_method_from_name(klass, "Handle", 1) : nullptr;
        if (!start || !handle) return log::error("Unity", "Loathe.Bridge.Entry not found in the bridge");

        void* exc = nullptr;
        if (!guarded([&] { m_api.runtime_invoke(start, nullptr, nullptr, &exc); }).ok || exc)
            return log::error("Unity", "the bridge failed to start: {}", exc ? describe(exc) : "crash");
        m_handle = handle;
        log::info("Unity", "bridge is up");
        hook_game_thread();
        bind_all();
    }

    void bind_all()
    {
        json sec = targets::section("unity");
        if (sec.empty()) return;
        json res;
        try {
            res = call("bindings", { { "bindings", sec } });
        } catch (const std::exception& e) {
            log::error("Unity", "binding check failed: {}", e.what());
            return;
        }
        std::map<std::string, int> counts;
        for (auto& r : res.value("targets", json::array())) {
            targets::Target t;
            t.name = r.value("name", "");
            t.section = "unity";
            std::string st = r.value("status", "broken");
            t.status = st == "ok" ? targets::Status::Ok : st == "healed" ? targets::Status::Healed : st == "pending" ? targets::Status::Pending : targets::Status::Broken;
            t.via = r.value("via", "");
            t.reason = r.value("reason", "");
            t.extra = r.value("extra", json::object());
            if (r.contains("entry") && st != "pending" && st != "broken") t.extra["entry"] = r["entry"];
            for (auto& c : r.value("candidates", json::array())) {
                targets::Candidate cand;
                cand.note = c.value("note", "");
                cand.votes = 1;
                cand.strong = true;
                if (r.contains("entry")) cand.entry = r["entry"];
                t.candidates.push_back(cand);
            }
            counts[st]++;
            targets::report(t);
        }
        log::info("Unity", "Bindings: {} ok, {} healed, {} need you, {} broken", counts["ok"], counts["healed"], counts["pending"],
                  counts["broken"]);
    }

    std::string describe(void* exc)
    {
        void* inner = nullptr;
        void* s = m_api.object_to_string ? m_api.object_to_string(exc, &inner) : nullptr;
        char* text = s ? m_api.string_to_utf8(s) : nullptr;
        std::string out = text ? text : "managed exception";
        if (text && m_api.free) m_api.free(text);
        return out;
    }

    // One request to the bridge. Throws with the bridge's error text.
    json call(const std::string& op, const json& args)
    {
        void* handle = m_handle;
        if (!handle) throw std::runtime_error("the Unity bridge is still starting");
        std::lock_guard lock(m_call_mutex);
        if (!attach()) throw std::runtime_error("could not attach this thread to Mono");
        main_thread::Call sent;
        std::string req = json{ { "op", op }, { "args", args }, { "call", sent.id } }.dump(-1, ' ', false, json::error_handler_t::replace);
        void* exc = nullptr;
        void* ret = nullptr;
        auto g = guarded([&] {
            void* s = m_api.string_new(m_domain, req.c_str());
            void* argv[1] = { s };
            ret = m_api.runtime_invoke(handle, nullptr, argv, &exc);
        });
        if (!g.ok) throw std::runtime_error("the bridge crashed: " + exception_name(g.code));
        if (exc) throw std::runtime_error(describe(exc));
        char* text = ret ? m_api.string_to_utf8(ret) : nullptr;
        std::string s = text ? text : "{}";
        if (text && m_api.free) m_api.free(text);
        json out = json::parse(s, nullptr, false);
        if (out.is_discarded()) throw std::runtime_error("the bridge sent bad JSON");
        if (out.contains("error")) throw std::runtime_error(out["error"].get<std::string>());
        return out.value("result", json());
    }

    // Lets the runtime run the bridge's queue while the game thread waits for a lock.
    // A bridge that does not know this keeps working without it.
    void hook_game_thread()
    {
        try {
            call("gamethread", { { "hook", std::to_string(reinterpret_cast<uintptr_t>(&main_thread::bridge_event)) } });
        } catch (const std::exception& e) {
            log::debug("Unity", "game thread calls may stall: {}", e.what());
            return;
        }
        main_thread::set_drain([this] { drain(); });
    }

    // Only ever on the game thread, which Mono already knows. Skips m_call_mutex: its
    // holder may be the one waiting for these jobs.
    void drain()
    {
        void* handle = m_handle;
        if (!handle) return;
        void* exc = nullptr;
        guarded([&] {
            void* argv[1] = { m_api.string_new(m_domain, "drain") };
            m_api.runtime_invoke(handle, nullptr, argv, &exc);
        });
    }

    static bool ok(const json& j) { return j.is_object() && j.value("ok", false); }

    // Feature calls must never throw.
    json soft(const std::string& op, const json& args)
    {
        try {
            return call(op, args);
        } catch (const std::exception&) {
            return json();
        }
    }
};

}

std::unique_ptr<Engine> make_unity_mono(void* mono) { return std::make_unique<MonoEngine>(static_cast<HMODULE>(mono)); }

}
