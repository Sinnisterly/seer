// Native explorer: modules, targets, registered structs and raw addresses.
#include "core/internal.hpp"
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "loathe/image.hpp"
#include "loathe/memory.hpp"
#include "loathe/scan.hpp"
#include "loathe/symbols.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "self/self.hpp"
#include "self/code.hpp"

#include <windows.h>

#include <cmath>
#include <format>
#include <map>
#include <set>
#include <stdexcept>

namespace loathe::engines {

namespace {

// Names for function starts: an offset target, an export, a virtual table slot, else module+offset.
std::map<uintptr_t, std::string> function_names(const Image& img, const std::set<uintptr_t>& funcs)
{
    std::map<uintptr_t, std::string> out;
    auto name = [&](uintptr_t at, const std::string& text) { if (funcs.contains(at) && !text.empty()) out.emplace(at, text); };
    for (auto& t : targets::list()) name(t.address, t.name);

    const uintptr_t base = img.base();
    const auto pe = base + val_at<int32_t>(base + 0x3C);
    const auto dir = val_at<IMAGE_DATA_DIRECTORY>(pe + offsetof(IMAGE_NT_HEADERS, OptionalHeader.DataDirectory));
    if (const auto ex = val_at<IMAGE_EXPORT_DIRECTORY>(base + dir.VirtualAddress); dir.VirtualAddress)
        for (DWORD i = 0; i < ex.NumberOfNames && i < 0x10000; i++) {
            const auto ordinal = val_at<uint16_t>(base + ex.AddressOfNameOrdinals + i * 2);
            const auto at = base + val_at<uint32_t>(base + ex.AddressOfFunctions + ordinal * 4);
            if (funcs.contains(at)) name(at, mem::read_cstr(base + val_at<uint32_t>(base + ex.AddressOfNames + i * 4), 256));
        }

    constexpr uintptr_t P = sizeof(void*);
    std::map<uintptr_t, uintptr_t> slots;  // function -> one pointer to it in the program's data
    for (auto& r : img.data()) {
        if (!mem::readable(r.begin, r.end - r.begin)) continue;
        for (uintptr_t at = r.begin; at + P <= r.end; at += P)
            if (const auto v = *reinterpret_cast<const uintptr_t*>(at); funcs.contains(v) && !out.contains(v)) slots.emplace(v, at);
    }
    for (auto& [func, slot] : slots)
        for (uintptr_t k = 0, table = slot; k < 64 && img.contains(table - P); k++, table -= P) {
            const auto meta = ptr_at(table - P);
            if (!img.contains(meta) || img.in_code(meta)) continue;
            if (const auto cls = img.rtti_name(reinterpret_cast<uintptr_t>(&table)); !cls.empty()) {
                name(func, std::format("{}::virtual_{}", cls, k));
                break;
            }
        }
    for (uintptr_t f : funcs) out.emplace(f, place(f));
    return out;
}

// func_of, and for a small function with no unwind entry the start after the padding before it.
std::optional<uintptr_t> start_of(const Image& img, uintptr_t at)
{
    if (auto f = img.func_of(at)) return f;
    for (uintptr_t p = at & ~uintptr_t(0xF); p > at - 0x1000 && img.in_code(p); p -= 0x10)
        if (const auto before = val_at<uint8_t>(p - 1); before == 0xCC || before == 0x90 || before == 0xC3) return p;
    return std::nullopt;
}

// {id: "0x..", "Game.exe+0x1E40" or "tgt:<target>"}, or {address} or {module, rva}.
uintptr_t asked_address(const json& a)
{
    std::string id = a.value("id", a.value("address", ""));
    if (id.rfind("tgt:", 0) == 0) return targets::address(id.substr(4));
    std::string module = a.value("module", ""), offset = a.value("rva", "");
    if (const auto plus = id.rfind('+'); plus != std::string::npos) module = id.substr(0, plus), offset = id.substr(plus + 1);
    if (module.empty()) return (uintptr_t)util::parse_hex(id).value_or(0);
    const auto m = scan::module(module);
    const auto rva = util::parse_hex(offset);
    return m && rva && *rva < m->size ? m->base + (uintptr_t)*rva : 0;
}

class NativeEngine : public Engine
{
public:
    std::string id() const override { return "native"; }
    std::string label() const override { return "Native"; }
    bool types(const types::Sink& sink) override { return self::rtti_types(sink); }

    json tree(const json& a) override
    {
        std::string parent = a.value("parent", "");
        json nodes = json::array();
        if (parent.empty()) {
            nodes.push_back(node("group:modules", "Modules", "folder", (int)scan::modules().size()));
            nodes.push_back(node("group:targets", "Targets", "folder", (int)targets::list().size()));
            nodes.push_back(node("group:structs", "Structs", "folder", (int)symbols::names().size()));
        } else if (parent == "group:modules") {
            for (auto& m : scan::modules()) nodes.push_back(node("mod:" + m.name, m.name, "module", 0, util::hex(m.base)));
        } else if (parent == "group:targets") {
            for (auto& t : targets::list())
                nodes.push_back(node("tgt:" + t.name, t.name, "target:" + std::string(targets::status_name(t.status)), 0, t.address ? util::hex(t.address) : ""));
        } else if (parent == "group:structs") {
            for (auto& n : symbols::names()) nodes.push_back(node("struct:" + n, n, "struct", 0));
        }
        return { { "nodes", nodes } };
    }

    json inspect(const json& a) override
    {
        std::string id = a.value("id", "");
        if (id.rfind("mod:", 0) == 0) {
            auto m = scan::module(id.substr(4));
            if (!m) throw std::runtime_error("module is not loaded");
            auto img = Image::open(*m);
            json rows = json::array();
            rows.push_back(member("base", "ptr", util::hex(m->base)));
            rows.push_back(member("size", "uint32", util::hex(m->size)));
            rows.push_back(member("path", "string", util::narrow(m->path)));
            json secs = json::array();
            if (img) {
                for (auto& r : img->code()) secs.push_back(member("code", "range", util::hex(r.begin) + " - " + util::hex(r.end)));
                for (auto& r : img->data()) secs.push_back(member("data", "range", util::hex(r.begin) + " - " + util::hex(r.end)));
            }
            return { { "title", m->name }, { "type", "module" }, { "address", util::hex(m->base) },
                     { "sections", json::array({ { { "name", "Module" }, { "members", rows } }, { { "name", "Sections" }, { "members", secs } } }) } };
        }
        if (id.rfind("tgt:", 0) == 0) {
            auto t = targets::get(id.substr(4));
            if (!t) throw std::runtime_error("no such target");
            json rows = json::array();
            rows.push_back(member("status", "string", targets::status_name(t->status)));
            rows.push_back(member("address", "ptr", t->address ? util::hex(t->address) : "-"));
            rows.push_back(member("rva", "uint32", t->address ? util::hex(t->rva) : "-"));
            rows.push_back(member("seen", "uint32", t->seen ? util::hex(*t->seen) : "-"));
            rows.push_back(member("via", "string", t->via));
            if (!t->reason.empty()) rows.push_back(member("reason", "string", t->reason));
            return { { "title", t->name }, { "type", "target" }, { "address", t->address ? util::hex(t->address) : "" },
                     { "sections", json::array({ { { "name", "Target" }, { "members", rows } } }) } };
        }
        if (id.rfind("struct:", 0) == 0) {
            auto* s = symbols::find(id.substr(7));
            if (!s) throw std::runtime_error("no such struct");
            json rows = json::array();
            for (auto& f : s->fields) {
                json r = member(f.name, symbols::type_name(f.type), nullptr);
                r["offset"] = util::hex(f.offset);
                rows.push_back(r);
            }
            return { { "title", s->name }, { "type", "struct" }, { "sections", json::array({ { { "name", "Fields" }, { "members", rows } } }) } };
        }
        throw std::runtime_error("pick a module, target or struct");
    }

    json trace_targets(const json& a) override
    {
        if (!a.contains("functions")) throw std::runtime_error("This game has no class names, so give a function or an address to watch.");
        json out = json::array();
        for (const auto& f : a["functions"]) {
            uintptr_t at = asked_address(f);
            const auto module = at ? module_at(at) : std::nullopt;
            const auto img = module ? Image::open(*module) : nullptr;
            if (img && img->in_code(at))
                if (const auto start = start_of(*img, at)) at = *start;
            const std::string title = !at ? f.value("id", "") : img ? function_names(*img, { at }).at(at) : util::hex(at);
            out.push_back({ { "key", util::hex(at) }, { "title", title }, { "id", util::hex(at) }, { "member", f.value("member", "") },
                            { "address", util::hex(at) } });
        }
        return out;
    }

    std::string method_at(uintptr_t address) override
    {
        const auto module = module_at(address);
        const auto img = module ? Image::open(*module) : nullptr;
        if (!img || !img->in_code(address)) return "";
        const auto start = start_of(*img, address);
        return start ? function_names(*img, { *start }).at(*start) : place(address);
    }

    // Assembly of one function, with the calls Seer can name.
    json code(const json& a) override
    {
        uintptr_t at = asked_address(a);
        if (!at) return code::note("", "Pick a function or an address, such as Game.exe+0x1E40.");
        const auto module = module_at(at);
        const auto img = module ? Image::open(*module) : nullptr;
        if (!img || !img->in_code(at)) return code::note(place(at), "That address is not program code.");
        if (const auto start = start_of(*img, at)) at = *start;

        std::vector<uintptr_t> targets;
        code::Listing listing;
        code::assembly(listing, at, nullptr, &targets);
        std::set<uintptr_t> wanted(targets.begin(), targets.end());
        wanted.insert(at);
        const auto names = function_names(*img, wanted);
        code::assembly(listing, at, [&](uintptr_t to) -> std::optional<code::Named> {
            const auto it = names.find(to);
            if (it == names.end()) return std::nullopt;
            return code::Named{ it->second, { { "id", util::hex(to) } } };
        });
        return code::reply("asm", names.at(at), std::move(listing), "Native code has no source in it, so this is its assembly.");
    }

    json used_by(const json& a) override
    {
        uintptr_t at = asked_address(a);
        if (!at) throw std::runtime_error("Give a function or an address, such as Game.exe+0x1E40.");
        const auto module = module_at(at);
        const auto img = module ? Image::open(*module) : nullptr;
        if (!img)
            return { { "ready", true }, { "rows", json::array() }, { "more", 0 }, { "code", false },
                     { "note", "That address is not inside a program file, so no code can name it directly." } };

        const bool code = img->in_code(at), from = a.value("dir", "") == "from";
        std::string note;
        if (code)
            if (const auto start = start_of(*img, at); start && *start != at) {
                at = *start;
                note = "That address is inside " + place(at) + ", so this is about the whole function. ";
            }
        std::vector<std::pair<uintptr_t, const char*>> found;
        if (from) {
            if (code)
                for (auto f : calls_from(*img, at)) found.emplace_back(f, "calls");
            note += code ? "Only direct calls show. Calls through a pointer or a virtual table cannot be seen."
                         : "Only a function uses other things, and this address is data.";
        } else {
            std::set<uintptr_t> seen;
            if (code)
                for (auto f : img->callers(at, 1000)) seen.insert(f), found.emplace_back(f, "calls");
            for (auto ref : img->code_refs(at, 1000))
                if (const auto f = start_of(*img, ref); f && seen.insert(*f).second) found.emplace_back(*f, "uses");
            note += code ? "Seer looked for code that calls or names this function. Calls through a pointer or a virtual table cannot be seen."
                         : "Seer looked for code that names this address directly. Code that reaches it through a pointer does not show.";
        }
        const size_t more = found.size() > 300 ? found.size() - 300 : 0;
        found.resize(found.size() - more);
        std::set<uintptr_t> funcs;
        for (auto& [f, how] : found) funcs.insert(f);
        const auto names = function_names(*img, funcs);
        json rows = json::array();
        for (auto& [f, how] : found) rows.push_back({ { "how", how }, { "id", util::hex(f) }, { "title", names.at(f) } });
        return { { "ready", true }, { "rows", rows }, { "more", more }, { "code", true }, { "note", note } };
    }

    json set(const json&) override { throw std::runtime_error("use the memory view to edit native values"); }
    json invoke(const json&) override { throw std::runtime_error("use the function caller for native code"); }

    json classes(const json& a) override
    {
        std::string f = util::lower(a.value("filter", ""));
        json out = json::array();
        for (auto& n : symbols::names())
            if (f.empty() || util::lower(n).find(f) != std::string::npos) out.push_back({ { "id", "struct:" + n }, { "name", n }, { "ns", "" }, { "assembly", "structs" } });
        return { { "classes", out } };
    }

    json class_info(const json& a) override { return inspect(a); }

    // A memory address or pointer chain, read as "value_type" (float by default).
    json read_ref(const json& ref) override
    {
        std::string why;
        auto a = detail::native_ref_address(ref, why);
        if (!a) return nullptr;
        auto t = symbols::type_from(ref.value("value_type", "float")).value_or(symbols::Type::F32);
        return symbols::read_value(*a, t);
    }
    bool write_ref(const json& ref, const json& v) override
    {
        std::string why;
        auto a = detail::native_ref_address(ref, why);
        if (!a) return false;
        auto t = symbols::type_from(ref.value("value_type", "float")).value_or(symbols::Type::F32);
        double d = v.is_boolean() ? (v.get<bool>() ? 1.0 : 0.0) : v.is_number() ? v.get<double>() : 0.0;
        json out = (t == symbols::Type::F32 || t == symbols::Type::F64) ? json(d) : t == symbols::Type::Bool ? json(d != 0)
                 : v.is_number_integer() ? v : json((int64_t)std::llround(d));  // integers stay exact
        return symbols::write_value(*a, t, out);
    }

private:
    static json node(const std::string& id, const std::string& name, const std::string& kind, int children, const std::string& note = "")
    {
        return { { "id", id }, { "name", name }, { "kind", kind }, { "children", children }, { "note", note } };
    }
    static json member(const std::string& name, const std::string& type, json value)
    {
        return { { "name", name }, { "type", type }, { "value", value }, { "kind", "field" }, { "editable", false } };
    }
};

}

std::unique_ptr<Engine> make_native() { return std::make_unique<NativeEngine>(); }

}
