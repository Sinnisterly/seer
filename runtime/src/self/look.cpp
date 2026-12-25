#include "self/look.hpp"
#include "core/internal.hpp"
#include "loathe/files.hpp"
#include "loathe/log.hpp"
#include "loathe/paths.hpp"
#include "loathe/util.hpp"
#include "server/sha1.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>

namespace fs = std::filesystem;

namespace loathe::self {
namespace {
constexpr size_t kMaxFile = 8u << 20, kMaxAll = 16u << 20;
const wchar_t* kFolder = L"mod_menu_files";
const char* kPlaceFile = "seer_menu.json";

std::mutex g_files_mutex, g_place_mutex;
std::string g_adding, g_partial;
int g_next_part = 0;
json g_place;

fs::path folder() { return paths::data_dir() / kFolder; }

std::string kind_of(const std::string& name)
{
    const std::string n = util::lower(name);
    if (n.ends_with(".png") || n.ends_with(".jpg") || n.ends_with(".jpeg")) return "image";
    return n.ends_with(".ttf") || n.ends_with(".otf") ? "font" : "";
}

// Plain file names only, so a layout from a stranger cannot point outside the folder.
bool good_name(const std::string& name)
{
    static const std::regex plain("^[A-Za-z0-9_-][A-Za-z0-9 _.-]{0,79}$");
    return std::regex_match(name, plain) && name.find("..") == std::string::npos && !kind_of(name).empty();
}

// A path inside the game's folder, to a font.
bool good_game_path(const std::string& path)
{
    const fs::path p(util::widen(path));
    if (path.empty() || path.size() > 300 || p.is_absolute() || p.has_root_name() || p.has_root_directory() || kind_of(path) != "font") return false;
    return std::none_of(p.begin(), p.end(), [](const fs::path& part) { return part == L".."; });
}

fs::path game_folder() { return paths::exe_path().parent_path(); }

// The magic bytes, so a renamed file is refused when it is added and not when it is drawn.
bool looks_right(const std::string& name, const std::string& b)
{
    if (b.size() < 12) return false;
    if (kind_of(name) == "font") return b.starts_with(std::string("\0\1\0\0", 4)) || b.starts_with("OTTO") || b.starts_with("true") || b.starts_with("ttcf");
    return b.starts_with("\x89PNG") || b.starts_with("\xFF\xD8\xFF");
}

std::string read_file(const fs::path& p)
{
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size > kMaxFile) return {};
    std::ifstream in(p, std::ios::binary);
    std::string out((size_t)size, '\0');
    return in.read(out.data(), (std::streamsize)out.size()) ? out : std::string();
}
}

std::string base64_decode(const std::string& in)
{
    static const std::string abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (in.size() % 4) return {};
    std::string out;
    out.reserve(in.size() / 4 * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        uint32_t v = 0;
        int pad = 0;
        for (size_t k = 0; k < 4; k++) {
            const char c = in[i + k];
            const auto at = c == '=' ? std::string::npos : abc.find(c);
            if (c == '=' && i + 4 == in.size() && k >= 2) pad++;
            else if (at == std::string::npos || pad) return {};
            v = v << 6 | (c == '=' ? 0 : (uint32_t)at);
        }
        out += (char)(v >> 16);
        if (pad < 2) out += (char)(v >> 8);
        if (pad < 1) out += (char)v;
    }
    return out;
}

json clean_look(const json& in, const std::function<void(std::string)>& bad)
{
    const json none = json::object();
    if (!in.is_object() && !in.is_null()) bad("look is not an object");
    auto part = [&](const json& o, const char* k) -> const json& {
        if (!o.is_object() || !o.contains(k)) return none;
        if (!o[k].is_object()) bad(std::string("look: ") + k + " is not an object");
        return o[k].is_object() ? o[k] : none;
    };
    auto num = [&](const json& o, const char* k, double lo, double hi, double fallback) {
        if (!o.contains(k)) return fallback;
        if (!o[k].is_number() || !std::isfinite(o[k].get<double>())) return bad(std::string("look: ") + k + " is not a number"), fallback;
        return std::round(std::clamp(o[k].get<double>(), lo, hi));
    };
    auto flag = [&](const json& o, const char* k, bool fallback) {
        if (!o.contains(k)) return fallback;
        if (!o[k].is_boolean()) return bad(std::string("look: ") + k + " is not true or false"), fallback;
        return o[k].get<bool>();
    };
    auto one_of = [&](const json& o, const char* k, std::initializer_list<const char*> all) -> std::string {
        if (!o.contains(k)) return *all.begin();
        if (o[k].is_string()) for (auto a : all) if (o[k] == a) return a;
        bad(std::string("look: ") + k + " is not one Seer knows, using " + *all.begin());
        return *all.begin();
    };
    auto color = [&](const json& o, const char* k, const char* fallback) -> std::string {
        static const std::regex hex("^#[0-9A-Fa-f]{6}$");
        if (!o.contains(k)) return fallback;
        if (o[k].is_string() && std::regex_match(o[k].get<std::string>(), hex)) return o[k];
        bad(std::string("look: ") + k + " is not a color like #3FB950");
        return fallback;
    };
    auto text = [&](const json& o, const char* k) { return o.contains(k) && o[k].is_string() ? util::cut(o[k].get<std::string>(), 300) : std::string(); };
    auto picture = [&](const json& o, const char* k) {
        const std::string v = text(o, k);
        if (v.empty() || (good_name(v) && kind_of(v) == "image")) return v;
        bad(std::string("look: ") + k + " is not the name of a saved picture");
        return std::string();
    };

    const json& look = in.is_object() ? in : none;
    const json &l = part(look, "layout"), &c = part(look, "colors"), &b = part(look, "background"), &f = part(look, "font");
    std::string kind = one_of(f, "kind", { "system", "file", "game" }), name = text(f, "name");
    if ((kind == "file" && !(good_name(name) && kind_of(name) == "font")) || (kind == "game" && !good_game_path(name))) {
        bad("look: the font is not a font file Seer can use, using Segoe UI");
        kind = "system", name = "";
    }
    const double height = num(l, "height", 0, 1400, 0);
    return {
        { "preset", util::cut(text(look, "preset"), 40) }, { "theme", util::cut(text(look, "theme"), 40) },
        { "layout", { { "pages", one_of(l, "pages", { "top", "left", "right", "bottom" }) }, { "columns", (int)num(l, "columns", 1, 2, 1) },
                      { "details", flag(l, "details", false) }, { "split", flag(l, "split", false) },
                      { "height", height > 0 ? (int)std::max(height, 200.0) : 0 }, { "spacing", (int)num(l, "spacing", 0, 20, 6) } } },
        { "colors", { { "text", color(c, "text", "#F0F2F5") }, { "dim", color(c, "dim", "#9AA3AE") }, { "row", color(c, "row", "#FFFFFF") },
                      { "field", color(c, "field", "#0A0B0E") }, { "line", color(c, "line", "#2A2F37") } } },
        { "corners", (int)num(look, "corners", 0, 24, 8) }, { "border", (int)num(look, "border", 0, 4, 1) }, { "row_opacity", (int)num(look, "row_opacity", 0, 100, 5) },
        { "background", { { "kind", one_of(b, "kind", { "color", "gradient", "image" }) }, { "color", color(b, "color", "#111418") }, { "color2", color(b, "color2", "#1D2128") },
                          { "angle", (int)num(b, "angle", 0, 359, 180) }, { "opacity", (int)num(b, "opacity", 0, 100, 96) },
                          { "texture", one_of(b, "texture", { "none", "stripes", "dots", "grid" }) }, { "strength", (int)num(b, "strength", 0, 100, 10) },
                          { "image", picture(b, "image") }, { "fit", one_of(b, "fit", { "fill", "stretch", "tile" }) } } },
        { "font", { { "kind", kind }, { "name", kind == "system" && name.empty() ? "Segoe UI" : name }, { "size", (int)num(f, "size", 12, 28, 17) } } },
        { "logo", picture(look, "logo") },
    };
}

std::string clean_icon(const std::string& icon)
{
    static const std::regex built_in("^[a-z][a-z-]{0,23}$");
    if (icon.starts_with("file:")) return good_name(icon.substr(5)) && kind_of(icon) == "image" ? icon : "";
    return std::regex_match(icon, built_in) ? icon : "";
}

json files_list()
{
    json out = json::array();
    std::error_code ec;
    if (detail::player()) return out;
    for (auto& e : fs::directory_iterator(folder(), ec)) {
        const std::string name = util::narrow(e.path().filename().wstring());
        if (e.is_regular_file(ec) && good_name(name)) out.push_back({ { "name", name }, { "size", e.file_size(ec) }, { "kind", kind_of(name) } });
    }
    return out;
}

std::string file_bytes(const std::string& name)
{
    if (!good_name(name)) return {};
    if (detail::player()) {
        const json& all = detail::pack_section("files");
        return all.is_object() && all.contains(name) && all[name].is_string() ? base64_decode(all[name]) : std::string();
    }
    return read_file(folder() / util::widen(name));
}

bool file_add(const std::string& name, const std::string& data, int part, int parts)
{
    if (!good_name(name)) throw std::runtime_error("Use a PNG, JPG, TTF or OTF file with a plain name (letters, numbers, spaces, dots and dashes).");
    std::lock_guard lock(g_files_mutex);
    if (part == 0) g_adding = name, g_partial.clear(), g_next_part = 0;
    if (name != g_adding || part != g_next_part || parts < 1 || part >= parts) throw std::runtime_error("The upload was interrupted. Try again.");
    const std::string bytes = base64_decode(data);
    if (bytes.empty()) throw std::runtime_error("The upload was damaged. Try again.");
    if (g_partial.size() + bytes.size() > kMaxFile) throw std::runtime_error("That file is over 8 MB. Use a smaller one.");
    g_partial += bytes;
    if (++g_next_part < parts) return false;
    std::string whole = std::move(g_partial);
    g_adding.clear();
    g_partial.clear();
    if (!looks_right(name, whole)) throw std::runtime_error("That file is not the kind its name says it is.");
    size_t all = whole.size();
    for (auto& f : files_list()) if (f["name"] != name) all += f["size"].get<size_t>();
    if (all > kMaxAll) throw std::runtime_error("A menu holds 16 MB of pictures and fonts. Remove one first.");
    std::error_code ec;
    fs::create_directories(folder(), ec);
    if (!files::write_atomic(folder() / util::widen(name), whole)) throw std::runtime_error("Could not save the file next to the DLL. The disk may be full.");
    return true;
}

void file_remove(const std::string& name)
{
    std::error_code ec;
    if (good_name(name)) fs::remove(folder() / util::widen(name), ec);
    if (ec) throw std::runtime_error("Could not remove the file. Another program may have it open.");
    fs::remove(folder(), ec);  // only when it is empty
}

std::set<std::string> files_used(const json& layout)
{
    std::set<std::string> used;
    const json look = layout.value("look", json::object());
    used.insert(look.value("logo", ""));
    if (const json b = look.value("background", json::object()); b.value("kind", "") == "image") used.insert(b.value("image", ""));
    if (const json f = look.value("font", json::object()); f.value("kind", "") == "file") used.insert(f.value("name", ""));
    for (auto& t : layout.value("tabs", json::array()))
        if (const std::string icon = t.value("icon", ""); icon.starts_with("file:")) used.insert(icon.substr(5));
    used.erase("");
    return used;
}

json files_packed(const json& layout)
{
    json out = json::object();
    for (auto& name : files_used(layout))
        if (const std::string bytes = file_bytes(name); !bytes.empty()) out[name] = server::base64(bytes);
    return out;
}

json game_fonts()
{
    json out = json::array();
    std::error_code ec;
    const fs::path root = game_folder();
    const auto end = GetTickCount64() + 2000;  // a big game can hold a hundred thousand files
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), last; it != last && !ec; it.increment(ec)) {
        if (out.size() >= 100 || GetTickCount64() > end) break;
        if (it->is_directory(ec) && it->path().filename() == kFolder) { it.disable_recursion_pending(); continue; }
        const std::string path = util::narrow(fs::relative(it->path(), root, ec).generic_wstring());
        if (good_game_path(path) && it->is_regular_file(ec) && it->file_size(ec) <= 2 * kMaxFile) out.push_back(path);
    }
    return out;
}

FontSource font_source(const json& look)
{
    const json f = look.value("font", json::object());
    const std::string kind = f.value("kind", "system"), name = f.value("name", "Segoe UI");
    FontSource out;
    out.size = (float)f.value("size", 17);
    if (kind == "file") out.bytes = file_bytes(name);
    if (kind == "game" && good_game_path(name)) out.path = (game_folder() / util::widen(name)).wstring();
    std::error_code ec;
    if (!out.bytes.empty() || (!out.path.empty() && fs::exists(out.path, ec))) return out;
    // Fonts every Windows since 7 has.
    static const std::map<std::string, std::vector<const wchar_t*>> known = {
        { "Segoe UI", { L"segoeui.ttf" } }, { "Bahnschrift", { L"bahnschrift.ttf" } }, { "Georgia", { L"georgia.ttf" } },
        { "Trebuchet MS", { L"trebuc.ttf" } }, { "Verdana", { L"verdana.ttf" } }, { "Consolas", { L"consola.ttf" } }, { "Impact", { L"impact.ttf" } },
        { "Comic Sans MS", { L"comic.ttf" } } };
    std::vector<const wchar_t*> tries{ L"segoeui.ttf", L"tahoma.ttf", L"arial.ttf" };
    if (auto k = known.find(name); k != known.end()) tries.insert(tries.begin(), k->second.begin(), k->second.end());
    wchar_t win[MAX_PATH];
    const UINT n = GetWindowsDirectoryW(win, MAX_PATH);
    out.path.clear();
    for (auto t : tries)
        if (const std::wstring p = std::wstring(win, n < MAX_PATH ? n : 0) + L"\\Fonts\\" + t; fs::exists(p, ec)) {
            out.path = p;
            break;
        }
    return out;
}

namespace {
json clean_place(const json& in)
{
    auto num = [&](const char* k, double lo, double hi, double fallback) {
        return in.is_object() && in.contains(k) && in[k].is_number() && std::isfinite(in[k].get<double>()) ? std::clamp(in[k].get<double>(), lo, hi) : fallback;
    };
    const double x = num("x", -1, 1, -1), y = num("y", -1, 1, -1);
    return { { "x", x < 0 ? -1 : x }, { "y", y < 0 ? -1 : y }, { "scale", num("scale", 0.6, 1.6, 1) } };
}
}

json place()
{
    std::lock_guard lock(g_place_mutex);
    if (g_place.is_null()) g_place = clean_place(files::load_json(paths::file(kPlaceFile)).doc);
    return g_place;
}

void set_place(const json& p)
{
    json next = place();
    if (p.is_object()) next.update(p);
    std::lock_guard lock(g_place_mutex);
    g_place = clean_place(next);
    if (!files::write_atomic(paths::file(kPlaceFile), g_place.dump(2))) log::warn("Menu", "Could not save where the menu is");
}

}
