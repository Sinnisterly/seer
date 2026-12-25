// What changed since the last game version. Each dump saves a short text form of the type list
// beside the game's record, keeping the current build's and the one before it:
//   SEERTYPES 1
//   {"build": "...", "label": "..."}
//   @<key> <full> <name> <namespace> <path> <kind> <base>     one per type, tab separated
//   <f|p|m|e|v> <name> <signature> [offset]                   its members
//   END <number of types>
// Types are compared one at a time against the saved file, so only an index of it is in memory.
// shortcut: plain text, about 100 bytes a member. Compress it if the project gains a compressor.
#include "self/writers.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <stdexcept>
#include <unordered_map>

namespace loathe::self {

namespace fs = std::filesystem;

namespace {
constexpr std::string_view kMagic = "SEERTYPES 1";
constexpr size_t kKept = 5000;  // changes listed besides the user's own, which are all kept
constexpr size_t kSent = 200;   // changes the dashboard gets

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
            const auto c = cells(line);
            if (c.size() == 7 && c[0].starts_with("@")) current = &(types[c[0]] = { start, 0, false });
            else if (!current || c.size() != 4 || c[0].size() != 1 || std::string_view("fpmev").find(c[0][0]) == std::string_view::npos) return false;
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

class Changes : public Writer
{
public:
    Changes(const fs::path& dump, const std::string& folder, const std::string& engine, fs::path base, Build build, const json& saved)
        : m_report(dump, folder + "/changes.txt"), m_folder(folder), m_engine(engine), m_build(std::move(build))
    {
        base += L"." + util::widen(folder);
        m_cur = base, m_cur += L".types";
        m_prev = base, m_prev += L".old";
        m_part = base, m_part += L".part";

        std::error_code ec;
        fs::create_directories(m_cur.parent_path(), ec);
        // The saved list from this same build stays put, so a second dump still compares with the version before it.
        fs::path against = m_prev;
        if (fs::exists(m_cur, ec)) {
            if (!m_old.open(m_cur)) m_damaged = true;
            else if (m_old.build != m_build.key) m_rotate = true, against = m_cur;
        }
        if (!m_damaged && !m_rotate) {
            m_old = Saved{};
            if (fs::exists(against, ec) && !m_old.open(against)) m_damaged = true;
        }
        m_compare = !m_damaged && fs::exists(against, ec);
        if (!m_compare) m_old = Saved{};

        std::map<std::string, std::string> renamed;
        for (auto& f : saved.value("features", json::array()))
            if (f.is_object() && f.contains("target") && f["target"].is_object() && f["target"].value("type", "") == "target")
                renamed[f["target"].value("name", "")] = f.value("name", "");
        find_uses(saved.value("features", json::array()), "", renamed, m_uses);
        find_uses(saved.value("bindings", json::object()), "", renamed, m_uses);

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
        const std::string now = record(t), head = now.substr(0, now.find('\n'));
        const std::string key = head.substr(0, head.find('\t'));
        auto [it, fresh] = m_old.types.try_emplace(key);
        if (!fresh && it->second.seen) return;  // the same type twice
        it->second.seen = true;
        m_out << now;
        m_count++;
        if (!m_compare) return;
        if (fresh) note({ "added", t.full() }, cells(head));
        else if (const std::string was = m_old.read(it->second); was != now) diff(was, now);
    }

    void finish(Written& out) override
    {
        json result = { { "folder", m_folder }, { "engine", m_engine } };
        std::string report, sentence;
        std::error_code ec;
        if (!m_count) {
            result["state"] = "unavailable";
            sentence = "The game reported no types, so nothing was compared.";
        } else {
            save();
            if (m_compare) {
                for (auto& [key, entry] : m_old.types)
                    if (!entry.seen) {
                        const std::string was = m_old.read(entry);
                        const auto head = cells(std::string_view(was).substr(0, was.find('\n')));
                        note({ "removed", head.size() > 1 ? head[1] : key }, head);
                    }
            }
            if (m_damaged) {
                result["state"] = "damaged";
                sentence = "The saved type list from the last version was damaged, so there is nothing to compare this time.";
            } else if (!m_compare) {
                result["state"] = "first";
                sentence = "This is the first version of this game Seer has a type list for, so there is nothing to compare yet.";
            } else {
                result["since"] = m_old.label;
                const size_t total = m_counts["added"] + m_counts["removed"] + m_counts["moved"] + m_counts["changed"];
                result["state"] = total ? "changed" : "same";
                if (!total) sentence = "Nothing changed since version " + m_old.label + ".";
                else {
                    result["counts"] = { { "added", m_counts["added"] }, { "removed", m_counts["removed"] },
                                         { "moved", m_counts["moved"] }, { "changed", m_counts["changed"] } };
                    report = std::format("What changed since version {}\r\n{} added, {} removed, {} moved, {} changed.\r\n", m_old.label,
                                         m_counts["added"], m_counts["removed"], m_counts["moved"], m_counts["changed"]);
                    json items = json::array();
                    auto list = [&](const char* title, const std::vector<Change>& changes) {
                        if (changes.empty()) return;
                        report += std::string("\r\n") + title + "\r\n";
                        for (auto& c : changes) {
                            report += "  " + (c.yours.empty() ? "" : c.yours + ": ") + c.line() + "\r\n";
                            if (items.size() < kSent) items.push_back(c.to_json());
                        }
                    };
                    list("Your features and bindings", m_yours);
                    list(m_yours.empty() ? "Changes" : "Everything else", m_others);
                    if (total > m_yours.size() + m_others.size())
                        report += std::format("\r\n{} more changes are not listed.\r\n", total - m_yours.size() - m_others.size());
                    result["items"] = std::move(items);
                    result["total"] = total;
                }
            }
        }
        if (!sentence.empty()) {
            result["note"] = sentence;
            report = sentence + "\r\n";
        }
        m_report.write(report);
        m_report.finish(out);
        // Names come from game memory and may not be text the dashboard can read.
        out.changes.push_back(json::parse(result.dump(-1, ' ', false, json::error_handler_t::replace)));
    }

private:
    void save()
    {
        m_out << "END " << m_count << '\n';
        m_out.close();
        std::error_code ec;
        if (m_out && m_rotate) {
            m_old.in.close();
            fs::rename(m_cur, m_prev, ec);
            if (!ec) m_old.in.open(m_prev, std::ios::binary);
        }
        if (m_out && !ec) fs::rename(m_part, m_cur, ec);
        if (!m_out || ec) throw std::runtime_error("Could not save the type list to compare with next time. The disk may be full.");
    }

    void note(Change c, const std::vector<std::string>& head)
    {
        // head: key, full, name, namespace, path, kind, base
        if (head.size() == 7 && c.what != "added") {
            const std::string& path = head[4];
            std::vector<std::pair<std::string, bool>> names = { { head[1], false }, { head[2], true } };
            if (const size_t dot = path.rfind('.'); dot != std::string::npos) names.push_back({ path.substr(dot + 1), false });
            for (auto& [name, check_ns] : names) {
                for (auto [it, end] = m_uses.equal_range(name); it != end && c.yours.empty(); ++it) {
                    const Use& use = it->second;
                    if ((!check_ns || use.ns.empty() || use.ns == head[3]) && (c.member.empty() || use.member == c.member)) c.yours = use.label;
                }
            }
        }
        m_counts[c.what]++;
        if (!c.yours.empty()) m_yours.push_back(std::move(c));
        else if (m_others.size() < kKept) m_others.push_back(std::move(c));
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

    Stream m_report;
    std::string m_folder, m_engine;
    Build m_build;
    fs::path m_cur, m_prev, m_part;
    std::ofstream m_out;
    Saved m_old;
    bool m_compare = false, m_damaged = false, m_rotate = false;
    size_t m_count = 0;
    std::map<std::string, size_t> m_counts{ { "added", 0 }, { "removed", 0 }, { "moved", 0 }, { "changed", 0 } };
    std::multimap<std::string, Use> m_uses;
    std::vector<Change> m_yours, m_others;
};
}

std::unique_ptr<Writer> make_changes_writer(const fs::path& dump, const std::string& folder, const std::string& engine, fs::path base,
                                            Build build, const json& saved)
{
    return std::make_unique<Changes>(dump, folder, engine, std::move(base), std::move(build), saved);
}
}
