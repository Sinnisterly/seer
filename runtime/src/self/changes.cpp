// What changed between game versions. A dump, or the search list (typelist.cpp), saves a short
// text form of the type list beside the game's record, keeping the last five builds':
//   <game>.<folder>.types (current), .old, .old2, .old3, .old4
//   SEERTYPES 1
//   {"build": "...", "label": "..."}
//   @<key> <full> <name> <namespace> <path> <kind> <base>     one per type, tab separated
//   <f|p|m|e|v> <name> <signature> [offset]                   its members
//   END <number of types>
// Types are compared one at a time against the saved file, so only an index of it is in memory.
// shortcut: plain text, about 100 bytes a member. Compress it if the project gains a compressor.
#include "self/writers.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/features.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {

std::atomic<unsigned> g_saves{ 0 };  // goes up when the saved lists move
constexpr std::string_view kMagic = "SEERTYPES 1";
constexpr size_t kKept = 5000;  // changes listed besides the user's own, which are all kept
constexpr size_t kSent = 200;   // changes the dashboard gets
// shortcut: a comparison picked in the dashboard holds this many changes, page through the files if a game has more.
constexpr size_t kCompared = 100000;
constexpr const char* kSlots[] = { "current", "old", "old2", "old3", "old4" };
constexpr int kLists = 5;

// base: the game's files without extension.
fs::path list_path(const fs::path& base, const std::string& folder, int slot)
{
    fs::path out = base;
    out += L"." + util::widen(folder) + L"." + util::widen(slot ? kSlots[slot] : "types");
    return out;
}

std::string clean(std::string s)
{
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

std::vector<std::string> cells(std::string_view line)
{
    std::vector<std::string> out;
    for (size_t from = 0;;) {
        const size_t tab = line.find('\t', from);
        out.emplace_back(line.substr(from, tab - from));
        if (tab == std::string_view::npos) return out;
        from = tab + 1;
    }
}

std::string row(std::initializer_list<std::string_view> parts)
{
    std::string out;
    for (auto p : parts) out += (out.empty() ? "" : "\t") + clean(std::string(p));
    return out + "\n";
}

std::string record(const types::Type& t)
{
    const std::string full = t.full(), key = "@" + (t.path.empty() ? t.module + "|" + full : t.path);
    std::string out = row({ key, full, t.name, t.ns, t.path, t.kind, t.base });
    for (auto& f : t.fields) {
        std::string sig = (f.is_static ? "static " : "") + f.type;
        if (f.count > 1) sig += std::format("[{}]", f.count);
        if (f.is_const) sig = "const " + sig + " = " + f.value;
        out += row({ "f", f.name, sig, f.offset < 0 || f.is_const ? std::string() : std::format("0x{:X}", f.offset) });
    }
    for (auto& p : t.properties) out += row({ "p", p.name, p.type, "" });
    // No code address: it moves with every build.
    for (auto& m : t.methods) {
        std::string sig = (m.is_static ? "static " : "") + m.ret + " (";
        for (auto& p : m.params) sig += (sig.back() == '(' ? "" : ", ") + p.type;
        out += row({ "m", m.name, sig + ")", "" });
    }
    for (auto& [type, name] : t.events) out += row({ "e", name, type, "" });
    for (auto& v : t.values) out += row({ "v", v.name, v.value.dump(), "" });
    return out;
}

// Where each type sits in a saved file.
struct Saved
{
    struct Entry
    {
        uint64_t at = 0;
        uint32_t size = 0;
        bool seen = false;
    };
    std::unordered_map<std::string, Entry> types;
    std::string build, label;
    std::ifstream in;

    // False when the file is damaged. Every line is checked, so a cut or edited file is never compared.
    bool open(const fs::path& file)
    {
        in = std::ifstream(file, std::ios::binary);
        std::string line;
        uint64_t at = 0;
        auto next = [&] {
            if (!std::getline(in, line)) return false;
            at += line.size() + 1;
            return true;
        };
        if (!next() || line != kMagic || !next()) return false;
        const json head = json::parse(line, nullptr, false);
        if (!head.is_object() || !head.contains("build") || !head["build"].is_string() || !head.contains("label") || !head["label"].is_string())
            return false;
        build = head["build"];
        label = head["label"];
        Entry* current = nullptr;
        for (uint64_t start = at; next(); start = at) {
            if (line.starts_with("END ")) {
                if (line.substr(4) != std::to_string(types.size())) return false;
                in.clear();
                return true;
            }
            const auto tabs = std::count(line.begin(), line.end(), '\t');
            if (tabs == 6 && line.starts_with("@")) current = &(types[line.substr(0, line.find('\t'))] = { start, 0, false });
            else if (!current || tabs != 3 || line[1] != '\t' || std::string_view("fpmev").find(line[0]) == std::string_view::npos) return false;
            current->size = static_cast<uint32_t>(at - current->at);
        }
        return false;
    }

    std::string read(const Entry& e)
    {
        std::string out(e.size, '\0');
        in.seekg(static_cast<std::streamoff>(e.at));
        in.read(out.data(), e.size);
        in.clear();
        return out;
    }
};

// A class member the user's features or bindings name.
struct Use
{
    std::string label, ns, member;
};

std::vector<std::string> words(const json& j)
{
    std::vector<std::string> out;
    if (j.is_string()) out.push_back(j.get<std::string>());
    if (j.is_array())
        for (auto& v : j)
            if (v.is_string()) out.push_back(v.get<std::string>());
    return out;
}

// Finds every {class, field|property|method|function} in the features and the bindings.
// label: the nearest name above it. renamed: binding name -> the feature that uses it.
void find_uses(const json& j, const std::string& label, const std::map<std::string, std::string>& renamed,
               std::multimap<std::string, Use>& uses)
{
    if (j.is_array()) {
        for (auto& v : j) find_uses(v, label, renamed, uses);
        return;
    }
    if (!j.is_object()) return;
    std::string name = j.contains("name") && j["name"].is_string() ? j["name"].get<std::string>() : label;
    if (j.contains("class")) {
        const auto feature = renamed.find(name);
        Use use{ feature == renamed.end() ? name : feature->second, j.contains("ns") && j["ns"].is_string() ? j["ns"].get<std::string>() : "", "" };
        for (auto& cls : words(j["class"])) {
            bool member = false;
            for (auto* key : { "field", "property", "method", "function", "member" })
                if (j.contains(key))
                    for (auto& m : words(j[key])) use.member = m, uses.emplace(cls, use), member = true;
            use.member.clear();
            if (!member) uses.emplace(cls, use);
        }
    }
    for (auto& [key, value] : j.items()) find_uses(value, key == "target" || key == "entry" || key == "ref" ? name : key, renamed, uses);
}

using Uses = std::multimap<std::string, Use>;

Uses uses_of(const json& saved)
{
    std::map<std::string, std::string> renamed;
    for (auto& f : saved.value("features", json::array()))
        if (f.is_object() && f.contains("target") && f["target"].is_object() && f["target"].value("type", "") == "target")
            renamed[f["target"].value("name", "")] = f.value("name", "");
    Uses uses;
    find_uses(saved.value("features", json::array()), "", renamed, uses);
    find_uses(saved.value("bindings", json::object()), "", renamed, uses);
    return uses;
}

Uses current_uses()
{
    return uses_of({ { "features", features::list_json() }, { "bindings", targets::document() } });
}

// Calls found(label) for each use of the class (or its member) until it returns true. A feature
// may name a class by its full name, its name or the end of its path.
template <class Found>
void uses_on(const Uses& uses, const std::string& full, const std::string& name, const std::string& ns, const std::string& path,
             const std::string& member, Found found)
{
    std::vector<std::pair<std::string, bool>> names = { { full, false }, { name, true } };
    if (const size_t dot = path.rfind('.'); dot != std::string::npos) names.push_back({ path.substr(dot + 1), false });
    for (auto& [known, check_ns] : names)
        for (auto [it, end] = uses.equal_range(known); it != end; ++it) {
            const Use& use = it->second;
            if ((!check_ns || use.ns.empty() || use.ns == ns) && (member.empty() || use.member == member))
                if (found(use.label)) return;
        }
}

struct Change
{
    std::string what, type, member, from, to, yours;

    std::string line() const
    {
        std::string out = type + (member.empty() ? "" : "." + member);
        if (what == "moved") out += " moved from " + from + " to " + to;
        else if (what == "changed") out += " changed from " + from + " to " + to;
        else out += " " + what;
        return out;
    }
    json to_json() const
    {
        json j = { { "what", what }, { "type", type } };
        for (auto& [key, value] : { std::pair{ "member", &member }, std::pair{ "from", &from }, std::pair{ "to", &to }, std::pair{ "yours", &yours } })
            if (!value->empty()) j[key] = *value;
        return j;
    }
};

// Turns the differences between two saved lists into changes, the user's own apart.
struct Diff
{
    Uses uses;
    size_t keep = kKept;
    std::map<std::string, size_t> counts{ { "added", 0 }, { "removed", 0 }, { "moved", 0 }, { "changed", 0 } };
    std::vector<Change> yours, others;

    size_t total() { return counts["added"] + counts["removed"] + counts["moved"] + counts["changed"]; }

    // now: one type of the newer list. old: the older list, which may or may not have it.
    void compare(Saved& old, const std::string& now)
    {
        const std::string head = now.substr(0, now.find('\n'));
        auto it = old.types.find(head.substr(0, head.find('\t')));
        if (it == old.types.end()) {
            const auto c = cells(head);
            note({ "added", c[1] }, c);
            return;
        }
        it->second.seen = true;
        if (const std::string was = old.read(it->second); was != now) diff(was, now);
    }

    // After every type of the newer list went through compare().
    void removed(Saved& old)
    {
        for (auto& [key, entry] : old.types)
            if (!entry.seen) {
                const std::string was = old.read(entry);
                const auto head = cells(std::string_view(was).substr(0, was.find('\n')));
                note({ "removed", head.size() > 1 ? head[1] : key }, head);
            }
    }

    void note(Change c, const std::vector<std::string>& head)
    {
        // head: key, full, name, namespace, path, kind, base
        if (head.size() == 7 && c.what != "added")
            uses_on(uses, head[1], head[2], head[3], head[4], c.member, [&](const std::string& label) { return !(c.yours = label).empty(); });
        counts[c.what]++;
        if (!c.yours.empty()) yours.push_back(std::move(c));
        else if (others.size() < keep) others.push_back(std::move(c));
    }

    void diff(const std::string& was, const std::string& now)
    {
        using Members = std::map<std::pair<std::string, std::string>, std::vector<std::pair<std::string, std::string>>>;
        std::vector<std::string> head;
        auto read = [&](const std::string& block, Members& out) {
            const auto lines = util::split(block, '\n');
            head = cells(lines.front());
            for (size_t i = 1; i < lines.size(); i++)
                if (auto c = cells(lines[i]); c.size() == 4) out[{ c[0], c[1] }].push_back({ c[2], c[3] });
        };
        Members before, after;
        read(was, before);
        const auto old_head = head;
        read(now, after);
        const std::string type = head[1];
        if (old_head[5] != head[5] || old_head[6] != head[6]) {
            auto shape = [](const std::vector<std::string>& h) { return h[6].empty() ? h[5] : h[5] + " : " + h[6]; };
            note({ "changed", type, "", shape(old_head), shape(head) }, head);
        }
        for (auto& [key, old] : before) {
            const std::string& name = key.second;
            auto found = after.find(key);
            if (found == after.end()) {
                for (size_t i = 0; i < old.size(); i++) note({ "removed", type, name }, head);
                continue;
            }
            auto was_left = old, now_left = found->second;
            // Overloads pair up by signature first. What is left over was changed, added or removed.
            std::erase_if(was_left, [&](auto& a) {
                auto same = std::find_if(now_left.begin(), now_left.end(), [&](auto& b) { return a.first == b.first; });
                if (same == now_left.end()) return false;
                if (!a.second.empty() && !same->second.empty() && a.second != same->second)
                    note({ "moved", type, name, a.second, same->second }, head);
                now_left.erase(same);
                return true;
            });
            if (was_left.size() == 1 && now_left.size() == 1) note({ "changed", type, name, was_left[0].first, now_left[0].first }, head);
            else {
                for (size_t i = 0; i < was_left.size(); i++) note({ "removed", type, name }, head);
                for (size_t i = 0; i < now_left.size(); i++) note({ "added", type, name }, head);
            }
        }
        for (auto& [key, now_members] : after)
            if (!before.contains(key))
                for (size_t i = 0; i < now_members.size(); i++) note({ "added", type, key.second }, head);
    }
};

class Changes : public Writer
{
public:
    // dump: empty when only the list is saved, with nothing compared or reported.
    Changes(const fs::path& dump, const std::string& folder, const std::string& engine, fs::path base, Build build, const json& saved)
        : m_folder(folder), m_engine(engine), m_build(std::move(build))
    {
        if (!dump.empty()) m_report.emplace(dump, folder + "/changes.txt");
        for (int i = 0; i < kLists; i++) m_lists[i] = list_path(base, folder, i);
        m_part = base, m_part += L"." + util::widen(folder) + L".part";

        std::error_code ec;
        fs::create_directories(m_part.parent_path(), ec);
        // The saved list from this same build stays put, so a second dump still compares with the version before it.
        fs::path against = m_lists[1];
        if (fs::exists(m_lists[0], ec)) {
            if (!m_old.open(m_lists[0])) m_damaged = true;
            else if (m_old.build != m_build.key) m_rotate = true, against = m_lists[0];
        }
        if (!m_damaged && !m_rotate) {
            m_old = Saved{};
            if (m_report && fs::exists(against, ec) && !m_old.open(against)) m_damaged = true;
        }
        m_compare = m_report && !m_damaged && fs::exists(against, ec);
        if (!m_compare) m_old = Saved{};

        m_diff.uses = uses_of(saved);

        m_out.open(m_part, std::ios::binary | std::ios::trunc);
        m_out << kMagic << '\n'
              << json{ { "build", m_build.key }, { "label", m_build.label } }.dump(-1, ' ', false, json::error_handler_t::replace) << '\n';
    }

    ~Changes() override
    {
        std::error_code ec;
        if (m_out.is_open()) m_out.close();
        fs::remove(m_part, ec);
    }

    void add(const types::Type& t) override
    {
        const std::string now = record(t);
        if (!m_seen.insert(now.substr(0, now.find('\t'))).second) return;  // the same type twice
        m_out << now;
        m_count++;
        if (m_compare) m_diff.compare(m_old, now);
    }

    void finish(Written& out) override
    {
        if (!m_report) {
            if (m_count) save();
            return;
        }
        json result = { { "folder", m_folder }, { "engine", m_engine } };
        std::string report, sentence;
        std::error_code ec;
        if (!m_count) {
            result["state"] = "unavailable";
            sentence = "The game reported no types, so nothing was compared.";
        } else {
            save();
            if (m_compare) m_diff.removed(m_old);
            if (m_damaged) {
                result["state"] = "damaged";
                sentence = "The saved type list from the last version was damaged, so there is nothing to compare this time.";
            } else if (!m_compare) {
                result["state"] = "first";
                sentence = "This is the first version of this game Seer has a type list for, so there is nothing to compare yet.";
            } else {
                result["since"] = m_old.label;
                auto& counts = m_diff.counts;
                auto& yours = m_diff.yours;
                auto& others = m_diff.others;
                const size_t total = m_diff.total();
                result["state"] = total ? "changed" : "same";
                if (!total) sentence = "Nothing changed since version " + m_old.label + ".";
                else {
                    result["counts"] = { { "added", counts["added"] }, { "removed", counts["removed"] },
                                         { "moved", counts["moved"] }, { "changed", counts["changed"] } };
                    report = std::format("What changed since version {}\r\n{} added, {} removed, {} moved, {} changed.\r\n", m_old.label,
                                         counts["added"], counts["removed"], counts["moved"], counts["changed"]);
                    json items = json::array();
                    auto list = [&](const char* title, const std::vector<Change>& changes) {
                        if (changes.empty()) return;
                        report += std::string("\r\n") + title + "\r\n";
                        for (auto& c : changes) {
                            report += "  " + (c.yours.empty() ? "" : c.yours + ": ") + c.line() + "\r\n";
                            if (items.size() < kSent) items.push_back(c.to_json());
                        }
                    };
                    list("Your features and bindings", yours);
                    list(yours.empty() ? "Changes" : "Everything else", others);
                    if (total > yours.size() + others.size())
                        report += std::format("\r\n{} more changes are not listed.\r\n", total - yours.size() - others.size());
                    result["items"] = std::move(items);
                    result["total"] = total;
                }
            }
        }
        if (!sentence.empty()) {
            result["note"] = sentence;
            report = sentence + "\r\n";
        }
        m_report->write(report);
        m_report->finish(out);
        // Names come from game memory and may not be text the dashboard can read.
        out.changes.push_back(json::parse(result.dump(-1, ' ', false, json::error_handler_t::replace)));
    }

private:
    void save()
    {
        m_out << "END " << m_count << '\n';
        m_out.close();
        std::error_code ec;
        std::lock_guard lock(lists_mutex());
        if (m_out && m_rotate) {
            m_old.in.close();
            // Older lists move down only as far as the first free place, so a move that was cut short loses none.
            int free = 1;
            while (free < kLists - 1 && fs::exists(m_lists[free], ec)) free++;
            ec.clear();
            for (int i = free; i > 0 && !ec; i--) fs::rename(m_lists[i - 1], m_lists[i], ec);
            if (!ec && m_compare) m_old.in.open(m_lists[1], std::ios::binary);
        }
        if (m_out && !ec) fs::rename(m_part, m_lists[0], ec);
        g_saves++;
        if (!m_out || ec) throw std::runtime_error("Could not save the type list to compare with next time. The disk may be full.");
    }

    std::optional<Stream> m_report;
    std::string m_folder, m_engine;
    Build m_build;
    fs::path m_lists[kLists], m_part;
    std::ofstream m_out;
    Saved m_old;
    bool m_compare = false, m_damaged = false, m_rotate = false;
    size_t m_count = 0;
    std::unordered_set<std::string> m_seen;
    Diff m_diff;
};

// The last comparison the dashboard asked for, so its pages come from memory.
struct Compared
{
    std::string key;
    std::vector<Change> rows;  // the user's own first
};
Compared g_compared;  // guarded by lists_mutex

int slot_of(const json& args, const char* name)
{
    const auto it = args.find(name);
    if (it != args.end() && it->is_string())
        for (int i = 0; i < kLists; i++)
            if (*it == kSlots[i]) return i;
    throw std::runtime_error("Pick two versions from the list.");
}

// Names come from game memory and may not be text the dashboard can read.
json readable(const json& j)
{
    return json::parse(j.dump(-1, ' ', false, json::error_handler_t::replace));
}
}

std::mutex& lists_mutex()
{
    static std::mutex m;
    return m;
}

ListInfo list_info(const fs::path& file)
{
    // Checking a big list reads all of it, so the answer is kept until the file changes.
    static std::map<fs::path, std::pair<std::tuple<uintmax_t, fs::file_time_type, unsigned>, ListInfo>> cache;
    static std::mutex mutex;
    std::error_code ec;
    const uintmax_t size = fs::file_size(file, ec);
    if (ec) return {};
    // Two versions can have the same size and time.
    const std::tuple stamp{ size, fs::last_write_time(file, ec), g_saves.load() };
    std::lock_guard lock(mutex);
    if (auto found = cache.find(file); found != cache.end() && found->second.first == stamp) return found->second.second;
    Saved saved;
    ListInfo info;
    info.ok = saved.open(file);
    if (info.ok) info.build = saved.build, info.label = saved.label, info.types = saved.types.size();
    cache[file] = { stamp, info };
    return info;
}

fs::path current_list(const std::string& folder)
{
    const fs::path base = snapshot_base();
    return base.empty() ? base : list_path(base, folder, 0);
}

std::vector<std::string> used_in(const std::string& full, const std::string& name, const std::string& ns, const std::string& path,
                                 const std::string& member)
{
    std::vector<std::string> out;
    uses_on(current_uses(), full, name, ns, path, member, [&](const std::string& label) {
        if (!label.empty() && std::find(out.begin(), out.end(), label) == out.end()) out.push_back(label);
        return false;
    });
    return out;
}

json versions_list(const Engine& e)
{
    json versions = json::array();
    const fs::path base = snapshot_base();
    if (detail::player() || base.empty()) return { { "versions", versions } };
    const std::string now = current_build().key;
    std::lock_guard lock(lists_mutex());
    for (int i = 0; i < kLists; i++) {
        const fs::path file = list_path(base, e.dump_folder(), i);
        std::error_code ec;
        const auto written = fs::last_write_time(file, ec);
        if (ec) continue;
        const ListInfo info = list_info(file);
        const auto when = std::chrono::floor<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(written));
        json v = { { "id", kSlots[i] }, { "label", info.label }, { "build", info.build }, { "when", std::format("{:%FT%TZ}", when) },
                   { "types", info.types }, { "current", info.ok && info.build == now } };
        if (!info.ok) v["damaged"] = true;
        versions.push_back(std::move(v));
    }
    return readable({ { "versions", versions } });
}

json versions_compare(const Engine& e, const json& args)
{
    const int from = slot_of(args, "from"), to = slot_of(args, "to");
    const fs::path base = snapshot_base();
    if (detail::player() || base.empty()) throw std::runtime_error("No versions are saved for this game.");
    Diff diff;
    diff.keep = kCompared;
    diff.uses = current_uses();

    std::lock_guard lock(lists_mutex());
    Saved old, now;
    if (!old.open(list_path(base, e.dump_folder(), from)) || !now.open(list_path(base, e.dump_folder(), to)))
        throw std::runtime_error("One of these versions is damaged or gone. Pick another one.");
    std::vector<Saved::Entry> order;
    order.reserve(now.types.size());
    for (auto& [key, entry] : now.types) order.push_back(entry);
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.at < b.at; });
    for (auto& entry : order) diff.compare(old, now.read(entry));
    diff.removed(old);

    static unsigned count = 0;
    g_compared.key = std::format("{}-{}-{}", kSlots[from], kSlots[to], ++count);
    g_compared.rows = std::move(diff.yours);
    std::move(diff.others.begin(), diff.others.end(), std::back_inserter(g_compared.rows));
    return readable({ { "key", g_compared.key }, { "since", old.label }, { "until", now.label }, { "total", diff.total() },
                      { "counts", { { "added", diff.counts["added"] }, { "removed", diff.counts["removed"] },
                                    { "moved", diff.counts["moved"] }, { "changed", diff.counts["changed"] } } } });
}

json versions_changes(const json& args)
{
    auto text = [&](const char* key) {
        const auto it = args.find(key);
        if (it == args.end()) return std::string();
        if (!it->is_string()) throw std::runtime_error(std::format("{} must be text.", key));
        return it->get<std::string>();
    };
    auto number = [&](const char* key, size_t fallback) {
        const auto it = args.find(key);
        if (it == args.end()) return fallback;
        if (!it->is_number_integer() || it->get<int64_t>() < 0)
            throw std::runtime_error(std::format("{} must be a whole number, 0 or more.", key));
        return static_cast<size_t>(it->get<int64_t>());
    };
    const std::string key = text("key"), what = text("what"), query = util::lower(text("query"));
    if (!what.empty() && what != "added" && what != "removed" && what != "moved" && what != "changed" && what != "yours")
        throw std::runtime_error("what must be added, removed, moved, changed or yours.");
    const size_t offset = number("offset", 0), limit = std::min(number("limit", 100), kSent);

    std::lock_guard lock(lists_mutex());
    if (key.empty() || key != g_compared.key) throw std::runtime_error("Compare the two versions again.");
    json items = json::array();
    size_t total = 0;
    for (auto& c : g_compared.rows) {
        if (what == "yours" ? c.yours.empty() : !what.empty() && c.what != what) continue;
        if (!query.empty() && util::lower(c.type + "." + c.member).find(query) == std::string::npos) continue;
        if (total++ >= offset && items.size() < limit) items.push_back(c.to_json());
    }
    return readable({ { "items", items }, { "total", total } });
}

std::unique_ptr<Writer> make_changes_writer(const fs::path& dump, const std::string& folder, const std::string& engine, fs::path base,
                                            Build build, const json& saved)
{
    return std::make_unique<Changes>(dump, folder, engine, std::move(base), std::move(build), saved);
}
}
