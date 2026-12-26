#pragma once
// Features users make in the dashboard ("Save as feature"), stored in
// mod_features.json. This header is what in-game menus use to show them in a
// "Self-found" tab. Poll revision() every frame and rebuild only when it changes.
#include <cstdint>
#include <string>
#include <vector>

#include "json.hpp"

namespace loathe::features {

struct View
{
    std::string id;
    std::string name;
    std::string description;
    std::string group;
    std::string kind;        // freeze, set, patch, call, scale, clamp
    std::string value_type;  // int32, float, bool, ...
    bool enabled = false;
    bool available = true;
    std::string reason;      // why it is unavailable
    bool has_value = false;  // shows a slider or number box
    double value = 0, min = 0, max = 100, step = 1;
    std::string hotkey;      // "F5", "Ctrl+Shift+G"
    bool is_action = false;  // call features are buttons, not toggles
    bool ask = false;        // the menu asks before using it
    json choices = json::array();  // [{name, value}] for a dropdown
    json inputs = json::array();   // [{name, kind, value, choices?}] a call lets the player fill in
};

uint64_t revision();
std::vector<View> snapshot();
// The in-game menu's last copy of snapshot(). It never waits, so a thread that draws can
// call it. Change features from there with menu::act().
std::vector<View> latest();
bool toggle(const std::string& id);
bool set_enabled(const std::string& id, bool on);
bool set_value(const std::string& id, double value);
bool set_hotkey(const std::string& id, const std::string& hotkey);
bool trigger(const std::string& id);  // runs a call feature once
// index counts only the inputs the player sees (params with "ask").
bool set_input(const std::string& id, int index, const json& value);
void reset(const std::vector<std::string>& ids);  // values and inputs back to "defaults"

// Used by the runtime and the dashboard.
void load();
void start();
void stop();
json list_json();
json add(const json& def);                       // returns the stored feature
json update(const std::string& id, const json& patch);
bool remove(const std::string& id);
bool save();
// The player's own menu choices (favorites, spots, profiles...), saved with their other choices.
json choices();
void set_choices(const json& next);
// Runs a call feature once with value as its input at index (grids).
bool run_with(const std::string& id, int index, const json& value);
void set_aim_tick(void (*tick)());  // run by the feature thread after each pass

}
