// Script bytecode, read one expression at a time. Jumps become labels, or if and while where the
// jumps leave no doubt. An instruction Seer does not know ends the listing with a note.
#include "engines/unreal_code.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <map>
#include <set>

namespace loathe::engines {

namespace {

using Parts = std::vector<std::pair<std::string, json>>;  // text, and what it links to (or null)

Parts part(std::string s, json to = nullptr) { return { { std::move(s), std::move(to) } }; }
Parts part(const code::Named& n) { return part(n.name, n.to); }

template <class... A> Parts join(const A&... a)
{
    Parts out;
    auto add = [&](const auto& x) {
        if constexpr (std::is_same_v<std::decay_t<decltype(x)>, Parts>) out.insert(out.end(), x.begin(), x.end());
        else out.emplace_back(std::string(x), json());
    };
    (add(a), ...);
    return out;
}

struct Stop { std::string why; };

enum class Flow { None, Jump, JumpIfNot, Push };

struct Statement
{
    size_t at = 0;
    Parts text, condition;
    Flow flow = Flow::None;
    size_t target = 0;
    bool end = false;
};

std::string label(size_t at) { return std::format("L_{:04X}", at); }

std::string in_quotes(const std::string& s)
{
    std::string out = "\"";
    for (char c : s.substr(0, 200)) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '"' || c == '\\') out += std::string("\\") + c;
        else out += c;
    }
    return out + (s.size() > 200 ? "...\"" : "\"");
}

struct Reader
{
    std::span<const uint8_t> s;
    const ScriptFormat& f;
    const ScriptNames& names;
    size_t at = 0;
    int depth = 0;
    bool computed = false;  // the code jumps to offsets worked out while it runs
    std::set<size_t> offsets;  // code offsets named inside expressions

    template <class T> T take()
    {
        if (s.size() - at < sizeof(T)) throw Stop{ "The code ends in the middle of an instruction." };
        T v;
        std::memcpy(&v, s.data() + at, sizeof(T));
        at += sizeof(T);
        return v;
    }
    uint8_t byte() { return take<uint8_t>(); }
    uint8_t peek()
    {
        if (at >= s.size()) throw Stop{ "The code ends in the middle of an instruction." };
        return s[at];
    }
    size_t skip() { return f.ue3 ? take<uint16_t>() : take<uint32_t>(); }
    uint64_t pointer() { return f.pointer == 4 ? take<uint32_t>() : take<uint64_t>(); }

    code::Named known(const std::function<std::optional<code::Named>(uint64_t)>& look, const char* what)
    {
        const size_t where = at;
        const uint64_t p = pointer();
        if (!p) return { "None", nullptr };
        if (auto n = look(p)) return *n;
        throw Stop{ std::format("Seer could not find the {} used at {:04X}.", what, where) };
    }
    code::Named object() { return known(names.object, "object"); }
    code::Named property() { return known(names.property, "variable"); }

    std::string name()
    {
        const int32_t index = take<int32_t>();
        if (!f.ue3) take<int32_t>();  // the display index of the same name
        const int32_t number = take<int32_t>();
        if (auto n = names.name(index, number)) return *n;
        throw Stop{ std::format("Seer could not read a name at {:04X}.", at) };
    }

    std::string text(bool wide)
    {
        std::string out;
        for (;;) {
            const uint32_t c = wide ? take<uint16_t>() : byte();
            if (!c) return out;
            if (out.size() > 4096) continue;
            if (c < 0x80) out += (char)c;
            else if (c < 0x800) out += (char)(0xC0 | c >> 6), out += (char)(0x80 | (c & 63));
            else out += (char)(0xE0 | c >> 12), out += (char)(0x80 | ((c >> 6) & 63)), out += (char)(0x80 | (c & 63));
        }
    }

    std::string numbers(int n)
    {
        std::string out;
        for (int i = 0; i < n; i++)
            out += (i ? ", " : "") + (f.doubles ? std::format("{}", take<double>()) : std::format("{}", take<float>()));
        return out;
    }

    // Expressions up to the end marker, comma separated.
    Parts list(uint8_t end)
    {
        Parts out;
        for (int n = 0; peek() != end; n++) {
            auto e = expr();
            if (n) out.emplace_back(", ", json());
            out.insert(out.end(), e.begin(), e.end());
        }
        at++;
        return out;
    }

    Parts call(Parts name) { return join(name, "(", list(0x16), ")"); }

    Parts expr()
    {
        if (++depth > 64) throw Stop{ "The code is nested too deeply to show." };
        const size_t where = at;
        Parts r = one(byte(), where);
        depth--;
        return r;
    }

    [[noreturn]] void unknown(uint8_t op, size_t where)
    {
        throw Stop{ std::format("Seer does not know the instruction 0x{:02X} at {:04X}, so the listing stops there.", op, where) };
    }

    // Instructions UE3 and UE4/5 share. Anything else is looked up per engine.
    Parts one(uint8_t op, size_t where)
    {
        switch (op) {
        case 0x00: case 0x01: case 0x48: return part(property());
        case 0x02: return join("default.", part(property()));
        case 0x04: return peek() == 0x0B ? (at++, part("return")) : join("return ", expr());
        case 0x0B: return {};
        case 0x13: { auto c = object(); auto e = expr(); return join("class<", part(c), ">(", e, ")"); }
        case 0x14: { auto a = expr(), b = expr(); return join(a, " = ", b); }
        case 0x15: return part("default");
        case 0x17: return part("self");
        case 0x1B: { auto n = name(); return call(part(n)); }
        case 0x1C: { auto fn = object(); return call(part(fn)); }
        case 0x1D: return part(std::to_string(take<int32_t>()));
        case 0x1E: return part(std::format("{}", take<float>()));
        case 0x1F: return part(in_quotes(text(false)));
        case 0x20: return part(object());
        case 0x21: return part("name " + in_quotes(name()));
        case 0x24: case 0x2C: return part(std::to_string(byte()));
        case 0x25: return part("0");
        case 0x26: return part("1");
        case 0x27: return part("true");
        case 0x28: return part("false");
        case 0x2A: return part("None");
        case 0x2E: { auto c = object(); auto e = expr(); return join("Cast<", part(c), ">(", e, ")"); }
        case 0x34: return part(in_quotes(text(true)));
        case 0x38: { const int how = byte(); auto e = expr(); return join(std::format("convert{}(", how), e, ")"); }
        default: return f.ue3 ? ue3(op, where) : ue4(op, where);
        }
    }

    Parts ue4(uint8_t op, size_t where)
    {
        switch (op) {
        case 0x09: { take<uint16_t>(); byte(); return join("assert(", expr(), ")"); }
        case 0x0F: { pointer(); auto a = expr(), b = expr(); return join(a, " = ", b); }
        case 0x12: case 0x19: case 0x1A: {
            auto o = expr();
            skip();
            pointer();
            auto e = expr();
            return join(o, op == 0x1A ? "?." : ".", e);
        }
        case 0x18: { skip(); return expr(); }
        case 0x22: case 0x23: return part((op == 0x22 ? "Rotator(" : "Vector(") + numbers(3) + ")");
        case 0x29: return text_const(where);
        case 0x2B: return part("Transform(" + numbers(10) + ")");
        case 0x2D: return part("None");
        case 0x2F: {
            auto type = object();
            take<int32_t>();
            return join(part(type), "(", list(0x30), ")");
        }
        case 0x31: { auto a = expr(); return join(a, " = [", list(0x32), "]"); }
        case 0x33: return join("&", part(property()));
        case 0x35: return part(std::to_string(take<int64_t>()));
        case 0x36: return part(std::to_string(take<uint64_t>()));
        case 0x37: return part(std::format("{}", take<double>()));
        case 0x39: { auto a = expr(); take<int32_t>(); return join(a, " = set{", list(0x3A), "}"); }
        case 0x3B: { auto a = expr(); take<int32_t>(); return join(a, " = map{", list(0x3C), "}"); }
        case 0x3D: { pointer(); take<int32_t>(); return join("set{", list(0x3E), "}"); }
        case 0x3F: { pointer(); pointer(); take<int32_t>(); return join("map{", list(0x40), "}"); }
        case 0x41: return part(std::format("Vector3f({}, {}, {})", take<float>(), take<float>(), take<float>()));
        case 0x42: { auto p = property(); auto e = expr(); return join(e, ".", part(p)); }
        case 0x43: case 0x44: case 0x5F: case 0x60: { auto a = expr(), b = expr(); return join(a, " = ", b); }
        case 0x45: { auto n = name(); return call(part(n)); }
        case 0x46: case 0x68: { auto fn = object(); return call(part(fn)); }
        case 0x4B: return part("delegate " + name());
        case 0x51: return expr();
        case 0x52: case 0x54: case 0x55: { auto c = object(); auto e = expr(); return join("Cast<", part(c), ">(", e, ")"); }
        case 0x5B: {
            const size_t to = take<uint32_t>();
            offsets.insert(to);
            return part(label(to));
        }
        case 0x5C: { auto d = expr(), v = expr(); return join(d, ".Add(", v, ")"); }
        case 0x5D: return join(expr(), ".Clear()");
        case 0x61: { auto n = name(); auto d = expr(), o = expr(); return join(d, ".Bind(", o, ", " + in_quotes(n) + ")"); }
        case 0x62: { auto d = expr(), v = expr(); return join(d, ".Remove(", v, ")"); }
        case 0x63: { auto fn = object(); auto d = expr(); return join(d, ".Broadcast(", list(0x16), ")"); }
        case 0x64: { auto p = property(); auto v = expr(); return join(part(p), " = ", v); }
        case 0x65: { pointer(); take<int32_t>(); return join("[", list(0x66), "]"); }
        case 0x67: return join("soft(", expr(), ")");
        case 0x69: {
            const int cases = take<uint16_t>();
            skip();
            auto value = expr();
            Parts r = join("switch (", value, ") { ");
            for (int i = 0; i < cases; i++) {
                auto when = expr();
                skip();
                r = join(r, when, ": ", expr(), ", ");
            }
            return join(r, "default: ", expr(), " }");
        }
        case 0x6B: { auto a = expr(), i = expr(); return join(a, "[", i, "]"); }
        case 0x6C: return part(property());
        case 0x6D: return join("field(", expr(), ")");
        default: unknown(op, where);
        }
    }

    Parts text_const(size_t where)
    {
        switch (byte()) {
        case 0: return part("text \"\"");
        case 1: { auto source = expr(); expr(); expr(); return join("text ", source); }
        case 2: case 3: return join("text ", expr());
        case 4: { object(); auto table = expr(), key = expr(); return join("text(", table, ", ", key, ")"); }
        default: unknown(0x29, where);
        }
    }

    Parts ue3(uint8_t op, size_t where)
    {
        if (op >= 0x60) {  // a call of an engine function by its number
            const int number = op < 0x70 ? ((op - 0x60) << 8) + byte() : op;
            return call(part(std::format("native_{}", number)));
        }
        switch (op) {
        case 0x05: { pointer(); byte(); return join("switch (", expr(), ")"); }
        case 0x08: return part("stop");
        case 0x09: { take<uint16_t>(); byte(); return join("assert(", expr(), ")"); }
        case 0x0A: {
            const uint16_t next = take<uint16_t>();
            if (next == 0xFFFF) return part("default:");
            offsets.insert(next);
            return join("case ", expr(), ":");
        }
        case 0x0F: { auto a = expr(), b = expr(); return join(a, " = ", b); }
        case 0x10: case 0x1A: { auto i = expr(), a = expr(); return join(a, "[", i, "]"); }
        case 0x12: case 0x19: {
            auto o = expr();
            skip();
            pointer();
            byte();
            auto e = expr();
            return join(o, ".", e);
        }
        case 0x18: { skip(); return expr(); }
        case 0x22: {
            const int pitch = take<int32_t>(), yaw = take<int32_t>(), roll = take<int32_t>();
            return part(std::format("Rotator({}, {}, {})", pitch, yaw, roll));
        }
        case 0x23: return part("Vector(" + numbers(3) + ")");
        case 0x29: return join("parameter ", part(property()));
        case 0x2D: return expr();
        case 0x35: {
            auto p = property();
            object();
            byte();
            byte();
            auto e = expr();
            return join(e, ".", part(p));
        }
        case 0x36: return join(expr(), ".Length");
        case 0x37: { auto n = name(); return call(join("global.", part(n))); }
        case 0x3A: { pointer(); return part("return"); }
        case 0x42: {
            byte();
            pointer();
            auto n = name();
            return call(part(n));
        }
        case 0x44: { auto a = expr(), b = expr(); return join(a, " = ", b); }
        case 0x45: {
            auto c = expr();
            skip();
            auto a = expr();
            skip();
            auto b = expr();
            return join(c, " ? ", a, " : ", b);
        }
        default: unknown(op, where);
        }
    }

    Statement statement()
    {
        Statement st;
        st.at = at;
        switch (const uint8_t op = peek()) {
        case 0x53: at++; st.end = true; break;
        case 0x06:
            at++;
            st.flow = Flow::Jump, st.target = skip();
            st.text = part("goto " + label(st.target));
            break;
        case 0x07:
            at++;
            st.flow = Flow::JumpIfNot, st.target = skip();
            st.condition = expr();
            st.text = join("if not (", st.condition, ") goto " + label(st.target));
            break;
        default:
            if (!f.ue3 && op == 0x4C) {
                at++;
                st.flow = Flow::Push, st.target = skip();
                st.text = part("push_flow " + label(st.target));
            } else if (!f.ue3 && op == 0x4D) {
                at++;
                st.text = part("pop_flow");
            } else if (!f.ue3 && op == 0x4E) {
                at++;
                computed = true;
                st.text = join("goto [", expr(), "]");
            } else if (!f.ue3 && op == 0x4F) {
                at++;
                st.text = join("if not (", expr(), ") pop_flow");
            } else if (!f.ue3 && (op == 0x50 || op == 0x5A || op == 0x5E)) {
                at++;  // breakpoints and tracepoints do nothing in a shipped game
            } else if (!f.ue3 && op == 0x6A) {
                at++;
                if (byte() == 4) name();
            } else
                st.text = expr();
        }
        return st;
    }
};

struct Writer
{
    code::Listing& out;
    const std::vector<Statement>& all;
    std::multimap<size_t, size_t> from;  // target offset -> the statements that jump there
    std::set<size_t> offsets;
    bool structure = true, every_line = false;

    std::optional<size_t> index_of(size_t offset) const
    {
        auto it = std::lower_bound(all.begin(), all.end(), offset, [](const Statement& s, size_t o) { return s.at < o; });
        if (it == all.end() || it->at != offset) return std::nullopt;
        return (size_t)(it - all.begin());
    }

    // Whether statements [first, last) can only be entered at the top and only jump within.
    bool closed(size_t first, size_t last) const
    {
        const size_t low = all[first].at, high = all[last].at;
        for (size_t i = first; i < last; i++)
            if (all[i].flow != Flow::None && (all[i].target < low || all[i].target >= high)) return false;
        for (size_t i = first; i < last; i++)
            for (auto [it, end] = from.equal_range(all[i].at); it != end; ++it)
                if (it->second < first || it->second >= last) return false;
        for (auto o : offsets)
            if (o >= low && o < high) return false;
        return true;
    }

    // Whether the loop's top is jumped to only from above it and by its own back jump.
    bool only_entry(size_t top, size_t first, size_t back) const
    {
        for (auto [it, end] = from.equal_range(top); it != end; ++it)
            if (it->second != back && it->second >= first) return false;
        return true;
    }

    void line(int indent, const Parts& parts, const std::string& tail = {})
    {
        out.add(std::string(indent * 4, ' '));
        for (const auto& [text, to] : parts) to.is_null() ? out.add(text) : out.link(text, to);
        out.add(tail + "\n");
    }

    void block(size_t i, size_t end, int indent, std::set<size_t> used)
    {
        while (i < end && !out.truncated) {
            const Statement& s = all[i];
            // shortcut: only a plain if and a plain while are rebuilt (indent capped at 16);
            // else branches and loops with their test elsewhere stay as jumps.
            size_t after = 0, back = 0;
            bool loop = false, rebuilt = false;
            if (structure && indent < 16 && s.flow == Flow::JumpIfNot && s.target > s.at) {
                const auto found = index_of(s.target);
                if (found && *found <= end && *found > i + 1) {
                    after = *found, back = after - 1;
                    loop = all[back].flow == Flow::Jump && all[back].target == s.at && back > i + 1 &&
                           only_entry(s.at, i, back) && closed(i + 1, back) && from.count(all[back].at) == 0;
                    rebuilt = loop || (closed(i + 1, after) && after < all.size());
                }
            }
            if (rebuilt) {
                used.insert(i);
                if (loop) used.insert(back);
            }
            // A label where a jump still shown as a jump lands.
            bool labelled = every_line || offsets.contains(s.at);
            for (auto [it, last] = from.equal_range(s.at); it != last; ++it) labelled |= !used.contains(it->second);
            if (labelled) out.add(label(s.at) + ":\n");

            if (rebuilt) {
                line(indent, join(loop ? "while (" : "if (", s.condition, ")"), " {");
                block(i + 1, loop ? back : after, indent + 1, used);
                line(indent, part("}"));
                i = after;
                continue;
            }
            if (!s.text.empty()) line(indent, s.text);
            i++;
        }
    }
};

}

std::string script_listing(code::Listing& out, std::span<const uint8_t> script, const ScriptFormat& format, const ScriptNames& names)
{
    Reader r{ script, format, names };
    std::vector<Statement> all;
    std::string why;
    try {
        for (;;) {
            if (r.at >= script.size()) throw Stop{ "The code has no end marker, so it may be cut short." };
            auto s = r.statement();
            const bool end = s.end;
            all.push_back(std::move(s));
            if (end) break;
            if (all.size() > 20000) throw Stop{ "This function is too long to show in full." };
        }
    } catch (const Stop& stop) {
        why = stop.why;
    }
    Writer w{ out, all };
    for (size_t i = 0; i < all.size(); i++)
        if (all[i].flow != Flow::None) w.from.emplace(all[i].target, i);
    w.offsets = r.offsets;
    w.structure = why.empty() && !r.computed;
    w.every_line = r.computed;  // it jumps to places worked out while it runs, so mark them all
    w.block(0, all.size(), 0, {});
    return why;
}

}
