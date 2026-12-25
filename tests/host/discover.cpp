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
        if (f == "Stats") out.push_back({ { "id", "rules" }, { "name", "PlayerStats" } });
        if (f == "Character") out.push_back({ { "id", "hero" }, { "name", "CharacterController" } });
        return { { "classes", out } };
    }
    json class_info(const json& a) override
    {
        const std::string id = a.value("id", "");
        json fields = json::array();
        if (id == "hero" || id == "made") fields.push_back({ { "name", "currentHp" }, { "type", "Single" } });
        // A settings class: enough constants and read-only values to fill any list.
        if (id == "rules")
            for (int i = 0; i < 80; i++)
                fields.push_back({ { "name", "Health" }, { "type", "Single" }, { "const", i < 40 }, { "writable", false } });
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

    // Whole type names: a Waypoint is not an int.
    for (auto* t : { "Int32", "System.Single", "IntProperty", "BoolProperty", "Int8Property", "float", "uint8", "int32_t", "Byte" })
        expect(value("Health", t), true);
    for (auto* t : { "Waypoint", "FIntPoint", "Interface", "IntPtr", "Sprint", "FloatCurve", "" }) expect(value("Health", t), false);

    auto check = [&](bool ok, const char* what) {
        if (!ok) std::printf("%s\n", what), failed++;
    };
    for (auto* n : { "Update", "OnHit", "RPC_Damage", "LoadGame", "on_hit" }) check(self::callback_name(n), n);
    for (auto* n : { "Online", "Loadout", "ToggleGodMode", "Only" }) check(!self::callback_name(n), n);

    // Unusable rows never take a usable row's place.
    std::vector<self::Candidate> many;
    for (int i = 0; i < 60; i++) {
        const bool usable = i >= 30;
        many.push_back(value("Health", "float"));
        many.back().extra = { { "usable", usable }, { "live", usable } };
        many.back().bonus = usable ? 0 : 100;
    }
    const json split = self::discover_split(self::discover_rank(many, 60, 45));
    for (auto& c : split["categories"])
        if (c["id"] == "health") check(c["items"].size() == 10 && c["items"][0]["usable"] == true, "10 usable rows should be kept");
    check(split["unusable"].size() == 15, "rows without a live object should be set apart");
    check(split["unusable"][0]["reason"] == self::reason::no_object, "an unusable row needs a reason");
    // "Run" alone is a play session, a skill or a key. A run speed is found by "speed".
    const json runs = self::discover_rank({ value("HasRunEnded", "bool"), value("RunSpeed", "float") }, 2, 10);
    for (auto& c : runs["categories"])
        if (c["id"] == "speed") check(c["items"].size() == 1 && c["items"][0]["member"] == "RunSpeed", "only RunSpeed is a movement speed");
    const json capped = self::discover_split(self::discover_rank(std::vector<self::Candidate>(60, value("Health", "float")), 60, 60));
    check(capped["unusable"].size() == 40, "at most 40 unusable rows");
    for (auto* id : { "localPlayer", "nested" }) {
        const json row = { { "usable", true }, { "live", true } };
        const json own = self::discover_split({ { "categories", { { { "id", id }, { "items", std::vector<json>(48, row) } } } } });
        check(own["categories"][0]["items"].size() == 48, "a list the engine built itself should not be cut");
    }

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
    if (all["scanned"] != 702) std::printf("read %d of 702 classes\n", all["scanned"].get<int>()), failed++;
    for (auto& c : all["categories"])
        if (c["id"] == "health") {
            check(c["items"][0]["classId"] == "hero", "constants and read-only values should not come before a usable one");
            for (auto& row : c["items"]) check(row["classId"] != "made", "a class the compiler made is listed");
        }
    const json everything = self::discover_generic(big, {}, 1000);
    for (auto& c : everything["categories"])
        if (c["id"] == "health") check(c["items"].size() == 41, "constants should not be listed");

    if (!failed) std::printf("discover name rules passed\n");
    return failed ? 1 : 0;
}
