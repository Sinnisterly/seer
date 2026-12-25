// Native explorer: modules, targets, registered structs and raw addresses.
#include "core/internal.hpp"
#include "engines/factories.hpp"
#include "loathe/image.hpp"
#include "loathe/memory.hpp"
#include "loathe/scan.hpp"
#include "loathe/symbols.hpp"
#include "loathe/targets.hpp"
#include "loathe/util.hpp"
#include "self/self.hpp"

#include <cmath>
#include <format>
#include <stdexcept>

namespace loathe::engines {

namespace {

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
