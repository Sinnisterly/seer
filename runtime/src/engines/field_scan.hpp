#pragma once
// "Find a value" in the game's objects: the compare rules and the saved list of fields, shared by
// IL2CPP and Unreal. managed/LoatheBridge/FieldScan.cs does the same for the C# engines.
#include "engines/common.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace loathe::engines {

// Whole numbers typed for a decimal field match anything that rounds to them (100 finds 99.7).
inline bool equal_number(double have, double want, bool decimal)
{
    if (!decimal) return have == want;
    if (!std::isfinite(have)) return false;
    const double tol = want == std::floor(want) ? 0.5 : std::max(1e-4, std::abs(want) * 1e-5);
    return std::abs(have - want) <= tol;
}

// The engine keeps the objects; this keeps what was read from them. All calls are under the engine's lock.
class FieldScan
{
public:
    static constexpr size_t kMaxObjects = 50'000, kMaxFields = 1'000'000, kPerGroup = 5;

    enum class Kind : uint8_t { Whole, Decimal, Bool };
    struct Member { std::string cls, name, type; Kind kind; };
    // read(object, member): the value right now, or null json when the object is gone. It must never read a dead one.

    void reset() { *this = FieldScan{}; }

    // Starts a first search over `objects` objects. The member table is filled while stepping.
    void begin(const json& a, size_t objects)
    {
        const std::string kind = a.value("kind", "any");
        if (kind != "whole" && kind != "decimal" && kind != "bool" && kind != "any") throw std::runtime_error("kind must be whole, decimal, bool or any");
        const auto want = parse(a.value("value", json()));
        reset();
        m_want_kind = kind;
        m_want = want;
        m_objects = std::min(objects, kMaxObjects);
        m_capped = objects > kMaxObjects;
        m_mode = "first";
    }

    void next(const json& a)
    {
        if (!m_round) throw std::runtime_error("start with a first search");
        const std::string mode = a.value("mode", "exact");
        if (mode != "exact" && mode != "changed" && mode != "unchanged" && mode != "increased" && mode != "decreased")
            throw std::runtime_error("mode must be exact, changed, unchanged, increased or decreased");
        const auto want = parse(a.value("value", json()));
        if (mode == "exact" && !want) throw std::runtime_error("type the value you see in game now");
        m_mode = mode;
        m_want = want;
        m_at = m_kept = 0;
    }

    // -1 when this kind of field was not asked for.
    int add_member(std::string cls, std::string name, const std::string& type)
    {
        Kind k;
        if (type == "bool") k = Kind::Bool;
        else if (type == "float" || type == "double") k = Kind::Decimal;
        else if (type.starts_with("int") || type.starts_with("uint")) k = Kind::Whole;
        else return -1;
        const char* asked = k == Kind::Bool ? "bool" : k == Kind::Decimal ? "decimal" : "whole";
        if (m_want_kind != "any" && m_want_kind != asked) return -1;
        m_members.push_back({ std::move(cls), std::move(name), type, k });
        return static_cast<int>(m_members.size()) - 1;
    }

    const Member& member(int i) const { return m_members[i]; }

    // Works for about 4 ms and returns true when the search is done.
    // visit(object) -> [(object, member)] for a first search; object -1 is a static field.
    template <class Visit, class Read> bool step(Visit&& visit, Read&& read)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
        const auto late = [&] { return std::chrono::steady_clock::now() >= until; };
        if (m_mode == "first") {
            while (m_at < m_objects && m_entries.size() < kMaxFields) {
                for (const auto& [object, member] : visit(m_at)) {
                    if (member < 0 || m_entries.size() >= kMaxFields) continue;
                    const json v = read(object, member);
                    if (v.is_null()) continue;
                    ++m_fields;
                    const Value now = value_of(v);
                    if (m_want ? matches(member, now, *m_want) : m_members[member].kind != Kind::Decimal || std::isfinite(now.number))
                        m_entries.push_back({ object, member, now });
                }
                ++m_at;
                if (late()) return false;
            }
            const size_t n = m_entries.size();
            done(std::format("Found {} value{}.", n, n == 1 ? "" : "s") +
                 (n >= kMaxFields ? " Stopped there: search again with a number to narrow it down."
                  : m_capped      ? std::format(" Only the first {} objects were looked at.", kMaxObjects) : ""));
            return true;
        }
        while (m_at < m_entries.size()) {
            const Entry e = m_entries[m_at++];
            const json v = read(e.object, e.member);
            if (!v.is_null()) {
                const Value now = value_of(v);
                if (keep(e, now)) m_entries[m_kept++] = { e.object, e.member, now };
            }
            if (!(m_at & 63) && late()) return false;
        }
        m_entries.resize(m_kept);
        const size_t n = m_kept;
        done(!n ? "Nothing left. It may be kept as another kind of number. Start a new search."
                : n <= 10 ? std::format("{} left. Try changing each one to see which is the real one.", n)
                          : std::format("{} left. Change the value in game and search again.", n));
        return true;
    }

    json status() const
    {
        const size_t total = m_mode == "first" ? m_objects : m_entries.size();
        return { { "progress", m_mode.empty() ? 100 : total ? static_cast<int>(m_at * 100 / total) : 0 }, { "objects", m_objects },
                 { "fields", m_fields }, { "count", m_mode == "next" ? m_kept : m_entries.size() }, { "first_done", m_round > 0 },
                 { "message", m_message } };
    }

    // Rows with the same class and field sit together, the rarest first, at most kPerGroup of each.
    // describe(object, member) -> {object, id, ref, picked?}.
    template <class Read, class Describe> json results(const json& a, Read&& read, Describe&& describe)
    {
        const size_t off = a.value("offset", 0), lim = std::min<size_t>(a.value("limit", 100), 500);
        if (m_stale) {
            m_same.assign(m_members.size(), 0);
            for (const auto& e : m_entries) ++m_same[e.member];
            std::vector<size_t> order(m_entries.size());
            for (size_t i = 0; i < order.size(); i++) order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) {
                const int mx = m_entries[x].member, my = m_entries[y].member;
                return m_same[mx] != m_same[my] ? m_same[mx] < m_same[my] : mx < my;
            });
            m_view.clear();
            size_t run = 0;
            for (size_t i = 0; i < order.size(); i++) {
                run = i && m_entries[order[i]].member == m_entries[order[i - 1]].member ? run + 1 : 0;
                if (run < kPerGroup) m_view.push_back(order[i]);
            }
            m_stale = false;
        }
        json rows = json::array();
        for (size_t i = off; i < m_view.size() && rows.size() < lim; i++) {
            const Entry& e = m_entries[m_view[i]];
            const json v = read(e.object, e.member);
            if (v.is_null()) continue;  // gone since the search
            const Member& m = m_members[e.member];
            json row = describe(e.object, e.member);
            row["row"] = m_view[i];
            row["class"] = m.cls;
            row["field"] = m.name;
            row["type"] = m.type;
            row["value"] = v;
            row["previous"] = m.kind == Kind::Bool ? json(e.last.whole != 0) : m.kind == Kind::Whole ? json(e.last.whole) : json(e.last.number);
            row["same"] = m_same[e.member];
            rows.push_back(std::move(row));
        }
        return { { "total", m_view.size() }, { "offset", off }, { "count", m_entries.size() }, { "rows", std::move(rows) } };
    }

    // The object and member of a result row, checked to still be there.
    template <class Read> std::pair<int, int> at(const json& a, Read&& read) const
    {
        const size_t row = a.value("row", SIZE_MAX);
        if (row >= m_entries.size()) throw std::runtime_error("search again: that row is out of date");
        const Entry& e = m_entries[row];
        if (read(e.object, e.member).is_null()) throw std::runtime_error("that object is gone, search again");
        return { e.object, e.member };
    }

private:
    struct Value { double number = 0; int64_t whole = 0; };
    struct Want : Value { bool boolean = false; };
    struct Entry { int32_t object, member; Value last; };

    static Value value_of(const json& v)
    {
        if (v.is_boolean()) return { v.get<bool>() ? 1.0 : 0.0, v.get<bool>() };
        if (v.is_number_integer()) return { v.get<double>(), v.get<int64_t>() };
        const double d = v.get<double>();
        return { d, std::abs(d) < 9.2e18 ? static_cast<int64_t>(d) : 0 };
    }

    // A number, true or false, or a whole number as text so that large ones stay exact.
    static std::optional<Want> parse(const json& v)
    {
        if (v.is_null()) return std::nullopt;
        if (v.is_boolean() || v.is_number()) return Want{ value_of(v), v.is_boolean() };
        const std::string s = v.is_string() ? v.get<std::string>() : "";
        try {
            size_t used = 0;
            Want w;
            w.number = std::stod(s, &used);
            if (used != s.size() || !std::isfinite(w.number)) throw std::invalid_argument("");
            w.whole = s.find_first_of(".eE") == std::string::npos ? std::stoll(s) : value_of(w.number).whole;
            return w;
        } catch (const std::logic_error&) {
            throw std::runtime_error("type a number, true or false");
        }
    }

    bool matches(int member, const Value& now, const Want& want) const
    {
        const Kind k = m_members[member].kind;
        if (k == Kind::Bool) return (want.boolean || m_want_kind == "bool") && now.whole == want.whole;
        if (want.boolean) return false;
        if (k == Kind::Decimal) return equal_number(now.number, want.number, true);
        return want.number == std::floor(want.number) && now.whole == want.whole;
    }

    bool keep(const Entry& e, const Value& now) const
    {
        if (m_mode == "exact") return matches(e.member, now, *m_want);
        const bool decimal = m_members[e.member].kind == Kind::Decimal;
        const bool same = decimal ? now.number == e.last.number : now.whole == e.last.whole;
        if (m_mode == "changed") return !same;
        if (m_mode == "unchanged") return same;
        const bool up = decimal ? now.number > e.last.number : now.whole > e.last.whole;
        const bool down = decimal ? now.number < e.last.number : now.whole < e.last.whole;
        return m_mode == "increased" ? up : down;
    }

    void done(std::string message)
    {
        m_message = std::move(message);
        m_round++;
        m_mode.clear();
        m_stale = true;
    }

    std::vector<Member> m_members;
    std::vector<Entry> m_entries;
    std::vector<size_t> m_view, m_same;
    std::optional<Want> m_want;
    std::string m_want_kind, m_mode, m_message;
    size_t m_objects = 0, m_at = 0, m_kept = 0, m_fields = 0;
    int m_round = 0;
    bool m_capped = false, m_stale = true;
};

}
