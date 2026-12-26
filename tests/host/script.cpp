// Lua scripts: the seer API on a fake engine, every way out of the sandbox a script might try, the
// limits, and who turns a script on. Run with "player" for the exported-menu half.
#include "core/internal.hpp"
#include "self/self.hpp"
#include <loathe/engine.hpp>
#include <loathe/features.hpp>
#include <loathe/files.hpp>
#include <loathe/menu.hpp>
#include <loathe/paths.hpp>
#include <loathe/script.hpp>
#include <loathe/util.hpp>
#include <loathe/world.hpp>

#include <windows.h>

#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>

using loathe::json;
namespace script = loathe::script;
namespace features = loathe::features;
namespace menu = loathe::menu;
namespace self = loathe::self;
namespace paths = loathe::paths;
namespace detail = loathe::detail;

namespace {
int g_failed = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) printf("FAILED: %s\n", what.c_str()), fflush(stdout), g_failed = 1;
}
template <class F> bool until(F&& f, int ms = 8000)
{
    for (const ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(5))
        if (f()) return true;
    return f();
}

json value_row(const char* name, const json& value, const char* link = nullptr)
{
    json r = { { "name", name }, { "type", "any" }, { "value", value }, { "kind", link ? "link" : "field" }, { "editable", true } };
    if (link) r["link"] = link;
    return r;
}
json method_row(const char* name) { return { { "name", name }, { "type", "void" }, { "value", nullptr }, { "kind", "method" }, { "editable", false } }; }

struct Object { json chain; std::map<std::string, json> rows; };

struct Fake : loathe::Engine
{
    std::string kind;
    std::map<std::string, Object> objects;
    std::map<std::string, std::pair<std::string, std::vector<std::string>>> known;  // class name -> class page, objects
    std::vector<std::string> calls;  // "id.member args" for everything that ran or was written
    std::mutex lock;

    explicit Fake(std::string k) : kind(std::move(k)) {}
    std::string id() const override { return kind; }
    std::string label() const override { return kind; }
    json tree(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    json script_chain(const json& a) override
    {
        std::lock_guard l(lock);
        auto it = objects.find(a.value("id", ""));
        return it == objects.end() ? json() : it->second.chain;
    }
    json script_find(const json& a) override
    {
        std::lock_guard l(lock);
        auto it = known.find(a.value("name", ""));
        if (it == known.end()) return nullptr;
        json list = json::array();
        for (auto& o : it->second.second)
            if (list.size() < a.value("limit", size_t{ 1 })) list.push_back({ { "id", o }, { "name", o } });
        return { { "type", it->second.first }, { "objects", list } };
    }
    json inspect(const json& a) override
    {
        std::lock_guard l(lock);
        json rows = json::array();
        for (auto& [name, row] : objects.at(a.value("id", "")).rows) rows.push_back(row);
        return { { "sections", json::array({ { { "name", "All" }, { "members", rows } } }) } };
    }
    json set(const json& a) override
    {
        std::lock_guard l(lock);
        const std::string id = a.value("id", ""), member = a.value("member", "");
        calls.push_back(id + "." + member + "=" + a["value"].dump());
        objects.at(id).rows.at(member)["value"] = a["value"];
        return { { "value", a["value"] } };
    }
    json invoke(const json& a) override
    {
        std::lock_guard l(lock);
        const std::string id = a.value("id", ""), member = a.value("member", "");
        calls.push_back(id + "." + member + " " + a["args"].dump());
        if (member == "Heal") return { { "result", a["args"].empty() ? json(1) : a["args"][0] } };
        if (member == "GetType") return { { "result", "System.RuntimeType" }, { "link", "type" } };
        if (member == "Friend") return { { "result", "Bob" }, { "link", "friend" } };
        if (member == "Leak") return { { "result", "@0x1234abcd" } };
        if (member == "Address") return { { "result", "uobj:0x1234abcd" } };
        if (member == "Fail") throw std::runtime_error("no luck at 0x1234abcd");
        return { { "result", nullptr } };
    }
    bool world_camera(loathe::world::Camera& c) override
    {
        c.ok = true;
        c.right[0] = 1, c.up[1] = 1, c.forward[2] = 1;
        return true;
    }
    json world_player() override { return { { "pos", { 1, 2, 3 } }, { "map", "Town" } }; }
    size_t count() { std::lock_guard l(lock); return calls.size(); }
    std::string last() { std::lock_guard l(lock); return calls.empty() ? "" : calls.back(); }
};

const json kObject = "System.Object";
Fake g_game("unity"), g_unreal("unreal"), g_godot("godot");

void build_world()
{
    auto& o = g_game.objects;
    o["p1"] = { { "Game.Player", "UnityEngine.MonoBehaviour", "UnityEngine.Component", "UnityEngine.Object", kObject }, {} };
    for (auto& row : { value_row("health", 40), value_row("title", "Hero"), value_row("friend", "Bob", "friend"), value_row("file", "x", "file"),
                       value_row("mystery", "?", "mystery"), method_row("Heal"), method_row("GetType"), method_row("Friend"), method_row("Leak"),
                       method_row("Address"), method_row("Fail"), method_row("SendMessage"), method_row("Invoke") })
        o["p1"].rows[row["name"]] = row;
    o["friend"] = { { "Game.Friend", kObject }, { { "level", value_row("level", 3) } } };
    o["cls:Player"] = { o["p1"].chain, { { "count", value_row("count", 7) } } };
    g_game.known["Player"] = { "cls:Player", { "p1", "friend" } };
    g_game.known["Game.Player"] = g_game.known["Player"];
    auto blocked = [&](const char* id, const char* name, json chain) {
        chain.push_back(kObject);
        o[id] = { chain, { { "x", value_row("x", 1) }, { "OpenURL", method_row("OpenURL") } } };
        g_game.known[name] = { id, { id } };
    };
    blocked("file", "System.IO.File", { "System.IO.File" });
    blocked("process", "System.Diagnostics.Process", { "System.Diagnostics.Process", "System.ComponentModel.Component" });
    blocked("type", "System.RuntimeType", { "System.RuntimeType", "System.Reflection.TypeInfo", "System.Type" });
    blocked("app", "UnityEngine.Application", { "UnityEngine.Application" });
    // A game's own class that inherits from a blocked one.
    blocked("sneaky", "Game.Downloader", { "Game.Downloader", "System.Net.WebClient" });
    o["mystery"] = { nullptr, { { "x", value_row("x", 1) } } };
    g_game.known["Game.Mystery"] = { "mystery", { "mystery" } };

    g_unreal.objects["pc"] = { { "PlayerController", "Controller", "Actor", "Object" }, { { "ConsoleCommand", method_row("ConsoleCommand") }, { "Health", value_row("Health", 9) } } };
    g_unreal.objects["ksl"] = { { "KismetSystemLibrary", "BlueprintFunctionLibrary", "Object" }, {} };
    g_unreal.known["MyController"] = { "", { "pc" } };
    g_unreal.known["KismetSystemLibrary"] = { "", { "ksl" } };
    g_godot.objects["os"] = { { "OS", "Object" }, {} };
    g_godot.objects["node"] = { { "Node", "Object" }, { { "set_script", method_row("set_script") }, { "script", value_row("script", "res://a.gd") } } };
    g_godot.known["GodotOS"] = { "", { "os" } };
    g_godot.known["Level"] = { "", { "node" } };
}

uint64_t g_seen = 0;
std::string g_logs;
// Runs text until it logs "done", errors or ends, and returns what it logged. The script keeps running.
std::string start(const std::string& text, int ms = 9000)
{
    g_seen = script::log_since(0)["next"].get<uint64_t>();
    g_logs.clear();
    try {
        script::run(text, "t");
    } catch (const std::exception& e) {
        return std::string("refused: ") + e.what();
    }
    until([&] {
        const json got = script::log_since(g_seen);
        g_seen = got["next"].get<uint64_t>();
        bool over = false;
        for (auto& l : got["lines"]) {
            g_logs += l["level"].get<std::string>() + (l.contains("line") ? " " + std::to_string(l["line"].get<int>()) : "") + ": " + l["text"].get<std::string>() + "\n";
            const std::string said = l["text"];
            over = over || l["level"] == "error" || (said.size() >= 4 && said.compare(said.size() - 4, 4, "done") == 0);
        }
        return over || got["running"].empty();
    }, ms);
    return g_logs;
}
bool running(const std::string& id)
{
    const json now = script::log_since(0);
    for (auto& r : now["running"])
        if (r == id) return true;
    return false;
}
void stop_all()
{
    const json now = script::log_since(0);
    for (auto& r : now["running"]) script::stop(r);
    check(until([] { return script::log_since(0)["running"].empty(); }), "scripts did not stop");
}
void expect(const std::string& code, const std::string& want)
{
    const std::string got = start(code);
    check(got.find(want) != std::string::npos, code + "\n  wanted: " + want + "\n  got: " + got);
    stop_all();
}

void api()
{
    expect("local h = seer.find('Player.health') seer.log(seer.get(h)) seer.set(h, 100) seer.log(seer.get(h), 'done')", "info: 40\ninfo: 100  done");
    expect("local p = seer.find('Player') seer.log(p, seer.get(p, 'title'), seer.get(p)) seer.log('done')", "p1  Hero  p1");
    expect("seer.log(seer.call(seer.find('Player.Heal'), 5), seer.call(seer.find('Player'), 'Heal')) seer.log('done')", "5  1");
    expect("seer.log(seer.get(seer.find('Game.Player.health')), 'done')", "100  done");
    expect("seer.log(seer.get(seer.get(seer.find('Player.friend')), 'level')) seer.log(seer.get(seer.call(seer.find('Player'), 'Friend'), 'level'), 'done')", "info: 3\ninfo: 3  done");
    expect("seer.log(seer.get(seer.find(seer.find('Player'), 'count')), 'done')", "7  done");  // a static member, from the class page
    expect("local t = seer.all('Player') seer.log(#t, tostring(t[1]), seer.get(t[2], 'level'), 'done')", "2  p1  3  done");
    expect("local v, why = seer.find('Nothing.here') seer.log(v, why) seer.log('done')", "nil  Nothing.here was not found");
    expect("seer.get(seer.find('Nothing'))", "expected a game value");
    expect("seer.set(seer.find('Player.health'), {1,2,3}) seer.log('done')", "done");
    check(g_game.last() == "p1.health=[1.0,2.0,3.0]" || g_game.last() == "p1.health=[1,2,3]", "vector argument: " + g_game.last());
    expect("\nlocal x = 1\nseer.call(seer.find('Player'), 'Fail')", "error 3: no luck at ?");
    expect("local a\n\nprint(a.b)", "error 3: ");
    expect("print('hello', 2, nil, true) print('done')", "hello  2  nil  true");

    std::string said;
    script::on_notify([&](const std::string& t) { said = t; });
    expect("seer.notify('Healed') seer.log('done')", "done");
    check(said == "Healed", "notify: " + said);
    script::on_notify(nullptr);

    expect("local n = 0 seer.every(0.05, function() n = n + 1 if n == 3 then seer.log('done') end end)", "done");
    expect("seer.on_key('H', function() end) seer.log('done')", "done");
    expect("seer.on_key('Nope', function() end)", "not a key name");

    expect("local c = seer.world.camera() seer.log(c.pos.x, c.fov) local p = seer.world.player() seer.log(p.x, p.y, p.z, p.map)\n"
           "local x, y = seer.world.project(0, 0, 10) seer.log(x ~= nil, y ~= nil, seer.world.project({x=0, y=0, z=-10})) seer.log('done')",
           "0.0  60.0\ninfo: 1.0  2.0  3.0  Town\ninfo: true  true  nil");

    script::set_screen(800, 600);
    start("seer.draw(function(d) d:text(1, 2, 'hi', '#ff0000') d:box(1, 2, 3, 4) d:line(0, 0, d.width, d.height) d:circle(5, 5, 2, '#00ff00')\n"
          "for i = 1, 600 do d:box(i, 0, 1, 1) end end) seer.log('done')");
    check(until([] { return script::latest_shapes()->size() == 500; }), "shapes: " + std::to_string(script::latest_shapes()->size()));
    {
        const auto shapes = script::latest_shapes();
        const auto& s = *shapes;
        check(s.size() > 3 && s[0].kind == script::Shape::Text && s[0].text == "hi" && s[0].color == 0xff0000 && s[2].c == 800 && s[3].color == 0x00ff00, "shape contents");
    }
    stop_all();
    check(until([] { return script::latest_shapes()->empty(); }), "a stopped script keeps drawing");

    start("seer.menu.button('Go', function() seer.log('pressed') end)\n"
          "seer.menu.toggle('On', function(on) seer.log('toggle', on) end)\n"
          "seer.menu.slider('Speed', 0, 10, 5, function(v) seer.log('slider', v) end) seer.log('done')");
    check(until([] { return script::latest_rows()->size() == 3; }), "rows: " + script::latest_rows()->dump());
    const json rows = *script::latest_rows();
    check(rows.size() == 3 && rows[0]["kind"] == "button" && rows[2]["value"] == 5 && rows[2]["max"] == 10, "row contents: " + rows.dump());
    if (rows.size() == 3) {
        script::act(rows[0]["id"]);
        script::act(rows[1]["id"], true);
        script::act(rows[2]["id"], 99);
        script::act("7:t");
        script::act("junk");
        check(until([] { return script::log_since(g_seen)["lines"].dump().find("slider  10.0") != std::string::npos; }), "controls: " + script::log_since(g_seen).dump());
        const std::string out = script::log_since(g_seen)["lines"].dump();
        check(out.find("pressed") != std::string::npos && out.find("toggle  true") != std::string::npos, "controls: " + out);
    }
    stop_all();
    check(until([] { return script::latest_rows()->empty(); }), "a stopped script keeps its rows");

    static float speed = 1;
    features::add({ { "name", "Speed" }, { "kind", "freeze" }, { "value", 2 }, { "value_type", "float" },
                    { "target", { { "type", "address" }, { "address", loathe::util::hex((uintptr_t)&speed) } } } });
    auto feature = [] { return features::snapshot().at(0); };
    start("local f = seer.feature('Speed') f:set(6) f:on() seer.log('done')");
    check(feature().enabled && feature().value == 6, "feature not switched");
    stop_all();
    check(until([&] { return !feature().enabled && feature().value == 2; }), "a stopped script keeps its feature");
    expect("seer.feature('Nope')", "there is no feature called Nope");
}

void escapes()
{
    expect("seer.log(load, loadfile, dofile, require, collectgarbage, io, os, debug, package, xpcall, string.dump, coroutine.close) seer.log('done')",
           "nil  nil  nil  nil  nil  nil  nil  nil  nil  nil  nil  nil");
    check(script::check("\x1bLua junk")["ok"] == false, "bytecode was accepted");
    expect("\x1bLua", "refused");
    expect("local p = seer.find('Player') seer.log(getmetatable(p), getmetatable(''), 'done')", "false  false  done");
    expect("setmetatable(seer.find('Player'), {})", "table expected");
    expect("seer.log(tostring({}), tostring(print), tostring(coroutine.create(print)), string.format('%s|%s', {}, print), 'done')",
           "table  function  thread  table|function  done");
    expect("string.format('%p', {})", "%p is not available");
    expect("string.format('%-10p', {})", "%p is not available");
    expect("setmetatable({}, {__gc = function() while true do end end})", "can not use __gc");
    expect("local x <close> = setmetatable({}, {__close = print})", "can not use __close");
    check(script::check("x = ")["line"] == 1, "syntax error line");
    check(script::check("a = 1\nb = (")["ok"] == false && script::check("a = 1\nb = (")["line"] == 2, "syntax error on line 2");
    check(script::check("return 1")["ok"] == true, "good script");
    check(script::check(std::string(201 * 1024, ' '))["ok"] == false, "too long");

    const char* no = "not allowed";
    expect("seer.find('System.IO.File')", no);
    expect("seer.find('System.IO.File.x')", no);
    expect("seer.all('System.Diagnostics.Process')", no);
    expect("seer.find('UnityEngine.Application.OpenURL')", no);
    expect("seer.find('Game.Downloader')", no);
    expect("seer.find('Game.Mystery')", "can not tell what kind");
    expect("seer.log(seer.call(seer.find('Player'), 'GetType'), 'done')", "nil  done");  // reflection through a returned Type
    expect("seer.log(seer.get(seer.find('Player.file')), seer.get(seer.find('Player.mystery')), 'done')", "nil  nil  done");
    expect("local p = seer.find('Player') seer.log(seer.call(p, 'Leak'), seer.call(p, 'Address'), 'done')", "nil  nil  done");
    expect("seer.call(seer.find('Player'), 'SendMessage', 'Quit')", no);
    expect("seer.call(seer.find('Player'), 'Invoke', 'Quit', 1)", no);
    expect("seer.set(seer.find('Player.title'), 'obj:0x41414141')", "can not be given");
    expect("seer.call(seer.find('Player'), 'Heal', '0x41414141')", "can not be given");
    expect("seer.call(seer.find('Player'), 'Heal', seer.find('Player'))", "only numbers, text");
    for (auto& call : g_game.calls)
        check(call.find("SendMessage") == std::string::npos && call.find("Invoke") == std::string::npos && call.find("41414141") == std::string::npos, "reached the game: " + call);

    script::test_engines({ &g_unreal });
    expect("seer.call(seer.find('MyController'), 'ConsoleCommand', 'quit')", no);
    expect("seer.find('MyController.ConsoleCommand')", no);
    expect("seer.find('KismetSystemLibrary')", no);
    expect("seer.log(seer.get(seer.find('MyController.Health')), 'done')", "9  done");
    script::test_engines({ &g_godot });
    expect("seer.find('GodotOS')", no);
    expect("seer.call(seer.find('Level'), 'set_script', 'x')", no);
    expect("seer.set(seer.find('Level'), 'script', 'res://b.gd')", no);
    check(g_unreal.count() == 0 && g_godot.count() == 0, "a refused call ran");
    script::test_engines({ &g_game });

    auto refused = [](const char* engine, std::initializer_list<const char*> chain, const char* member = "") {
        json c = json::array();
        for (auto* n : chain) c.push_back(n);
        return script::refusal(engine, c, member) != nullptr;
    };
    for (const char* name : { "System.IO.StreamWriter", "System.Net.Sockets.Socket", "System.Reflection.MethodInfo", "System.Runtime.InteropServices.Marshal",
                              "System.Threading.Thread", "Microsoft.Win32.Registry", "System.Security.Cryptography.Aes", "System.Type", "System.Activator",
                              "System.AppDomain", "System.Environment", "System.Environment+SpecialFolder", "System.Delegate", "System.IO.File[]",
                              "System.Linq.Expressions.Expression", "System.Xml.XmlDocument", "Mono.Unix.Native.Syscall", "Newtonsoft.Json.JsonConvert",
                              "UnityEngine.Networking.UnityWebRequest", "UnityEngine.WWW", "UnityEngine.AssetBundle", "UnityEditor.AssetDatabase",
                              "UnityEngine.PlayerPrefs", "UnityEngine.Video.VideoPlayer", "ES3File", "Photon.Pun.PhotonNetwork", "LoatheBridge.Refs" })
        check(refused("unity", { name }), std::string("allowed ") + name);
    for (const char* name : { "Game.Player", "System.Collections.Generic.List`1[[System.Int32, mscorlib]]", "System.Int32", "System.String[]", "UnityEngine.Time",
                              "UnityEngine.ApplicationSettings", "Systems.Health" })
        check(!refused("unity", { name, "System.Object" }), std::string("refused ") + name);
    for (const char* name : { "OS", "_OS", "FileAccess", "DirAccess", "HTTPRequest", "HTTPClient", "GDScript", "Script", "ResourceLoader", "ResourceSaver", "Expression", "ClassDB" })
        check(refused("godot", { name, "Object" }), std::string("allowed Godot ") + name);
    check(refused("dotnet", { "Godot.OS", "Godot.GodotObject" }) && refused("dotnet", { "Godot.Node" }, "SetScript") && refused("dotnet", { "Godot.HttpRequest" }), "Godot C#");
    check(refused("godot", { "res://me.gd", "Node", "Object" }, "call_deferred") && !refused("godot", { "Node", "Object" }, "queue_free"), "Godot members");
    check(refused("unreal", { "Object" }, "LaunchURL") && refused("unreal", { "PlayerController" }, "ClientTravel") && refused("unreal", { "GameplayStatics" }, "DeleteGameInSlot"), "Unreal members");
    check(refused("unity", {}) && script::refusal("unity", nullptr, "") && script::refusal("unity", json::array({ 1 }), ""), "unknown class allowed");
}

void limits()
{
    auto ends = [](const std::string& code, const char* why) {
        const ULONGLONG from = GetTickCount64();
        const std::string got = start(code, 15000);
        check(got.find(why) != std::string::npos, code + "\n  wanted: " + why + "\n  got: " + got);
        check(GetTickCount64() - from < 12000, "took " + std::to_string(GetTickCount64() - from) + " ms: " + code);
        check(until([] { return !running("t"); }), "still running: " + code);
    };
    ends("while true do end", "error 1: took too long");
    ends("while true do pcall(function() while true do end end) end", "took too long");
    ends("local function f() pcall(function() while true do end end) f() end pcall(f) while true do end", "took too long");
    ends("coroutine.wrap(function() while true do end end)()", "took too long");
    ends("while true do coroutine.resume(coroutine.create(function() while true do end end)) end", "took too long");
    // Many short coroutines, none of which lives long enough to be counted.
    ends("local function f(d) if d > 0 then for i = 1, 20 do coroutine.wrap(f)(d - 1) end end end f(12)", "took too long");
    ends("string.rep('x', 1000000000)", "too large");
    ends("string.rep('', 1000000000000000)", "too large");
    ends("string.find(string.rep('a', 100000), '.-.-.-.-b')", "could take too long");
    ends("string.gsub(string.rep('a', 5000), 'a*a*a*b', '')", "could take too long");
    ends("local s = string.rep('a', 500) while true do s:match('a?a?b') end", "took too long");
    // A sparse table can report an enormous length, and then inserting would loop for years.
    start("local t = {} for i = 0, 40 do t[1 << i] = 1 end table.insert(t, 1, 0) seer.log('done')", 15000);
    check(g_logs.find("done") != std::string::npos || g_logs.find("too long") != std::string::npos, "sparse table: " + g_logs);
    stop_all();
    ends("table.insert(setmetatable({}, {__len = function() return 1 << 60 end}), 1, 0)", "without a metatable");
    ends("table.move({}, 1, 1000000000000, 2)", "range is too long");
    ends("local t = {} while true do t[#t + 1] = string.rep('x', 500000) .. #t end", "not enough memory");
    ends("local s = string.rep('x', 1000000) local t = {} while true do pcall(function() t[#t + 1] = s .. #t end) end", "took too long");
    expect("seer.log('still here', 'done')", "still here");

    // A failing callback keeps the script alive and says so once, a hung one ends it.
    start("seer.every(0.05, function() error('boom') end)");
    Sleep(400);
    const std::string lines = script::log_since(g_seen)["lines"].dump();
    check(running("t") && lines.find("boom") == std::string::npos && g_logs.find("boom") != std::string::npos, "callback error: " + g_logs + lines);
    stop_all();
    ends("seer.every(0.05, function() while true do end end)", "took too long");

    // Stop while it runs: well before its own time is up.
    script::run("while true do pcall(function() while true do end end) end", "spin");
    Sleep(200);
    const ULONGLONG from = GetTickCount64();
    script::stop("spin");
    script::run("seer.log('done')", "after");
    check(until([] { return script::log_since(g_seen)["lines"].dump().find("done") != std::string::npos; }, 1000), "stop while running");
    check(GetTickCount64() - from < 1000 && !running("spin"), "stop was slow");
    stop_all();
}

json script_item(const std::string& text) { return { { "type", "script" }, { "id", "s1" }, { "title", "Mine" }, { "text", text } }; }
json layout_with(const json& items)
{
    json layout = menu::layout();
    layout["tabs"] = json::array({ { { "name", "Main" }, { "items", items } } });
    return layout;
}

void menu_scripts()
{
    const std::string text = "seer.log('menu script ran')";
    json big = script_item(std::string(201 * 1024, ' ')), good = script_item(text);
    self::menu_set(layout_with(json::array({ big, good, { { "type", "script" }, { "text", "x" } } })), false);
    json items = menu::layout()["tabs"][0]["items"];
    check(items.size() == 1 && items[0] == good, "clean: " + items.dump().substr(0, 300));
    for (auto& tab : self::menu_now()["menu"]["tabs"]) check(tab.dump().find("menu script ran") == std::string::npos, "renderers were given the script");

    // Arrives off, and the dialog gets the whole text.
    check(until([] { return script::latest_rows()->size() == 1; }), "script row");
    Sleep(500);
    check(!running("s1") && (*script::latest_rows())[0]["on"] == false, "a script from a file started by itself");
    const json shown = self::menu_now()["menu"]["tabs"][0]["items"];
    check(shown.size() == 1 && shown[0]["id"] == "script:s:s1" && shown[0]["enabled"] == false && shown[0]["button"] == false,
          "the menu does not show the script's switch: " + shown.dump());
    json out = menu::layout();
    script::keep_on(out);
    check(out["tabs"][0]["items"].empty(), "a script that was never turned on would be exported");
    const json pack = self::share_get(json::object())["pack"];
    const json seen = self::share_check({ { "pack", pack } });
    check(seen.value("scripts", json()) == json::array({ { { "title", "Mine" }, { "text", text } } }), "menu.open.check: " + seen.dump().substr(0, 600));

    const auto ran = [] { return script::log_since(g_seen)["lines"].dump().find("menu script ran") != std::string::npos; };
    g_seen = script::log_since(0)["next"].get<uint64_t>();
    menu::act({ { "op", "enabled" }, { "id", "script:s:s1" }, { "on", true } });  // the switch in the menu
    check(until(ran) && running("s1"), "turning it on");
    out = menu::layout();
    script::keep_on(out);
    check(out["tabs"][0]["items"].size() == 1, "a turned on script was not exported");

    // Remembered on this PC.
    script::shutdown();
    g_seen = script::log_since(0)["next"].get<uint64_t>();
    script::start();
    check(until(ran), "not remembered after a restart");

    // A changed text is off again, and the old one does not come back on its own.
    self::menu_set(layout_with(json::array({ script_item(text + " seer.log('changed')") })), false);
    check(until([] { return !running("s1"); }), "a changed script kept running");
    Sleep(500);
    check(!running("s1"), "a changed script started");
    self::menu_set(layout_with(json::array({ good })), false);
    check(until([] { return running("s1"); }), "the known text again");
    script::stop("s1");
    check(until([] { return !running("s1"); }), "stop");
    Sleep(500);
    check(!running("s1"), "a stopped menu script started again");

    // One that hangs is not started again.
    self::menu_set(layout_with(json::array({ script_item("while true do end") })), false);
    script::act("s:s1", true);
    Sleep(300);
    check(until([] { return !running("s1"); }), "hung menu script");
    Sleep(800);
    check(!running("s1"), "a hung script started again");
    self::menu_set(layout_with(json::array()), false);
}

// The exported DLL: its menu comes from the pack, and its scripts run without anyone asking.
void player()
{
    detail::mod().pack = { { "format", 1 }, { "game", { { "id", "script-test" } } }, { "features", json::array() },
                           { "menu", { { "tabs", json::array({ { { "name", "Main" }, { "items", json::array({ script_item("seer.log('from the pack')") }) } } }) } } } };
    self::menu_start();
    script::start();
    check(until([] { return running("s1"); }), "the exported menu's script did not run");
    check(until([] { return script::log_since(0)["lines"].dump().find("from the pack") != std::string::npos; }), "no log");
    script::act("s:s1", false);
    check(until([] { return !running("s1"); }), "the player could not turn it off");
    script::shutdown();
    script::start();
    Sleep(700);
    check(!running("s1"), "the player's off choice was forgotten");
    script::shutdown();
    self::menu_stop();
}
}

int main(int argc, char** argv)
{
    const bool exported = argc > 1 && std::string(argv[1]) == "player";
    paths::init(nullptr, "script-test");
    detail::mod().games = { { "script-test", "Script Test", "native", {} } };
    detail::mod().game = 0;
    for (const char* name : { "mod_features.json", "mod_features.json.bak", "mod_menu.json", "mod_menu.json.bak", "mod_scripts.json", "mod_scripts.json.bak", "seer_player.json" })
        DeleteFileW(paths::file(name).c_str());
    build_world();
    script::test_engines({ &g_game });
    if (exported) player();
    else {
        features::start();
        script::start();
        api();
        escapes();
        limits();
        menu_scripts();
        script::shutdown();
        features::stop();
    }
    printf(g_failed ? "failed\n" : "ok\n");
    return g_failed;
}
