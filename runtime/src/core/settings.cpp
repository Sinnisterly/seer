#include "loathe/settings.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"

#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <regex>

namespace loathe::settings {

namespace {
std::mutex g_mutex;
Data g_data;
const char* kFile = "seer.ini";

bool is_hex_color(const std::string& s)
{
    static const std::regex re("^#[0-9A-Fa-f]{6}$");
    return std::regex_match(s, re);
}

bool parse_bool(const std::string& v, bool& out)
{
    std::string l = util::lower(v);
    if (l == "1" || l == "on" || l == "true" || l == "yes") { out = true; return true; }
    if (l == "0" || l == "off" || l == "false" || l == "no") { out = false; return true; }
    return false;
}

std::string render(const Data& d)
{
    return std::format(
        "; Seer settings. Delete this file to get the defaults back.\r\n"
        "[dashboard]\r\n"
        "; Accent color for the web dashboard, as #RRGGBB.\r\n"
        "accent={}\r\n"
        "; dark or light\r\n"
        "theme={}\r\n"
        "; on runs the local dashboard server while the game runs\r\n"
        "enabled={}\r\n"
        "port={}\r\n"
        "; Stop the server after this many minutes with nothing happening.\r\n"
        "idle_minutes={}\r\n"
        "\r\n[offsets]\r\n"
        "; auto re-binds a broken offset when one match is clearly right. ask always waits for you.\r\n"
        "repair_policy={}\r\n"
        "\r\n[keys]\r\n"
        "open_dashboard={}\r\n"
        "repair_dump={}\r\n"
        "; shows or hides the status text in the game's top left corner\r\n"
        "toggle_hint={}\r\n"
        "\r\n[overlay]\r\n"
        "; on shows \"<key> opens the web dashboard\" and its status in the top left of the game\r\n"
        "hint={}\r\n"
        "\r\n[log]\r\n"
        "; debug, info, warn or error\r\n"
        "level={}\r\n"
        "console={}\r\n",
        d.accent, d.theme, d.dashboard ? "on" : "off", d.port, d.idle_minutes, d.repair_policy, d.key_dashboard,
        d.key_repair, d.key_hint, d.hint ? "on" : "off", d.log_level, d.console ? "on" : "off");
}
}

void load()
{
    auto path = paths::file(kFile);
    // Older builds called it loathe.ini. Carry those settings over once.
    std::error_code ec;
    auto old = paths::file("loathe.ini");
    if (!std::filesystem::exists(path, ec) && std::filesystem::exists(old, ec)) std::filesystem::rename(old, path, ec);
    Data d;
    auto text = files::read(path);
    if (!text) {
        std::lock_guard lock(g_mutex);
        g_data = d;
        files::write_atomic(path, render(d));
        return;
    }
    std::vector<std::string> problems;
    for (auto& raw : util::split(*text, '\n')) {
        std::string line = util::trim(raw);
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) { problems.push_back("line without '=': " + line); continue; }
        std::string k = util::lower(util::trim(line.substr(0, eq)));
        std::string v = util::trim(line.substr(eq + 1));
        bool b;
        if (k == "accent") {
            if (is_hex_color(v)) d.accent = v; else problems.push_back("accent must look like #FE0F24");
        } else if (k == "theme") {
            if (v == "dark" || v == "light") d.theme = v; else problems.push_back("theme must be dark or light");
        } else if (k == "enabled") {
            if (parse_bool(v, b)) d.dashboard = b; else problems.push_back("enabled must be on or off");
        } else if (k == "port") {
            int p = atoi(v.c_str());
            if (p >= 1024 && p <= 65000) d.port = p; else problems.push_back("port must be 1024 to 65000");
        } else if (k == "idle_minutes") {
            int m = atoi(v.c_str());
            if (m >= 1 && m <= 1440) d.idle_minutes = m; else problems.push_back("idle_minutes must be 1 to 1440");
        } else if (k == "repair_policy") {
            if (v == "auto" || v == "ask") d.repair_policy = v; else problems.push_back("repair_policy must be auto or ask");
        } else if (k == "open_dashboard") {
            d.key_dashboard = v;
        } else if (k == "repair_dump") {
            d.key_repair = v;
        } else if (k == "toggle_hint") {
            d.key_hint = v;
        } else if (k == "hint") {
            if (parse_bool(v, b)) d.hint = b; else problems.push_back("hint must be on or off");
        } else if (k == "level") {
            d.log_level = util::lower(v);
        } else if (k == "console") {
            if (parse_bool(v, b)) d.console = b; else problems.push_back("console must be on or off");
        } else {
            problems.push_back("unknown setting " + k);
        }
    }
    {
        std::lock_guard lock(g_mutex);
        g_data = d;
    }
    if (!problems.empty()) {
        for (auto& p : problems) log::warn("Settings", "seer.ini: {}. Using the default.", p);
        auto moved = files::move_broken(path);
        if (moved.empty()) return;
        files::write_atomic(path, render(d));
        log::info("Settings", "Rewrote seer.ini clean. Your old copy is {}", util::narrow(moved.filename().wstring()));
    }
}

bool save()
{
    Data d = get();
    return files::write_atomic(paths::file(kFile), render(d));
}

Data get()
{
    std::lock_guard lock(g_mutex);
    return g_data;
}

void update(const Data& d)
{
    {
        std::lock_guard lock(g_mutex);
        g_data = d;
    }
    save();
}

}
