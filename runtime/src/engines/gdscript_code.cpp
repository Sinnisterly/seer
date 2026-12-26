#include "engines/gdscript_code.hpp"

#include <cctype>
#include <cstring>
#include <format>
#include <fstream>
#include <stdexcept>
#include <tuple>

namespace loathe::engines {

namespace {

enum : int {
    Annotation = 1, Identifier, Literal, Less, Not = 12, Bang = 15, Tilde = 18, Plus = 22, Minus, Star, Power, Slash, Percent,
    Assign, LastAssign = 39, Const = 57, Func = 60, In = 61, Preload = 64, Self, Signal, Super = 68, Var = 70, Yield = 72,
    BracketOpen = 73, BracketClose, BraceOpen, BraceClose, ParenOpen, ParenClose, Comma, Semicolon, Period, PeriodPeriod,
    Ellipsis, Colon, Dollar, Arrow, Underscore, Assert = 52, EndOfFile = 99
};

const char* const kNames[] = {
    "", "", "", "", "<", "<=", ">", ">=", "==", "!=", "and", "or", "not", "&&", "||", "!", "&", "|", "~", "^", "<<", ">>",
    "+", "-", "*", "**", "/", "%", "=", "+=", "-=", "*=", "**=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^=",
    "if", "elif", "else", "for", "while", "break", "continue", "pass", "return", "match", "when",
    "as", "assert", "await", "breakpoint", "class", "class_name", "const", "enum", "extends", "func", "in", "is",
    "namespace", "preload", "self", "signal", "static", "super", "trait", "var", "void", "yield",
    "[", "]", "{", "}", "(", ")", ",", ";", ".", "..", "...", ":", "$", "->", "_",
    "", "", "", "PI", "TAU", "INF", "NAN", "", "`", "?", "", ""
};

std::string in_quotes(const std::string& s)
{
    std::string out = "\"";
    for (char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c == '\r') out += "\\r";
        else if (c == '"' || c == '\\') out += std::string("\\") + c;
        else out += c;
    }
    return out + "\"";
}

void utf8(std::string& out, uint32_t c)
{
    if (c < 0x80) out += (char)c;
    else if (c < 0x800) out += (char)(0xC0 | c >> 6), out += (char)(0x80 | (c & 63));
    else if (c < 0x10000) out += (char)(0xE0 | c >> 12), out += (char)(0x80 | ((c >> 6) & 63)), out += (char)(0x80 | (c & 63));
    else if (c < 0x110000)
        out += (char)(0xF0 | c >> 18), out += (char)(0x80 | ((c >> 12) & 63)), out += (char)(0x80 | ((c >> 6) & 63)),
        out += (char)(0x80 | (c & 63));
}

struct Data
{
    std::span<const uint8_t> s;
    size_t at = 0;
    bool bad = false;

    const uint8_t* bytes(size_t n)
    {
        if (bad || s.size() - at < n) {
            bad = true;
            return nullptr;
        }
        at += n;
        return s.data() + at - n;
    }
    template <class T> T take()
    {
        T v{};
        if (const auto* p = bytes(sizeof v)) std::memcpy(&v, p, sizeof v);
        return v;
    }
    // Godot's padded string: length, UTF-8 bytes, up to the next 4.
    std::string text()
    {
        const uint32_t n = take<uint32_t>();
        const auto* p = bytes(n);
        std::string out = p ? std::string(reinterpret_cast<const char*>(p), n) : std::string();
        bytes((4 - n % 4) % 4);
        return out;
    }
};

// A literal as Godot's encode_variant wrote it.
bool literal(Data& d, std::string& out)
{
    const uint32_t header = d.take<uint32_t>();
    const bool wide = header & (1 << 16);
    switch (header & 0xFF) {
    case 0: out = "null"; break;
    case 1: out = d.take<uint32_t>() ? "true" : "false"; break;
    case 2: out = wide ? std::to_string(d.take<int64_t>()) : std::to_string(d.take<int32_t>()); break;
    case 3:
        out = wide ? std::format("{}", d.take<double>()) : std::format("{}", d.take<float>());
        if (out.find_first_of(".ein") == std::string::npos) out += ".0";
        break;
    case 4: out = in_quotes(d.text()); break;
    case 21: out = "&" + in_quotes(d.text()); break;
    case 22: {
        const uint32_t names = d.take<uint32_t>(), subnames = d.take<uint32_t>(), flags = d.take<uint32_t>();
        const uint32_t count = names & 0x7FFFFFFF, total = count + subnames;
        if (!(names & 0x80000000) || total > 256) return false;
        std::string path = flags & 1 ? "/" : "";
        for (uint32_t i = 0; i < total && !d.bad; i++) path += (i >= count ? ":" : i ? "/" : "") + d.text();
        out = "^" + in_quotes(path);
        break;
    }
    default: return false;
    }
    return !d.bad;
}

}

bool gd_read_tokens(uint32_t version, std::span<const uint8_t> contents, std::vector<GdToken>& out, std::string& why)
{
    out.clear();
    if (version != 100 && version != 101) {
        why = std::format("This game's Godot writes scripts in a format Seer does not know (version {}).", version);
        return false;
    }
    why = "This script's compiled form is damaged.";
    Data d{ contents };
    const uint32_t identifiers = d.take<uint32_t>(), constants = d.take<uint32_t>(), lines = d.take<uint32_t>();
    if (version == 100) d.take<uint32_t>();  // unused room in 4.3 and 4.4
    const uint32_t tokens = d.take<uint32_t>();
    // Each takes at least 4 bytes, so a count the file cannot hold is refused before reserving.
    const size_t room = contents.size() / 4;
    if (d.bad || identifiers > room || constants > room || lines > room || tokens > room) return false;

    std::vector<std::string> names(identifiers), values(constants);
    for (auto& name : names) {
        const uint32_t n = d.take<uint32_t>();
        if (n > room) return false;
        for (uint32_t i = 0; i < n && !d.bad; i++) utf8(name, d.take<uint32_t>() ^ 0xB6B6B6B6);
    }
    for (auto& value : values)
        if (d.bad || !literal(d, value)) return false;
    std::map<uint32_t, uint32_t> line_of, column_of;
    for (auto* map : { &line_of, &column_of })
        for (uint32_t i = 0; i < lines && !d.bad; i++) {
            const uint32_t token = d.take<uint32_t>();
            (*map)[token] = d.take<uint32_t>();
        }
    out.reserve(tokens);
    for (uint32_t i = 0; i < tokens; i++) {
        if (d.at >= contents.size()) return false;
        const bool long_form = contents[d.at] & 0x80;
        const uint32_t word = long_form ? d.take<uint32_t>() : d.take<uint8_t>();
        d.take<uint32_t>();  // the line, which the map above gives for the first token of each
        if (d.bad) return false;
        GdToken t;
        t.type = (int)(word & 0x7F);
        if (version == 100 && t.type >= Ellipsis) t.type++;  // 4.5 added "..."
        const uint32_t index = word >> 8;
        if (t.type == Identifier || t.type == Annotation) {
            if (index >= names.size()) return false;
            t.text = names[index];
        } else if (t.type == Literal) {
            if (index >= values.size()) return false;
            t.text = values[index];
        } else if (t.type >= (int)std::size(kNames)) return false;
        else t.text = kNames[t.type];
        if (auto it = line_of.find(i); it != line_of.end()) t.line = it->second, t.column = column_of[i];
        out.push_back(std::move(t));
    }
    why.clear();
    return true;
}

std::vector<GdToken> gd_lex(std::string_view s)
{
    std::vector<GdToken> out;
    uint32_t line = 1, column = 1;
    bool fresh = true;  // nothing on this line yet
    int depth = 0;
    auto push = [&](int type, std::string_view text, uint32_t at) {
        GdToken t{ type, 0, 0, std::string(text), (size_t)(text.data() - s.data()) };
        if (fresh && depth <= 0) t.line = line, t.column = at;
        fresh = false;
        out.push_back(std::move(t));
    };
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == '\n') { line++, column = 1, fresh = true, i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { column += c == '\t' ? 4 : 1, i++; continue; }
        if (c == '\\' && i + 1 < s.size() && (s[i + 1] == '\n' || s[i + 1] == '\r')) {
            i = s.find('\n', i);
            if (i == std::string_view::npos) break;
            line++, i++;
            continue;
        }
        if (c == '#') {
            while (i < s.size() && s[i] != '\n') i++;
            continue;
        }
        const size_t start = i;
        const uint32_t at = column;
        if (c == '"' || c == '\'') {
            const std::string quote(s.substr(i, 3) == std::string(3, c) ? 3 : 1, c);
            for (i += quote.size(); i < s.size() && s.substr(i, quote.size()) != quote; i++) {
                if (s[i] == '\\') i++;
                else if (s[i] == '\n') line++;
            }
            i = (std::min)(s.size(), i + quote.size());
            push(Literal, s.substr(start, i - start), at);
        } else if (std::isalnum((unsigned char)c) || c == '_' || (unsigned char)c >= 0x80) {
            while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_' || (unsigned char)s[i] >= 0x80)) i++;
            const auto word = s.substr(start, i - start);
            int type = std::isdigit((unsigned char)c) ? Literal : Identifier;
            for (int k = 0; k < (int)std::size(kNames); k++)
                if (word == kNames[k]) type = k;
            push(type, word, at);
        } else {
            // Longest match first: kNames is searched for 3, 2, then 1 characters.
            int type = 0;
            size_t n = 3;
            for (; n && !type; n--)
                for (int k = 0; k < (int)std::size(kNames) && !type; k++)
                    if (kNames[k][0] && s.substr(i, n) == kNames[k]) type = k;
            const size_t length = type ? std::strlen(kNames[type]) : 1;
            if (type == ParenOpen || type == BracketOpen || type == BraceOpen) depth++;
            push(type, s.substr(i, length), at);
            if (type == ParenClose || type == BracketClose || type == BraceClose) depth--;
            i += length;
        }
        column = at + (uint32_t)(i - start);
    }
    return out;
}

void gd_rebuild(code::Listing& out, const std::vector<GdToken>& tokens, const std::map<std::string, json>& links)
{
    std::vector<uint32_t> columns{ 1 };  // where each indentation level starts
    uint32_t line = 1;
    int depth = 0;       // open brackets
    bool path = false;   // inside $A/B
    int previous = 0, before = 0;
    auto value = [](int t) {
        return t == Identifier || t == Literal || t == ParenClose || t == BracketClose || t == BraceClose || t == Self ||
               t == Super || t == Underscore || (t >= 91 && t <= 94);
    };
    for (size_t i = 0; i < tokens.size() && !out.truncated; i++) {
        const GdToken& t = tokens[i];
        if (t.type == EndOfFile) break;
        bool start = i == 0;
        if (t.line && i) {
            for (uint32_t n = 0; n < (std::min)(t.line > line ? t.line - line : 1u, 50u); n++) out.add("\n");
            line = t.line;
            start = true;
            if (depth <= 0) {
                if (t.column > columns.back()) columns.push_back(t.column);
                else
                    while (columns.size() > 1 && t.column < columns.back()) columns.pop_back();
            }
            out.add(std::string((std::min)(columns.size() - 1 + (depth > 0 ? 1 : 0), (size_t)32), '\t'));
        }
        const bool declaration = t.type == Colon && i + 1 < tokens.size() && tokens[i + 1].type == Assign && !tokens[i + 1].line;
        bool space = !start;
        if (space) {
            const bool unary = (previous == Minus || previous == Plus) && !value(before);
            if (t.type == ParenClose || t.type == BracketClose || t.type == BraceClose || t.type == Comma ||
                t.type == Semicolon || t.type == Period || t.type == PeriodPeriod)
                space = false;
            else if (t.type == Colon)
                space = declaration;  // " :=" but "x: int"
            else if (t.type == Assign && previous == Colon)
                space = false;
            else if (previous == ParenOpen || previous == BracketOpen || previous == BraceOpen || previous == Period ||
                     previous == PeriodPeriod || previous == Dollar || previous == Tilde || previous == Bang || unary)
                space = false;
            else if (t.type == ParenOpen || t.type == BracketOpen)
                space = !(value(previous) || previous == Preload || previous == Assert || previous == Yield || previous == Func ||
                          previous == Annotation);
        }
        if (path && (t.type == Slash || previous == Slash) && !start) space = false;
        else if (t.type != Identifier && t.type != Literal) path = t.type == Dollar;
        if (space) out.add(" ");
        const auto link = t.type == Identifier ? links.find(t.text) : links.end();
        link == links.end() ? out.add(t.text) : out.link(t.text, link->second);
        if (t.type == ParenOpen || t.type == BracketOpen || t.type == BraceOpen) depth++;
        if (t.type == ParenClose || t.type == BracketClose || t.type == BraceClose) depth--;
        before = start ? 0 : previous;
        previous = t.type;
    }
    out.add("\n");
}

namespace {

// Calls visit(index, function) for every token, with the name of the func it is in.
template <class F> void in_functions(const std::vector<GdToken>& tokens, F&& visit)
{
    std::string function;
    uint32_t function_column = 0, column = 1;
    for (size_t i = 0; i < tokens.size(); i++) {
        const GdToken& t = tokens[i];
        if (t.line) {
            column = t.column;
            if (!function.empty() && column <= function_column) function.clear();
        }
        if (t.type == Func && i + 1 < tokens.size() && tokens[i + 1].type == Identifier)
            function = tokens[i + 1].text, function_column = column;
        visit(i, function);
    }
}

const char* how_used(const std::vector<GdToken>& t, size_t i)
{
    const int before = i ? t[i - 1].type : 0, after = i + 1 < t.size() ? t[i + 1].type : 0;
    if (before == Func || before == Var || before == Const || before == Signal) return nullptr;  // where it is declared
    if (after == ParenOpen) return "calls";
    return after >= Assign && after <= LastAssign ? "writes" : "reads";
}

void note_use(std::vector<GdUse>& out, const std::string& function, const char* how, const std::string& name)
{
    for (const auto& u : out)
        if (u.function == function && u.how == how && u.name == name) return;
    if (out.size() < 300) out.push_back({ function, how, name });
}

}

std::vector<GdUse> gd_used_by(const std::vector<GdToken>& tokens, const std::string& name)
{
    std::vector<GdUse> out;
    in_functions(tokens, [&](size_t i, const std::string& function) {
        if (tokens[i].type != Identifier || tokens[i].text != name || function.empty()) return;
        if (const char* how = how_used(tokens, i)) note_use(out, function, how, name);
    });
    return out;
}

std::vector<GdUse> gd_uses(const std::vector<GdToken>& tokens, const std::string& function, const std::set<std::string>& known)
{
    std::vector<GdUse> out;
    in_functions(tokens, [&](size_t i, const std::string& in) {
        if (in != function || tokens[i].type != Identifier || !known.contains(tokens[i].text)) return;
        if (const char* how = how_used(tokens, i)) note_use(out, function, how, tokens[i].text);
    });
    return out;
}

Pck read_pck(const std::filesystem::path& file)
{
    Pck out;
    std::ifstream f(file, std::ios::binary);
    if (!f) return out;
    f.seekg(0, std::ios::end);
    const uint64_t length = (uint64_t)f.tellg();
    auto read = [&](auto& v) { f.read(reinterpret_cast<char*>(&v), sizeof v); return (bool)f; };
    auto u32 = [&] { uint32_t v = 0; read(v); return v; };
    auto u64 = [&] { uint64_t v = 0; read(v); return v; };
    constexpr uint32_t kMagic = 0x43504447;  // "GDPC"

    uint64_t start = 0;
    f.seekg(0);
    if (u32() != kMagic) {  // added to the end of the program: ... size, "GDPC"
        if (length < 24) return out;
        f.seekg(length - 4);
        if (u32() != kMagic) return out;
        f.seekg(length - 12);
        const uint64_t size = u64();
        if (size > length - 12) return out;
        start = length - 12 - size;
        f.seekg(start);
        if (u32() != kMagic) return out;
    }
    const uint32_t version = u32();
    u32(), u32(), u32();  // the engine's version
    if (version < 1 || version > 4) return out;
    uint32_t flags = 0;
    uint64_t base = 0;
    if (version >= 2) flags = u32(), base = u64();
    if (version >= 3 || (flags & 2)) base += start;
    if (version >= 3) f.seekg(start + u64());
    else f.seekg(16 * 4, std::ios::cur);
    if (flags & 1) {
        out.ok = out.locked = true;
        return out;
    }
    const uint32_t count = u32();
    if (!f || count > 500000) return out;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t n = u32();
        if (!f || n > 4096) return out;
        std::string name(n, '\0');
        f.read(name.data(), n);
        name = name.substr(0, name.find('\0'));
        if (name.starts_with("res://")) name.erase(0, 6);
        PckEntry e;
        e.offset = base + u64();
        e.size = u64();
        f.seekg(16, std::ios::cur);
        if (version >= 2) e.encrypted = u32() & 1;
        if (!f) return out;
        out.files[name] = e;
    }
    out.ok = true;
    return out;
}

namespace {

// The tokens of one function or variable: from the start of its line to the next line that is
// not indented under it. {0, 0} when the script has none.
std::pair<size_t, size_t> member_range(const std::vector<GdToken>& t, const std::string& name)
{
    size_t line = 0;
    for (size_t i = 0; i + 1 < t.size(); i++) {
        if (t[i].line) line = i;
        if ((t[i].type != Func && t[i].type != Var && t[i].type != Const && t[i].type != Signal) || t[i + 1].text != name) continue;
        const uint32_t column = t[line].line ? t[line].column : 1;
        size_t end = i + 2;
        while (end < t.size() && !(t[end].line && t[end].column <= column) && t[end].type != EndOfFile) end++;
        return { line, end };
    }
    return { 0, 0 };
}

size_t line_start(const std::string& source, size_t offset)
{
    const size_t at = source.rfind('\n', offset);
    return at == std::string::npos ? 0 : at + 1;
}

const GdFile* file_of(const std::vector<GdFile>& files, const std::string& id)
{
    if (id.rfind("gs:", 0) != 0) return nullptr;
    for (const auto& f : files)
        if (f.path == id.substr(3)) return &f;
    return nullptr;
}

}

GdScripts::Read GdScripts::read(const GdFile& file)
{
    if (auto it = m_read.find(file.path); it != m_read.end()) return it->second;
    if (!m_pck) m_pck = read_pck(m_file);
    std::string key = file.path.starts_with("res://") ? file.path.substr(6) : file.path;
    const std::string compiled = key.ends_with(".gd") ? key + "c" : key;
    Read r;
    const PckEntry* entry = nullptr;
    for (const auto& name : { compiled, key })
        if (auto it = m_pck->files.find(name); it != m_pck->files.end()) {
            r.encrypted |= it->second.encrypted;
            if (!entry) entry = &it->second;
        }
    r.encrypted |= m_pck->locked;
    if (r.encrypted) {
        r.why = "This game's scripts are encrypted, and Seer does not decrypt them. Only the names are shown.";
    } else if (!file.source.empty()) {
        r.tokens = gd_lex(file.source);
    } else {
        std::string bytes;
        if (entry && entry->size >= 12 && entry->size < (8u << 20)) {
            std::ifstream f(m_file, std::ios::binary);
            f.seekg(entry->offset);
            bytes.resize((size_t)entry->size);
            if (!f.read(bytes.data(), bytes.size())) bytes.clear();
        }
        uint32_t version = 0, size = 0;
        if (bytes.size() >= 12 && bytes.starts_with("GDSC")) {
            std::memcpy(&version, bytes.data() + 4, 4);
            std::memcpy(&size, bytes.data() + 8, 4);
            std::span<const uint8_t> body(reinterpret_cast<const uint8_t*>(bytes.data()) + 12, bytes.size() - 12);
            std::vector<uint8_t> plain;
            if (size > (4u << 20)) r.why = "This script is too big to show.";
            else if (size && !(m_unzstd && m_unzstd(body, size, plain) && plain.size() == size)) r.why = "Godot could not unpack this script.";
            else gd_read_tokens(version, size ? std::span<const uint8_t>(plain) : body, r.tokens, r.why);
        } else
            r.why = "Seer did not find this script's code in the game's files.";
    }
    if (!r.why.empty()) r.tokens.clear();
    return m_read[file.path] = r;
}

json GdScripts::code(const json& args, const std::vector<GdFile>& files)
{
    const std::string member = args.value("member", "");
    const GdFile* file = file_of(files, args.value("id", ""));
    if (!file) return code::note(member, "That script is not loaded right now.");
    const std::string title = file->name + (member.empty() ? "" : "." + member);
    const Read r = read(*file);
    code::Listing out;
    if (!r.why.empty()) {
        for (const auto& v : file->variables) out.add("var " + v + "\n");
        for (const auto& f : file->functions) out.add("func " + f + "()\n");
        return code::reply("signature", title, std::move(out), r.why);
    }

    std::map<std::string, json> links;
    for (const auto& other : files)
        if (other.name != file->name) links[other.name] = { { "id", "gs:" + other.path } };
    for (const auto* names : { &file->functions, &file->variables })
        for (const auto& n : *names) links[n] = { { "id", "gs:" + file->path }, { "member", n } };

    size_t first = 0, last = r.tokens.size();
    if (!member.empty()) {
        std::tie(first, last) = member_range(r.tokens, member);
        if (first == last) return code::note(title, "This script has no " + member + "; it may come from a script it extends.");
    }
    if (file->source.empty()) {
        gd_rebuild(out, { r.tokens.begin() + first, r.tokens.begin() + last }, links);
        return code::reply("gdscript", title, std::move(out),
                           "Rebuilt from the game's compiled script: comments and the original spacing are gone.");
    }
    const std::string& s = file->source;
    size_t at = member.empty() ? 0 : line_start(s, r.tokens[first].offset);
    const size_t end = member.empty() || last >= r.tokens.size() ? s.size() : line_start(s, r.tokens[last].offset);
    for (size_t i = first; i < last; i++) {
        const auto& t = r.tokens[i];
        const auto link = t.type == Identifier ? links.find(t.text) : links.end();
        if (link == links.end() || t.offset < at) continue;
        out.add(std::string_view(s).substr(at, t.offset - at));
        out.link(t.text, link->second);
        at = t.offset + t.text.size();
    }
    if (end > at) out.add(std::string_view(s).substr(at, end - at));
    return code::reply("gdscript", title, std::move(out));
}

json GdScripts::used_by(const json& args, const std::vector<GdFile>& files)
{
    const std::string member = args.value("member", "");
    const bool from = args.value("dir", "") == "from";
    const GdFile* file = file_of(files, args.value("id", ""));
    if (!file) throw std::runtime_error("that script is not loaded right now");
    json rows = json::array();
    int unread = 0;
    auto row = [&](const std::string& how, const GdFile& f, const std::string& name) {
        if (rows.size() < 300)
            rows.push_back({ { "how", how }, { "id", "gs:" + f.path }, { "member", name }, { "title", f.name + "." + name },
                             { "type", f.name } });
    };
    if (from) {
        const Read r = read(*file);
        if (!r.why.empty()) unread++;
        std::map<std::string, const GdFile*> known;
        std::set<std::string> names;
        for (const auto& f : files)
            for (const auto* list : { &f.functions, &f.variables })
                for (const auto& n : *list)
                    if (&f == file || !known.contains(n)) known[n] = &f, names.insert(n);
        for (const auto& u : gd_uses(r.tokens, member, names)) row(u.how, *known[u.name], u.name);
    } else {
        const std::string name = member.empty() ? file->name : member;
        for (const auto& f : files) {
            const Read r = read(f);
            if (!r.why.empty()) unread++;
            for (const auto& u : gd_used_by(r.tokens, name)) row(u.how, f, u.function);
        }
    }
    std::string note = "Matched by name in the scripts the game has loaded, so another script's value with the same name shows too.";
    if (unread) note += std::format(" {} script{} could not be read.", unread, unread == 1 ? "" : "s");
    return { { "ready", true }, { "rows", rows }, { "more", 0 }, { "code", true }, { "note", note } };
}

}
