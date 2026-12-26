// .NET (CoreCLR) games: Godot 4 C# games and other games built on .NET 5 or newer.
// Seer never starts .NET itself. It waits for the game to start it, then asks
// coreclr.dll for its host interface and runs the embedded C# bridge
// (LoatheBridgeNet.dll) in the game's runtime. The bridge is the same code as the
// Unity Mono bridge, built with SEER_DOTNET, so every explorer feature works the same.
#include "core/internal.hpp"
#include "core/main_thread.hpp"
#include "engines/bridge_file.hpp"
#include "engines/bridge_world.hpp"
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "loathe/guard.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/targets.hpp"
#include "self/code.hpp"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;

namespace loathe::engines {

namespace {

// ICLRRuntimeHost4 from mscoree.h. Only the slots we call are typed.
const GUID kIID_ICLRRuntimeHost4 = { 0x64F6D366, 0xD7C2, 0x4F1F, { 0xB4, 0xB2, 0xE8, 0x16, 0x0C, 0xAC, 0x43, 0xAF } };
constexpr int kExecuteInDefaultAppDomain = 11;  // IUnknown (3) + Start .. ExecuteApplication (8)
constexpr HRESULT kClrNotAvailable = (HRESULT)0x80131023;  // HOST_E_CLRNOTAVAILABLE: not started yet

using GetHostFn = HRESULT(STDAPICALLTYPE*)(REFIID, void**);
using ExecuteFn = HRESULT(STDMETHODCALLTYPE*)(void*, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, DWORD*);
using HandleFn = char*(__stdcall*)(const char*, int);
using FreeFn = void(__stdcall*)(char*);

const char* kSection = "dotnet";

class DotnetEngine : public BridgeWorld
{
public:
    explicit DotnetEngine(std::string label) : m_label(std::move(label))
    {
        m_boot = std::thread([this] {
            try {
                boot();
            } catch (const std::exception& e) {
                log::error(".NET", "bridge start failed: {}", e.what());
            } catch (...) {
                log::error(".NET", "bridge start failed");
            }
        });
    }

    ~DotnetEngine() override
    {
        m_stop = true;
        if (m_boot.joinable()) m_boot.join();
    }

    std::string id() const override { return "dotnet"; }
    std::string label() const override { return m_label; }
    bool ready() const override { return m_handle.load() != nullptr; }
    json info() const override { return { { "runtime", "coreclr" }, { "bridge", ready() } }; }

    json menu(const json& a) override
    {
        if (ready() && a.value("op", "") == "display") return call("display", a);
        if (a.value("op", "") == "cursor") return call("cursor", a);
        return call(a.value("op", "update") == "poll" ? "menu.poll" : "menu.update", a);
    }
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
    std::string class_id(const json& type) override { return ready() ? call("classid", type).value("id", "") : ""; }
    json discover(const json& a) override { return call("discover", a); }
    bool types(const types::Sink& sink) override
    {
        if (!ready()) return false;
        read_type_pages([&](int64_t from) { return call("types", { { "from", from } }); }, sink);
        return true;
    }
    std::string dump_folder() const override { return "dotnet"; }
    json dump(const fs::path& dir) override
    {
        if (!ready()) return json{ { "files", json::array() }, { "notes", { "the .NET bridge did not start, so only the native dump ran" } } };
        return call("dump", { { "dir", util::narrow((dir / L"dotnet").wstring()) } });
    }

    void resolve_bindings() override
    {
        if (ready()) bind_all();
    }

    json layout_dump() override
    {
        if (!ready()) return json::object();
        try {
            return call("layouts", { { "bindings", targets::section(kSection) } });
        } catch (...) {
            return json::object();
        }
    }

    json read_ref(const json& r) override { return ready() ? soft("ref.read", { { "ref", expand_binding(r, kSection) } }) : json(); }
    json ref_owner(const json& r) override { return ready() ? call("ref.owner", { { "ref", expand_binding(r, kSection) } }) : json(); }
    bool write_ref(const json& r, const json& v) override
    {
        return ready() && ok(soft("ref.write", { { "ref", expand_binding(r, kSection) }, { "value", v } }));
    }
    json read_refs(const json& refs) override
    {
        json list = json::array();
        for (auto& r : refs) list.push_back(expand_binding(r, kSection));
        json out = ready() ? soft("ref.many", { { "refs", list } }) : json();
        return out.is_array() ? out : json::array();
    }
    json locate(const json& args) override { return ready() ? call("locate", args) : json(); }
    json info() override { return ready() ? soft("info", json::object()) : json(); }
    json call_ref(const json& r, const json& args) override
    {
        if (!ready()) throw std::runtime_error(".NET is not ready yet");
        return call("ref.call", { { "ref", expand_binding(r, kSection) }, { "args", args } });
    }
    bool skip_method(const json& r, bool on) override
    {
        return ready() && ok(soft("ref.skip", { { "ref", expand_binding(r, kSection) }, { "on", on } }));
    }

private:
    std::string m_label;
    std::thread m_boot;
    std::atomic<bool> m_stop{ false };
    std::atomic<HandleFn> m_handle{ nullptr };
    FreeFn m_free = nullptr;
    // Held across the bridge call, which may wait for the game thread. Taken after
    // the features and targets locks, never before them.
    main_thread::Mutex m_call_mutex;

    bool wait(int ms)
    {
        for (int i = 0; i < ms / 100 && !m_stop; i++) Sleep(100);
        return !m_stop;
    }

    void boot()
    {
        // The game starts .NET when it is ready, which can be a while after launch.
        HMODULE clr = nullptr;
        for (int i = 0; !m_stop && !(clr = GetModuleHandleW(L"coreclr.dll")); i++) {
            if (i == 600) log::info(".NET", "Still waiting for the game to start .NET");
            Sleep(250);
        }
        if (!clr) return;
        auto get_host = reinterpret_cast<GetHostFn>(GetProcAddress(clr, "GetCLRRuntimeHost"));
        if (!get_host) return log::error(".NET", "coreclr.dll has no GetCLRRuntimeHost, the explorer stays off");
        log::info(".NET", "coreclr.dll loaded, waiting for the runtime to start");
        if (!wait(2000)) return;

        auto bytes = detail::resource("BRIDGE_NET");
        if (!bytes || bytes->empty()) return log::warn(".NET", "the embedded .NET bridge is missing");
        wchar_t tmp[MAX_PATH];
        DWORD n = GetTempPathW(MAX_PATH, tmp);
        fs::path file = write_bridge(n ? fs::path(std::wstring(tmp, n)) / L"Seer" : paths::data_dir(), *bytes);
        if (file.empty()) return log::error(".NET", "could not write the bridge to the temp folder");

        void* host = nullptr;
        auto g = guarded([&] { get_host(kIID_ICLRRuntimeHost4, &host); });
        if (!g.ok || !host) return log::error(".NET", "coreclr did not give us its host interface");

        // Boot writes the Handle and Free function pointers into this table.
        static void* table[2] = { nullptr, nullptr };
        std::wstring arg = std::format(L"{:x}", reinterpret_cast<uintptr_t>(table));
        auto execute = reinterpret_cast<ExecuteFn>((*reinterpret_cast<void***>(host))[kExecuteInDefaultAppDomain]);
        HRESULT hr = E_FAIL;
        DWORD ret = 0;
        // The runtime may still be starting: retry for up to a minute.
        for (int i = 0; i < 120 && !m_stop; i++) {
            auto r = guarded([&] { hr = execute(host, file.c_str(), L"Loathe.Bridge.NetEntry", L"Boot", arg.c_str(), &ret); });
            if (!r.ok) return log::error(".NET", "starting the bridge crashed: {}", exception_name(r.code));
            if (hr != kClrNotAvailable) break;
            Sleep(500);
        }
        if (FAILED(hr) || ret != 1 || !table[0] || !table[1])
            return log::error(".NET", "the bridge did not start (0x{:08x}, {})", (uint32_t)hr, ret);
        m_free = reinterpret_cast<FreeFn>(table[1]);
        m_handle = reinterpret_cast<HandleFn>(table[0]);
        log::info(".NET", "bridge is up ({})", m_label);
        hook_game_thread();
        bind_all();
    }

    void bind_all()
    {
        json sec = targets::section(kSection);
        if (sec.empty()) return;
        json res;
        try {
            res = call("bindings", { { "bindings", sec } });
        } catch (const std::exception& e) {
            log::error(".NET", "binding check failed: {}", e.what());
            return;
        }
        std::map<std::string, int> counts;
        for (auto& r : res.value("targets", json::array())) {
            targets::Target t;
            t.name = r.value("name", "");
            t.section = kSection;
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
        log::info(".NET", "Bindings: {} ok, {} healed, {} need you, {} broken", counts["ok"], counts["healed"], counts["pending"], counts["broken"]);
    }

    // One request to the bridge. Throws with the bridge's error text.
    json call(const std::string& op, const json& args)
    {
        HandleFn handle = m_handle;
        if (!handle) throw std::runtime_error("the .NET bridge is still starting");
        std::lock_guard lock(m_call_mutex);
        main_thread::Call sent;
        std::string req = json{ { "op", op }, { "args", args }, { "call", sent.id } }.dump(-1, ' ', false, json::error_handler_t::replace);
        char* reply = nullptr;
        auto g = guarded([&] { reply = handle(req.data(), (int)req.size()); });
        if (!g.ok) throw std::runtime_error("the bridge crashed: " + exception_name(g.code));
        std::string s = reply ? reply : "{}";
        if (reply) m_free(reply);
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
            log::debug(".NET", "game thread calls may stall: {}", e.what());
            return;
        }
        main_thread::set_drain([this] { drain(); });
    }

    // Only ever on the game thread. Skips m_call_mutex: its holder may be the one
    // waiting for these jobs.
    void drain()
    {
        HandleFn handle = m_handle;
        if (!handle) return;
        guarded([&] {
            if (char* reply = handle("drain", 5)) m_free(reply);
        });
    }

    static bool ok(const json& j) { return j.is_object() && j.value("ok", false); }

    json soft(const std::string& op, const json& args)
    {
        try {
            return call(op, args);
        } catch (const std::exception&) {
            return json();
        }
    }
};

bool file_exists(const fs::path& p)
{
    std::error_code ec;
    return fs::exists(p, ec);
}

}

// .NET files next to the exe, in Godot's data_<name>_windows_<arch> folder (exported
// games), or Godot's GodotSharp folder (editor builds). Checked by file, since the
// game may not have started .NET yet.
bool has_dotnet()
{
    if (GetModuleHandleW(L"coreclr.dll") || GetModuleHandleW(L"hostfxr.dll")) return true;
    fs::path exe = paths::exe_path();
    fs::path dir = exe.parent_path();
    fs::path config = dir / (exe.stem().wstring() + L".runtimeconfig.json");
    if (file_exists(dir / L"coreclr.dll") || file_exists(dir / L"hostfxr.dll") || file_exists(config)) return true;
    if (file_exists(dir / L"GodotSharp" / L"Api")) return true;  // Godot .NET editor builds
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        std::wstring name = it->path().filename().wstring();
        if (name.rfind(L"data_", 0) != 0) continue;
        if (file_exists(it->path() / L"hostfxr.dll") || file_exists(it->path() / L"GodotSharp.dll") || file_exists(it->path() / L"coreclr.dll"))
            return true;
    }
    return false;
}

std::unique_ptr<Engine> make_dotnet(const std::string& label) { return std::make_unique<DotnetEngine>(label); }

}
