#pragma once
// The world layer of the two engines that run Seer's C# bridge (Unity Mono and .NET):
// every answer comes from managed/LoatheBridge/World.cs on the game's thread.
#include "engines/common.hpp"
#include "loathe/engine.hpp"
#include "loathe/log.hpp"
#include "loathe/world.hpp"

namespace loathe::engines {

class BridgeWorld : public Engine
{
public:
    bool world_camera(world::Camera& c) override
    {
        const json r = ask("world.camera", json::object());
        if (!r.is_object()) return false;
        const std::pair<const char*, double*> vectors[]{ { "pos", c.pos }, { "right", c.right }, { "up", c.up }, { "forward", c.forward } };
        for (auto& [key, out] : vectors) {
            const json v = r.value(key, json());
            if (!v.is_array() || v.size() != 3 || !v[0].is_number() || !v[1].is_number() || !v[2].is_number()) return false;
            for (int i = 0; i < 3; i++) out[i] = v[i].get<double>();
        }
        if (const std::string line = r.value("log", ""); !line.empty()) log::info("World", "{}", line);
        c.fov_y = r.value("fov_y", 60.0);
        c.ortho = r.value("ortho", false);
        c.ortho_height = r.value("ortho_height", 0.0);
        return c.ok = true;
    }

    json world_things(const json& groups) override
    {
        json list = groups;
        if (list.is_array())
            for (auto& g : list)
                for (const char* key : { "ref", "health", "health_max" })
                    if (g.is_object() && g.contains(key) && g[key].is_object()) g[key] = expand_binding(g[key], "unity");
        return ask("world.things", { { "groups", std::move(list) } });
    }

    json world_player() override { return ask("world.player", json::object()); }

    bool world_move(const double pos[3], std::string& why) override
    {
        return done(ask("world.move", { { "pos", { pos[0], pos[1], pos[2] } } }), why, "Seer cannot move the player right now.");
    }

    bool world_look(const double point[3], double smooth, const json& look, std::string& why) override
    {
        return done(ask("world.look", { { "point", { point[0], point[1], point[2] } }, { "smooth", smooth }, { "look", look } }), why,
                    "Seer cannot aim right now.");
    }

    int world_others() override
    {
        const json r = ask("world.others", json::object());
        return r.is_number_integer() ? r.get<int>() : -1;
    }

    json class_bases(const json& ref) override
    {
        const json r = ask("world.bases", { { "ref", expand_binding(ref, "unity") } });
        return r.is_array() ? r : json::array();
    }

    json fields(const std::string& op, const json& args) override
    {
        if (!ready()) throw std::runtime_error("The game is not ready yet. Try again in a moment.");
        json a = args;
        a["op"] = op, a["engine"] = id();
        return bridge("fields", a);
    }

    json rows(const json& args) override { return ask("world.rows", expanded(args)); }
    json picture(const json& args) override { return ask("world.picture", expanded(args)); }

protected:
    virtual json bridge(const std::string& op, const json& args) = 0;

private:
    static json expanded(json args)
    {
        if (args.is_object() && args.contains("source") && args["source"].is_object() && args["source"].contains("ref") && args["source"]["ref"].is_object())
            args["source"]["ref"] = expand_binding(args["source"]["ref"], "unity");
        return args;
    }

    // Null when the bridge is not up, the game is busy or the request failed.
    json ask(const std::string& op, const json& args)
    {
        if (!ready()) return nullptr;
        try {
            return bridge(op, args);
        } catch (const std::exception&) {
            return nullptr;
        }
    }

    static bool done(const json& r, std::string& why, const char* otherwise)
    {
        if (r.is_object() && r.value("ok", false)) return true;
        why = r.is_object() ? r.value("why", otherwise) : otherwise;
        return false;
    }
};

}
