// The name rules of Discover for IL2CPP, Unreal and GDScript, without a game.
#include "engines/common.hpp"
#include "self/self.hpp"

#include <cstdio>
#include <set>

using namespace loathe;

// A big game: more classes named after the player than any limit, then the real one.
struct BigGame : Engine
{
    std::string id() const override { return "big"; }
    std::string label() const override { return "Big"; }
    bool ready() const override { return true; }
    json info() const override { return {}; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json& a) override
    {
        json out = json::array();
        const std::string f = a.value("filter", "");
        for (int i = 0; f == "Player" && i < 700 && out.size() < a.value("limit", size_t(500)); i++)
            out.push_back({ { "id", std::to_string(i) }, { "name", "PlayerPart" + std::to_string(i) } });
        if (f == "Player") out.push_back({ { "id", "made" }, { "name", "Player.<>c__DisplayClass1_0" } });
        if (f == "Character") out.push_back({ { "id", "hero" }, { "name", "CharacterController" } });
        return { { "classes", out } };
    }
    json class_info(const json& a) override
    {
        const std::string id = a.value("id", "");
        json fields = json::array();
        if (id == "hero" || id == "made") fields.push_back({ { "name", "currentHp" }, { "type", "Single" } });
        return { { "fields", fields } };
    }
};

int main()
{
    int failed = 0;
    auto value = [](const char* name, const char* type) {
        return self::Candidate{ "Thing", "1", { { "name", name }, { "type", type } } };
    };
    auto method = [](const char* name, const char* returns, json params = json::array()) {
        return self::Candidate{ "Thing", "1", { { "name", name }, { "type", returns }, { "params", params } }, true };
    };
    auto listed = [&](const self::Candidate& c) {
        const json r = self::discover_rank({ c }, 1);
        for (auto& category : r["categories"])
            if (!category["items"].empty()) return true;
        return false;
    };
    auto expect = [&](const self::Candidate& c, bool want) {
        if (listed(c) == want) return;
        std::printf("%s should %sbe listed\n", c.member["name"].get<std::string>().c_str(), want ? "" : "not ");
        failed++;
    };

    for (auto* n : { "Health", "currentHp", "MaxHP", "extra_life", "lives_max_life", "m_moveSpeed", "run_speed", "MaxWalkSpeed", "gold",
                     "ClipSize", "ammo_in_clip", "Level", "SkillLevel", "CarryWeight", "max_weight", "Exp", "CurrentExp", "LifeSteal",
                     "attackSpeed", "bDebugMode", "GodMode" })
        expect(value(n, "Int32"), true);
    for (auto* n : { "LifeSpan", "InitialLifeSpan", "life_time", "NearClipPlane", "MaxLODLevel", "bFromPreviousLevel", "BlendWeight",
                     "PoseWeight", "RotationSpeed", "CameraInterpSpeed", "AnimSpeed", "UpperExp", "ExpCurve" })
        expect(value(n, "Single"), false);

    for (auto* n : { "ToggleGodMode", "EnableNoClip", "Fly", "CheatFly", "ToggleDebug", "DebugMenu", "InfiniteCheat" })
        expect(method(n, "void"), true);
    expect(method("SetGodMode", "void", { "Boolean on" }), true);
    expect(method("DebugDraw", "void", { "Boolean on" }), true);  // a switch
    for (auto* n : { "DebugLog", "DebugBreak", "DebugDraw", "DisplayDebug", "DebugPrintInfo" }) expect(method(n, "void"), false);
    for (auto* n : { "IsGodMode", "CanFly", "HasCheat", "GetDebugDrawState", "get_IsFlyCheat", "is_god" }) expect(method(n, "Boolean"), false);
    expect(method("CanFly", "void"), true);  // returns nothing, so it does something

    // Renamed members: no one letter guesses, no opposites.
    auto guess = [&](const char* want, const char* have, const char* expected) {
        const auto got = engines::closest(want, std::vector<std::string>{ have });
        if (got != expected) std::printf("%s -> %s gave '%s'\n", want, have, got.c_str()), failed++;
    };
    guess("godMode", "e", "");
    guess("hp", "x", "");
    guess("GetMaxHp", "SetMaxHp", "");
    guess("set_Speed", "get_Speed", "");
    guess("maxSpeed", "minSpeed", "");
    guess("Healt", "Health", "Health");
    guess("GetGold", "GetGolds", "GetGolds");

    BigGame big;
    const json all = self::discover_generic(big, {});
    if (all["scanned"] != 701) std::printf("read %d of 701 classes\n", all["scanned"].get<int>()), failed++;
    for (auto& c : all["categories"])
        if (c["id"] == "health" && (c["items"].size() != 1 || c["items"][0]["classId"] != "hero"))
            std::printf("health should list only CharacterController: %s\n", c["items"].dump().c_str()), failed++;

    if (!failed) std::printf("discover name rules passed\n");
    return failed ? 1 : 0;
}
