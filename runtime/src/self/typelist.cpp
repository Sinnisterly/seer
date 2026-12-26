// The search list: every type and member of the game, in the saved SEERTYPES file that
// changes.cpp writes and checks. It is made on its own thread and read from disk for each
// question, so only one line at a time is in the game's memory.
#include "self/self.hpp"
#include "self/writers.hpp"

#include "core/internal.hpp"
#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <unordered_map>

namespace loathe::self {

std::mutex& type_mutex()
{
    static std::mutex m;
    return m;
}

namespace {
namespace fs = std::filesystem;

constexpr size_t kTypes = 60;    // rows a search shows, as search_generic does
constexpr size_t kMembers = 150;
constexpr size_t kUses = 200;    // rows of each kind "used by" takes from the list

// ---------- making the list ----------

struct Job
{
    std::thread thread;
    std::atomic<bool> building{ false }, waiting{ false };
    std::atomic<size_t> count{ 0 };
    std::string error;  // guarded by g_jobs_mutex
};
std::mutex g_jobs_mutex;
// Never destroyed: at process exit Windows has already killed these threads, and destroying a
// joinable std::thread would call std::terminate.
std::map<std::string, Job>& g_jobs = *new std::map<std::string, Job>;
std::atomic<bool> g_stop{ false };

struct Stopped {};

bool stopping() { return g_stop || detail::shutting_down(); }

// The build does not change while the game runs.
const std::string& build_key()
{
    static const std::string key = current_build().key;
    return key;
}

// The saved list, when it is whole and from the build that is running.
bool ready_list(const Engine& e, fs::path& file, ListInfo& info)
{
    file = current_list(e.dump_folder());
    info = list_info(file);
    return info.ok && info.build == build_key();
}

void build(Engine* e, bool refresh, Job& job)
{
    std::string error;
    try {
        std::unique_lock types(type_mutex(), std::defer_lock);
        while (!types.try_lock()) {
            if (stopping()) throw Stopped{};
            job.waiting = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        job.waiting = false;
        fs::path file;
        ListInfo info;
        // A dump may have saved it while this thread waited.
        if (refresh || !ready_list(*e, file, info)) {
            auto writer = make_changes_writer({}, e->dump_folder(), e->label(), snapshot_base(), current_build(), json::object());
            const bool typed = e->types([&](const types::Type& t) {
                if (stopping()) throw Stopped{};
                writer->add(t);
                job.count++;
            });
            if (stopping()) throw Stopped{};
            if (!typed) throw std::runtime_error("This kind of game has no list of types.");
            if (!job.count) throw std::runtime_error("The game reported no types, so there is no list yet. Try again after loading into the game.");
            Written out;
            writer->finish(out);
            log::info("Search", "Saved the list of {} types from {}", job.count.load(), e->label());
        }
    } catch (const Stopped&) {
    } catch (const std::exception& x) {
        error = x.what();
        log::warn("Search", "The list of types was not made. {}", error);
    } catch (...) {
        error = "The list of types could not be made.";
    }
    std::lock_guard lock(g_jobs_mutex);
    job.error = std::move(error);
    job.waiting = false;
    job.building = false;
}

// ---------- reading the list ----------

template <class Fn>
void each_line(const fs::path& file, Fn fn)
{
    std::ifstream in(file, std::ios::binary);
    std::vector<char> buffer(1 << 20);
    std::string rest;
    while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())), in.gcount() > 0) {
        std::string_view chunk(buffer.data(), static_cast<size_t>(in.gcount()));
        for (size_t end; (end = chunk.find('\n')) != std::string_view::npos; chunk.remove_prefix(end + 1)) {
            if (rest.empty()) {
                fn(chunk.substr(0, end));
                continue;
            }
            rest.append(chunk.substr(0, end));
            fn(std::string_view(rest));
            rest.clear();
        }
        rest.append(chunk);
    }
}

std::string_view cell(std::string_view line, int n)
{
    for (; n > 0; n--) {
        const size_t tab = line.find('\t');
        if (tab == std::string_view::npos) return {};
        line.remove_prefix(tab + 1);
    }
    return line.substr(0, line.find('\t'));
}

// A type's line: key, full, name, namespace, path, kind, base.
std::string_view module_of(std::string_view head)
{
    const std::string_view path = cell(head, 4), key = cell(head, 0);
    if (path.empty()) {
        const size_t bar = key.find('|');
        return key.empty() || bar == std::string_view::npos ? std::string_view() : key.substr(1, bar - 1);
    }
    // /Script/Engine.Actor
    const std::string_view tail = path.substr(path.rfind('/') + 1);
    return tail.substr(0, tail.find('.'));
}

// The engine's own modules, listed after the game's.
bool system_module(std::string_view module)
{
    const std::string name = util::lower(std::string(module));
    for (const char* start : { "system", "mscorlib", "netstandard", "microsoft.", "mono.", "unity", "godot" })
        if (name.starts_with(start)) return true;
    static const std::set<std::string, std::less<>> unreal = {
        "aimodule", "animgraphruntime", "audiomixer", "chaos", "core", "coreuobject", "engine", "gameplayabilities", "gameplaytags",
        "gameplaytasks", "inputcore", "landscape", "mediaassets", "moviescene", "navigationsystem", "niagara", "paper2d", "physicscore",
        "slate", "slatecore", "umg" };
    return unreal.contains(name);
}

// What names this type to the dashboard, as `type` in place of a live id.
json identity(std::string_view head)
{
    json out = json::object();
    const std::pair<const char*, std::string_view> parts[] = {
        { "module", module_of(head) }, { "ns", cell(head, 3) }, { "name", cell(head, 2) }, { "full", cell(head, 1) }, { "path", cell(head, 4) } };
    for (auto& [key, value] : parts)
        if (!value.empty()) out[key] = value;
    return out;
}

// The type of a value's signature: "static int[4]" and "const int = 5" are int.
std::string_view value_type(char what, std::string_view sig)
{
    if (what == 'p' || what == 'e') return sig;
    if (what != 'f') return {};
    if (sig.starts_with("const ")) {
        sig.remove_prefix(6);
        sig = sig.substr(0, sig.find(" = "));
    }
    if (sig.starts_with("static ")) sig.remove_prefix(7);
    // "[16]" is a fixed array's size; "[]" is part of the type.
    if (sig.ends_with(']'))
        if (const size_t open = sig.rfind('['); open != std::string_view::npos && open + 2 < sig.size()) sig = sig.substr(0, open);
    return sig;
}

char low(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

// 0 the same, 1 starts with it, 2 ends with it, 3 contains it, -1 no. query is lower case.
int match(std::string_view text, std::string_view query)
{
    if (query.size() > text.size()) return -1;
    auto at = [&](size_t from) {
        for (size_t i = 0; i < query.size(); i++)
            if (low(text[from + i]) != query[i]) return false;
        return true;
    };
    const size_t last = text.size() - query.size();
    if (at(0)) return last ? 1 : 0;
    if (at(last)) return 2;
    for (size_t i = 1; i < last; i++)
        if (at(i)) return 3;
    return -1;
}

// Best of two ranks, where -1 is no match.
int better(int a, int b) { return a < 0 ? b : b < 0 ? a : std::min(a, b); }

// Games write m_health for health, so a search for health treats it as the same name.
int match_member(std::string_view name, std::string_view query)
{
    std::string_view bare = name;
    if (bare.size() > 2 && bare[1] == '_') bare.remove_prefix(2);
    else if (bare.size() > 1 && bare[0] == '_') bare.remove_prefix(1);
    return better(match(name, query), match(bare, query));
}

// C#'s other name for a type. Unity Mono games list float as Single.
std::string other_name(const std::string& type)
{
    static const std::pair<const char*, const char*> names[] = {
        { "float", "single" }, { "int", "int32" }, { "uint", "uint32" }, { "long", "int64" }, { "ulong", "uint64" },
        { "short", "int16" }, { "ushort", "uint16" }, { "bool", "boolean" } };
    for (auto& [a, b] : names) {
        if (type == a) return b;
        if (type == b) return a;
    }
    return type;
}

struct Hit
{
    int rank = 0;
    bool system = false;
    size_t length = 0;
    std::string title, head, member, sig;
    char what = 0;  // 0 for a type, else the member's letter
    size_t fields = 0, methods = 0, live = 0;  // a shape row's counts
    auto order() const { return std::tie(rank, system, length, title); }
};

// The best rows of all that match, without keeping all that match.
struct Best
{
    size_t keep, total = 0;
    std::vector<Hit> hits;
    Hit worst;
    bool full = false;

    // False when a row ranked like this cannot be among the best.
    bool wants(int rank, bool system, size_t length) const
    {
        return !full || std::tie(rank, system, length) <= std::tie(worst.rank, worst.system, worst.length);
    }
    void add(Hit hit)
    {
        hits.push_back(std::move(hit));
        if (hits.size() >= keep * 4) trim();
    }
    void trim()
    {
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.order() < b.order(); });
        if (hits.size() < keep) return;
        hits.resize(keep);
        worst = hits.back();
        full = true;
    }
};

json result_row(const Hit& hit)
{
    const std::string_view head = hit.head;
    json out = { { "type", identity(head) }, { "title", hit.title } };
    if (!hit.what) {
        const std::string_view kind = cell(head, 5), ns = cell(head, 3), module = module_of(head);
        out["group"] = "class";
        out["subtitle"] = std::string(ns) + (module.empty() ? "" : " in " + std::string(module));
        out["kind"] = kind == "struct" || kind == "enum" || kind == "interface" ? std::string(kind) : "class";
        return out;
    }
    out["group"] = "member";
    out["member"] = hit.member;
    out["subtitle"] = hit.what == 'm' ? "method" : std::string(hit.what == 'v' ? std::string_view(hit.sig) : value_type(hit.what, hit.sig));
    out["kind"] = hit.what == 'f' ? "field" : hit.what == 'p' ? "property" : hit.what == 'm' ? "method" : hit.what == 'e' ? "event" : "value";
    return out;
}

struct Wanted
{
    bool values = true, functions = true, types = true, objects = true;
};

// Every type and member whose name (or value type) matches query. Returns {results, more, partial, note}.
json list_search(const fs::path& file, const std::string& query, bool by_type, const Wanted& want)
{
    Best types_found{ kTypes }, members{ kMembers };
    std::string head, title;
    const std::string other = other_name(query);
    bool system = false;
    std::set<std::string, std::less<>> in_type;  // overloads show once
    std::lock_guard lock(lists_mutex());
    each_line(file, [&](std::string_view line) {
        if (line.starts_with('@')) {
            head = line;
            title = cell(line, 2);
            system = system_module(module_of(line));
            in_type.clear();
            if (!want.types || by_type) return;
            const int rank = match(title, query);
            if (rank < 0) return;
            types_found.total++;
            if (types_found.wants(rank, system, title.size())) types_found.add({ rank, system, title.size(), title, head });
            return;
        }
        if (head.empty() || line.size() < 2 || line[1] != '\t') return;  // the header and END
        const char what = line[0];
        if (what == 'm' ? !want.functions : !want.values) return;
        const std::string_view name = cell(line, 1), sig = cell(line, 2);
        const std::string_view type = value_type(what, sig);
        const int rank = by_type ? better(match(type, query), match(type, other)) : match_member(name, query);
        if (rank < 0 || (what == 'm' && !in_type.emplace(name).second)) return;
        members.total++;
        const size_t length = title.size() + 1 + name.size();
        if (!members.wants(rank, system, length)) return;
        members.add({ rank, system, length, title + "." + std::string(name), head, std::string(name), std::string(sig), what });
    });
    json results = json::array(), more = json::object();
    for (auto [found, key] : { std::pair{ &types_found, "class" }, std::pair{ &members, "member" } }) {
        found->trim();
        for (auto& hit : found->hits) results.push_back(result_row(hit));
        more[key] = found->total - found->hits.size();
    }
    const bool partial = more["class"] != 0 || more["member"] != 0;
    return { { "results", results }, { "more", more }, { "partial", partial }, { "note", "" } };
}

// ---------- used by ----------

// A class as features, signatures and the list name it.
struct Names
{
    std::string module, ns, name, full, path;
};

std::string dotted(std::string s)
{
    std::replace(s.begin(), s.end(), '+', '.');
    return s;
}

// The list's line for a class that is named by some of these. An exact path or full name wins over
// a short name, which is how Unreal's Explorer names a class the list calls AItem. Then game code
// wins over the engine's.
std::string find_type(const fs::path& file, const Names& want)
{
    std::string found;
    int best = 4;  // lower is better
    each_line(file, [&](std::string_view line) {
        if (!line.starts_with('@') || !best) return;
        const std::string_view full = cell(line, 1), path = cell(line, 4);
        int rank;
        if (!want.path.empty() ? path == want.path : full == want.full && (want.module.empty() || module_of(line) == want.module))
            rank = 0;
        else if (cell(line, 2) == want.full || (!path.empty() && path.substr(path.rfind('.') + 1) == want.full))
            rank = 2;
        else
            return;
        rank += system_module(module_of(line));
        if (rank < best) best = rank, found = line;
    });
    return found;
}

// Whether a signature names the class as a whole word, so Item is in List<Item> but not in ItemSlot.
bool names_type(std::string_view sig, const Names& type)
{
    auto word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '+' || c == '`' || (c & 0x80);
    };
    const std::string_view inner = std::string_view(type.name).substr(type.name.rfind('.') + 1);  // of Outer.Inner
    for (size_t i = 0; i < sig.size();) {
        size_t end = i;
        while (end < sig.size() && word(sig[end])) end++;
        if (end > i) {
            const std::string token = dotted(std::string(sig.substr(i, end - i)));
            if (token == type.full || token == type.name || token == inner) return true;
        }
        i = end + 1;
    }
    return false;
}

// Classes built on this one, and everything whose type names it. Adds to rows and more.
void list_uses(const fs::path& file, const Names& type, json& rows, size_t& more)
{
    std::string head;
    size_t children = 0, typed = 0;
    std::set<std::string, std::less<>> in_type;
    each_line(file, [&](std::string_view line) {
        if (line.starts_with('@')) {
            head = line;
            in_type.clear();
            std::string_view base = cell(line, 6);
            base = base.substr(0, base.find('<'));
            const std::string full = dotted(std::string(base));
            if (full.empty() || (full != type.full && full != type.name)) return;
            if (++children > kUses) more++;
            else rows.push_back({ { "how", "child" }, { "type", identity(head) }, { "title", cell(line, 2) } });
            return;
        }
        if (head.empty() || line.size() < 2 || line[1] != '\t' || line[0] == 'v') return;
        const std::string_view name = cell(line, 1), sig = cell(line, 2);
        // A constant's value is not a type.
        if (!names_type(sig.substr(0, sig.find(" = ")), type) || !in_type.emplace(name).second) return;
        if (++typed > kUses) more++;
        else
            rows.push_back({ { "how", "typeof" }, { "type", identity(head) }, { "member", name },
                             { "title", std::string(cell(head, 2)) + "." + std::string(name) }, { "via", sig } });
    });
}

std::string text_of(const json& args, const char* key)
{
    const auto it = args.find(key);
    if (it == args.end() || it->is_null()) return {};
    if (!it->is_string()) throw std::runtime_error(std::format("{} must be text.", key));
    return it->get<std::string>();
}

// Names come from game memory and may not be text the dashboard can read.
json readable(const json& j)
{
    return json::parse(j.dump(-1, ' ', false, json::error_handler_t::replace));
}

// ---------- find by shape ----------

bool same_text(std::string_view text, std::string_view lower) { return text.size() == lower.size() && match(text, lower) == 0; }

std::string_view leaf_of(std::string_view type) { return type.substr(type.find_last_of(".+") + 1); }

// A type as the user typed it. "int" also means Int32, and a short name means it in any namespace.
struct TypeWant
{
    std::vector<std::string> names;  // lower case
    bool whole = false;              // generic arguments count
    bool full = false;               // the namespace counts

    explicit TypeWant(std::string query)
    {
        query = util::lower(util::trim(query));
        if (query.starts_with("system.")) query = query.substr(7);
        whole = query.find('<') != std::string::npos;
        full = !whole && query.find_first_of(".+") != std::string::npos;
        names = { query };
        if (const std::string other = other_name(query); other != query) names.push_back(other);
        static const std::pair<const char*, const char*> more[] = {
            { "string", "fstring" }, { "vector3", "fvector" }, { "vector", "fvector" }, { "vector2", "fvector2d" }, { "byte", "uint8" }, { "sbyte", "int8" } };
        for (auto& [a, b] : more) {
            if (query == a) names.push_back(b);
            if (query == b) names.push_back(a);
        }
    }

    bool is(std::string_view type) const
    {
        if (!whole) type = type.substr(0, type.find('<'));
        while (!type.empty() && (type.back() == '&' || type.back() == '*')) type.remove_suffix(1);
        if (!whole && !full) type = leaf_of(type);
        for (auto& name : names)
            if (same_text(type, name)) return true;
        return false;
    }
};

struct Range
{
    size_t min = 0, max = SIZE_MAX;
    bool has(size_t n) const { return n >= min && n <= max; }
};

struct Shape
{
    std::string name, module;  // lower case
    std::optional<TypeWant> base, returns;
    std::vector<std::pair<TypeWant, Range>> fields;
    std::vector<TypeWant> ordered;
    Range field_count, method_count;
    std::optional<std::vector<std::optional<TypeWant>>> params;  // an empty one is "*"
    bool game_only = true, counted = false;
    bool hide_empty = false, live = false, class_list = false;
    size_t limit = 200;

    bool conditions() const
    {
        return !name.empty() || !module.empty() || base || returns || params || !fields.empty() || !ordered.empty() || counted || live ||
               class_list;
    }
};

size_t whole_number(const json& v, const char* what)
{
    if (!v.is_number_integer() || v.get<int64_t>() < 0) throw std::runtime_error(std::format("{} must be a whole number, 0 or more.", what));
    return static_cast<size_t>(v.get<int64_t>());
}

const json* given(const json& args, const char* key)
{
    const auto it = args.find(key);
    return it == args.end() || it->is_null() ? nullptr : &*it;
}

bool flag(const json& args, const char* key, bool fallback)
{
    const json* v = given(args, key);
    if (!v) return fallback;
    if (!v->is_boolean()) throw std::runtime_error(std::format("{} must be true or false.", key));
    return v->get<bool>();
}

const json& short_list(const json& v, const char* what)
{
    if (!v.is_array() || v.size() > 32) throw std::runtime_error(std::format("{} must be a list of up to 32.", what));
    return v;
}

std::string type_name(const json& v, const char* what)
{
    if (!v.is_string() || util::trim(v.get<std::string>()).empty()) throw std::runtime_error(std::format("{} must be the name of a type.", what));
    return v.get<std::string>();
}

Range range_of(const json& v, const char* what, size_t min)
{
    if (!v.is_object()) throw std::runtime_error(std::format("{} must have a min or a max.", what));
    Range out{ min };
    if (const json* n = given(v, "max")) out.max = whole_number(*n, what), out.min = std::min(out.min, out.max);
    if (const json* n = given(v, "min")) out.min = whole_number(*n, what);
    return out;
}

Shape shape_of(const json& args)
{
    Shape s;
    s.name = util::lower(util::trim(text_of(args, "name")));
    s.module = util::lower(util::trim(text_of(args, "module")));
    if (const std::string base = util::trim(text_of(args, "base")); !base.empty()) s.base.emplace(base);
    if (const std::string returns = util::trim(text_of(args, "returns")); !returns.empty()) s.returns.emplace(returns);
    if (const json* list = given(args, "fields"))
        for (auto& f : short_list(*list, "fields")) {
            if (!f.is_object() || !f.contains("type")) throw std::runtime_error("Each of fields needs a type.");
            s.fields.emplace_back(TypeWant(type_name(f["type"], "A field's type")), range_of(f, "fields", 1));
        }
    if (const json* list = given(args, "ordered"))
        for (auto& t : short_list(*list, "ordered")) s.ordered.emplace_back(type_name(t, "Each of ordered"));
    if (const json* list = given(args, "params")) {
        s.params.emplace();
        for (auto& t : short_list(*list, "params")) {
            const std::string type = type_name(t, "Each of params");
            if (type == "*") s.params->emplace_back();
            else s.params->emplace_back(TypeWant(type));
        }
    }
    for (auto [key, range] : { std::pair{ "field_count", &s.field_count }, std::pair{ "method_count", &s.method_count } })
        if (const json* v = given(args, key)) {
            *range = range_of(*v, key, 0);
            s.counted = s.counted || range->min > 0 || range->max != SIZE_MAX;
        }
    s.game_only = flag(args, "game_only", true);
    s.hide_empty = flag(args, "hide_empty", false);
    s.live = flag(args, "live", false);
    s.class_list = flag(args, "classes", false);
    if (const json* n = given(args, "limit")) s.limit = std::clamp<size_t>(whole_number(*n, "limit"), 1, 1000);
    return s;
}

// The parts of a saved method: "static Dictionary<int, int> (string, bool&)".
bool method_fits(std::string_view sig, const Shape& want, bool unreal)
{
    if (sig.starts_with("static ")) sig.remove_prefix(7);
    const size_t open = sig.rfind(" (");
    if (open == std::string_view::npos || !sig.ends_with(')')) return false;
    const std::string_view ret = sig.substr(0, open), inside = sig.substr(open + 2, sig.size() - open - 3);
    if (want.returns && !want.returns->is(ret)) return false;
    if (!want.params) return true;
    std::vector<std::string_view> params;
    for (size_t from = 0, i = 0, depth = 0; i <= inside.size() && !inside.empty(); i++) {
        if (i < inside.size() && (inside[i] == '<' || inside[i] == '[')) depth++;
        else if (i < inside.size() && (inside[i] == '>' || inside[i] == ']') && depth) depth--;
        else if (i == inside.size() || (inside[i] == ',' && !depth)) {
            std::string_view p = inside.substr(from, i - from);
            while (p.starts_with(' ')) p.remove_prefix(1);
            params.push_back(p);
            from = i + 1;
        }
    }
    // Unreal keeps what a function gives back as its last parameter.
    if (unreal && ret != "void" && !params.empty() && params.back() == ret) params.pop_back();
    if (params.size() != want.params->size()) return false;
    for (size_t i = 0; i < params.size(); i++)
        if (const auto& w = (*want.params)[i]; w && !w->is(params[i])) return false;
    return true;
}

// What each class is built on, by full name, to follow a chain of bases.
struct Parent
{
    std::string base, leaf;  // leaf: Actor for /Script/Engine.Actor, which the list calls AActor
};
using Parents = std::unordered_map<std::string, Parent>;

std::string parent_key(std::string_view name) { return dotted(std::string(name.substr(0, name.find('<')))); }

Parents parents_of(const fs::path& file)
{
    Parents out;
    each_line(file, [&](std::string_view line) {
        if (!line.starts_with('@')) return;
        const std::string_view path = cell(line, 4);
        out.emplace(parent_key(cell(line, 1)),
                    Parent{ std::string(cell(line, 6)), path.empty() ? std::string() : std::string(path.substr(path.find_last_of("./") + 1)) });
    });
    return out;
}

bool built_on(std::string_view base, const TypeWant& want, const Parents& parents)
{
    for (int depth = 0; !base.empty() && depth < 64; depth++) {  // a damaged list could go in a circle
        if (want.is(base)) return true;
        const auto found = parents.find(parent_key(base));
        if (found == parents.end()) return false;
        if (!found->second.leaf.empty() && want.is(found->second.leaf)) return true;
        base = found->second.base;
    }
    return false;
}

// How many objects of each class there are, by the class's path, or else its file, namespace and name.
using Live = std::unordered_map<std::string, size_t>;

std::string live_key(std::string_view module, std::string_view ns, std::string_view name)
{
    std::string file = util::lower(std::string(module));
    if (file.ends_with(".dll")) file.resize(file.size() - 4);
    return std::format("{}|{}|{}", file, ns, name);
}

// 0 when the type has no object. An engine that cannot name a class's file leaves it out.
size_t live_count(const Live& live, std::string_view head)
{
    const std::string_view path = cell(head, 4), ns = cell(head, 3), name = cell(head, 2);
    for (const std::string& key : { std::string(path), live_key(module_of(head), ns, name), live_key("", ns, name) })
        if (const auto found = live.find(key); !key.empty() && found != live.end()) return found->second;
    return 0;
}

// The engine's live objects, kept for 2 seconds: a search box asks again with every letter.
json live_now(Engine& e)
{
    static std::mutex mutex;
    static std::map<const Engine*, std::pair<std::chrono::steady_clock::time_point, json>> cache;
    std::lock_guard lock(mutex);
    const auto found = cache.find(&e);
    if (found != cache.end() && std::chrono::steady_clock::now() - found->second.first < std::chrono::seconds(2)) return found->second.second;
    json now = readable(e.live_types(json::object()));
    cache[&e] = { std::chrono::steady_clock::now(), now };
    return now;
}

// live: null to keep classes with no object in the game too.
json shape_search(const fs::path& file, const Shape& want, bool unreal, const Live* live)
{
    std::lock_guard lock(lists_mutex());
    const Parents parents = want.base ? parents_of(file) : Parents();
    Best found{ want.limit };

    std::string head, sample;
    std::vector<std::string> types;  // instance fields in order, only when asked for
    std::vector<size_t> counts;
    size_t fields = 0, methods = 0, objects = 0, shown = 0;
    bool wanted = false, method_found = false, members = false;

    auto finish = [&] {
        if (!wanted) return;
        wanted = false;
        if (want.hide_empty && !members) return;
        if (!want.field_count.has(fields) || !want.method_count.has(methods)) return;
        if ((want.returns || want.params) && !method_found) return;
        for (size_t i = 0; i < counts.size(); i++)
            if (!want.fields[i].second.has(counts[i])) return;
        if (!want.ordered.empty() &&
            std::search(types.begin(), types.end(), want.ordered.begin(), want.ordered.end(),
                        [](const std::string& type, const TypeWant& w) { return w.is(type); }) == types.end())
            return;
        const std::string_view title = cell(head, 2);
        const bool system = system_module(module_of(head));
        const int rank = want.name.empty() ? 0 : better(match(title, want.name), match(cell(head, 1), want.name));
        found.total++;
        if (!found.wants(rank, system, title.size())) return;
        found.add({ rank, system, title.size(), std::string(title), head, sample, "", 0, fields, methods, objects });
    };

    each_line(file, [&](std::string_view line) {
        if (line.starts_with('@')) {
            finish();
            const std::string_view module = module_of(line);
            if (want.game_only && system_module(module)) return;
            if (!want.module.empty() && match(module, want.module) < 0) return;
            if (!want.name.empty() && match(cell(line, 2), want.name) < 0 && match(cell(line, 1), want.name) < 0) return;
            if (want.base && !built_on(cell(line, 6), *want.base, parents)) return;
            if (live && !(objects = live_count(*live, line))) return;
            wanted = true;
            head = line;
            sample.clear();
            types.clear();
            counts.assign(want.fields.size(), 0);
            fields = methods = shown = 0;
            method_found = members = false;
            return;
        }
        if (line.starts_with("END ")) return finish();
        if (!wanted || line.size() < 2 || line[1] != '\t') return;
        members = true;
        if (line[0] == 'm') {
            methods++;
            if ((want.returns || want.params) && !method_found) method_found = method_fits(cell(line, 2), want, unreal);
        } else if (line[0] == 'f') {
            const std::string_view sig = cell(line, 2);
            if (sig.starts_with("static ") || sig.starts_with("const ")) return;
            const std::string_view type = value_type('f', sig);
            fields++;
            bool asked = want.fields.empty() && want.ordered.empty();
            for (size_t i = 0; i < counts.size(); i++)
                if (want.fields[i].first.is(type)) counts[i]++, asked = true;
            for (auto& w : want.ordered) asked = asked || w.is(type);
            if (asked && ++shown <= 3) sample += std::format("{}{} {}", sample.empty() ? "" : "\n", type, cell(line, 1));
            if (!want.ordered.empty()) types.emplace_back(type);
        }
    });

    found.trim();
    json results = json::array();
    for (auto& hit : found.hits) {
        json row = result_row(Hit{ .title = hit.title, .head = hit.head });
        row.erase("group");
        row["base"] = cell(hit.head, 6);
        row["fields"] = hit.fields;
        row["methods"] = hit.methods;
        if (live) row["live"] = hit.live;
        row["sample"] = json::array();
        for (std::string_view rest = hit.member; !rest.empty();) {
            const size_t end = rest.find('\n');
            row["sample"].push_back(rest.substr(0, end));
            rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        }
        results.push_back(std::move(row));
    }
    const bool partial = found.total > results.size();
    return { { "results", std::move(results) }, { "total", found.total }, { "partial", partial }, { "live_note", "" }, { "note", "" } };
}
}

json types_status(Engine& e)
{
    if (detail::player()) return { { "state", "none" }, { "count", 0 }, { "note", "An exported menu keeps no list." } };
    std::string error;
    {
        std::lock_guard lock(g_jobs_mutex);
        if (auto it = g_jobs.find(e.id()); it != g_jobs.end()) {
            const Job& job = it->second;
            if (job.building) {
                json out = { { "state", "building" }, { "count", job.count.load() } };
                if (job.waiting) out["note"] = "Waiting for the dump to finish.";
                return out;
            }
            error = job.error;
        }
    }
    fs::path file;
    ListInfo info;
    if (ready_list(e, file, info)) return readable({ { "state", "ready" }, { "count", info.types }, { "label", info.label } });
    if (!error.empty()) return readable({ { "state", "failed" }, { "count", 0 }, { "note", error } });
    json out = { { "state", "none" }, { "count", 0 } };
    if (info.ok) out["note"] = "The game has updated since the list was made.";
    return out;
}

json types_build(Engine& e, const json& args)
{
    const auto refresh = args.find("refresh");
    if (refresh != args.end() && !refresh->is_boolean()) throw std::runtime_error("refresh must be true or false.");
    const bool again = refresh != args.end() && refresh->get<bool>();
    fs::path file;
    ListInfo info;
    if (detail::player() || (!again && ready_list(e, file, info))) return types_status(e);
    if (snapshot_base().empty())
        return { { "state", "failed" }, { "count", 0 }, { "note", "Seer does not know which game this is, so it cannot keep a list." } };
    {
        std::lock_guard lock(g_jobs_mutex);
        Job& job = g_jobs[e.id()];
        if (!job.building) {
            if (job.thread.joinable()) job.thread.join();  // it has finished
            job.error.clear();
            job.count = 0;
            job.building = true;
            job.thread = std::thread(build, &e, again, std::ref(job));
        }
    }
    return types_status(e);
}

void types_stop()
{
    g_stop = true;
    std::vector<std::thread*> threads;
    {
        std::lock_guard lock(g_jobs_mutex);
        for (auto& [id, job] : g_jobs)
            if (job.thread.joinable()) threads.push_back(&job.thread);
    }
    // Not under the lock: a thread takes it to say it has finished.
    for (auto* thread : threads) {
        if (detail::shutting_down()) thread->detach();
        else thread->join();
    }
    g_stop = false;
}

json explorer_search(Engine& e, const json& args)
{
    std::string query = util::trim(text_of(args, "query"));
    bool by_type = text_of(args, "by") == "type";
    if (util::lower(query).starts_with("type:")) by_type = true, query = util::trim(query.substr(5));
    Wanted want;
    if (const auto kinds = args.find("kinds"); kinds != args.end()) {
        if (!kinds->is_array()) throw std::runtime_error("kinds must be a list.");
        want = { false, false, false, false };
        for (auto& kind : *kinds) {
            if (kind == "value") want.values = true;
            else if (kind == "function") want.functions = true;
            else if (kind == "type") want.types = true;
            else if (kind == "object") want.objects = true;
            else throw std::runtime_error("kinds can be value, function, type or object.");
        }
    }

    fs::path file;
    ListInfo info;
    if (detail::player() || !ready_list(e, file, info)) {
        json out = e.search(args);
        if (out.is_null()) out = search_generic(e, args);
        out["list"] = types_status(e);
        return out;
    }
    if (query.size() < 2) throw std::runtime_error("type at least 2 letters");
    json out = list_search(file, util::lower(query), by_type, want);
    out["list"] = types_status(e);
    // Objects are alive in the game, so the list does not have them.
    if (want.objects && !by_type) {
        try {
            json only = args;
            only["only"] = "objects";
            const json live = e.search(only);
            if (live.is_object())
                for (auto& row : live.value("results", json::array()))
                    if (row.value("group", "") == "object") out["results"].push_back(row);
        } catch (const std::exception& x) {
            out["note"] = std::format("Objects in the game could not be searched: {}", x.what());
        }
    }
    return readable(out);
}

json explorer_shape(Engine& e, const json& args)
{
    const Shape want = shape_of(args);
    if (!want.conditions()) throw std::runtime_error("Say at least one thing about the class to look for.");
    fs::path file;
    ListInfo info;
    json out = { { "results", json::array() }, { "total", 0 }, { "partial", false }, { "live_note", "" }, { "note", "" } };
    if (!detail::player() && ready_list(e, file, info)) {
        // Asked before the list is locked: it waits for the game's own thread.
        std::optional<Live> live;
        std::string live_note, note;
        bool cut = false;
        if (want.live) {
            try {
                const json now = live_now(e);
                if (now.is_null()) {
                    live_note = "Seer cannot tell which classes are in use in this kind of game.";
                } else {
                    live.emplace();
                    for (auto& t : now.value("types", json::array())) {
                        const std::string path = t.value("path", "");
                        (*live)[path.empty() ? live_key(t.value("module", ""), t.value("ns", ""), t.value("name", "")) : path] +=
                            t.value("count", size_t(0));
                    }
                    note = now.value("note", "");
                    cut = now.value("partial", false);
                }
            } catch (const std::exception& x) {
                live.emplace();  // nothing is known to be in use
                note = std::format("The objects in the game could not be looked at: {}", x.what());
            }
        }
        out = shape_search(file, want, e.id() == "unreal", live ? &*live : nullptr);
        out["live_note"] = live_note;
        out["note"] = note;
        if (cut) out["partial"] = true;
    }
    out["list"] = types_status(e);
    return readable(out);
}

json explorer_used_by(Engine& e, const json& args)
{
    const std::string member = text_of(args, "member"), dir = text_of(args, "dir");
    const auto type = args.find("type");
    const bool live = args.contains("id");
    if (!live && type == args.end()) throw std::runtime_error("Pick a class or a member first.");

    json reply = live ? e.used_by(args) : json();
    if (!reply.is_null() && !reply.value("ready", true)) return reply;
    Names names;
    if (type != args.end() && type->is_object()) {
        names = { text_of(*type, "module"), text_of(*type, "ns"), text_of(*type, "name"), text_of(*type, "full"), text_of(*type, "path") };
        if (names.full.empty()) names.full = names.ns.empty() ? names.name : names.ns + "." + names.name;
    } else if (live) {
        try {
            names.full = dotted(e.class_info({ { "id", args["id"] } }).value("name", ""));
        } catch (const std::exception&) {
            // Not a class the engine can describe: only what its code says is left.
        }
    }
    if (reply.is_null()) {
        reply = { { "ready", true }, { "rows", json::array() }, { "more", 0 }, { "code", false },
                  { "note", live ? "Seer cannot read which code uses this in this kind of game."
                                 : std::format("The game has not loaded {} right now, so its code was not read.", names.full) } };
    } else if (!reply.contains("code")) {
        reply["code"] = true;
    }
    if (!reply.contains("rows")) reply["rows"] = json::array();
    std::string note = reply.value("note", "");
    auto say = [&](const std::string& sentence) { note += (note.empty() ? "" : " ") + sentence; };
    reply["yours"] = json::array();

    if (!names.full.empty()) {
        fs::path file;
        ListInfo info;
        const bool listed = !detail::player() && ready_list(e, file, info);
        std::unique_lock lock(lists_mutex(), std::defer_lock);
        std::string head;
        if (listed) {
            lock.lock();
            head = find_type(file, names);
        }
        if (!head.empty())
            names = { std::string(module_of(head)), std::string(cell(head, 3)), std::string(cell(head, 2)), std::string(cell(head, 1)),
                      std::string(cell(head, 4)) };
        else if (names.name.empty())
            names.name = names.full.substr(names.full.rfind('.') + 1);
        reply["yours"] = used_in(names.full, names.name, names.ns, names.path, member);
        if (member.empty() && dir != "from") {
            if (head.empty()) {
                say(listed ? std::format("The list of types does not have {}.", names.full)
                           : "The list of types is not ready, so classes built on this one and values of this type are not shown.");
            } else {
                size_t more = reply.value("more", size_t{ 0 });
                list_uses(file, names, reply["rows"], more);
                reply["more"] = more;
                if (cell(head, 5) == "interface") say("The list does not say which classes implement an interface.");
                if (reply["rows"].empty())
                    say(std::format("Looked for classes built on {} and for values of this type, and found none.", names.name));
            }
        }
    }
    if (reply["rows"].empty() && note.empty()) note = "Looked at the game's code for this and found nothing that uses it.";
    if (!note.empty()) reply["note"] = note;
    return readable(reply);
}

}
