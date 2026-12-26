#include "self/writers.hpp"
#include "self/unreal_writers.hpp"
#include "self/self.hpp"
#include "self/il2cpp_writers.hpp"
#include "core/internal.hpp"
#include "loathe/features.hpp"
#include "loathe/paths.hpp"
#include "loathe/targets.hpp"
#include "loathe/log.hpp"
#include "loathe/util.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>

namespace loathe::self {

Stream::Stream(const std::filesystem::path& dump, std::string name) : m_path(dump / util::widen(name)), m_name(std::move(name))
{
    std::filesystem::create_directories(m_path.parent_path());
    m_part = m_path;
    m_part += L".part";
    m_out.open(m_part, std::ios::binary | std::ios::trunc);
    if (!m_out) throw std::runtime_error("Could not write " + m_name + ". Check that the dump folder can be written to.");
}

Stream::~Stream()
{
    std::error_code ec;
    if (m_out.is_open()) m_out.close();
    std::filesystem::remove(m_part, ec);
}

void Stream::finish(Written& out)
{
    m_out.close();
    if (!m_out) throw std::runtime_error("Could not finish " + m_name + ". The disk may be full.");
    std::error_code ec;
    std::filesystem::rename(m_part, m_path, ec);
    if (ec) throw std::runtime_error("Could not replace " + m_name + ". Close programs that have it open and dump again.");
    out.files.push_back(m_name);
}

namespace {
class TypeLines : public Writer
{
public:
    TypeLines(const std::filesystem::path& dump, const std::string& folder) : m_file(dump, folder + "/types.jsonl") {}
    void add(const types::Type& t) override { m_file.write(types::to_json(t).dump(-1, ' ', false, json::error_handler_t::replace) + "\n"); }
    void finish(Written& out) override { m_file.finish(out); }

private:
    Stream m_file;
};

// dump.cs for the C# engines, in the shape Il2CppDumper made common.
class CSharp : public Writer
{
public:
    CSharp(const std::filesystem::path& dump, const std::string& folder) : m_file(dump, folder + "/dump.cs")
    {
        m_file.write("// Dumped by Seer. Game code only, engine and system assemblies are left out.\n"
                     "// Offsets and RVAs are for this game build only.\n\n");
    }
    void add(const types::Type& t) override
    {
        std::string cs;
        if (!t.module.empty() && t.module != m_module) cs += "// Assembly: " + (m_module = t.module) + "\n\n";
        cs += "// Namespace: " + t.ns + "\n";
        cs += word(t.extra, "access") + word(t.extra, "modifiers") + t.kind + " " + t.name;
        std::string bases = t.kind == "enum" ? (t.underlying == "int" || t.underlying == "System.Int32" ? "" : t.underlying) : t.base;
        for (auto& i : t.interfaces) bases += (bases.empty() ? "" : ", ") + i;
        cs += (bases.empty() ? "" : " : " + bases) + "\n{\n";
        for (auto& note : t.notes) cs += "    // " + one_line(note) + "\n";
        for (auto& v : t.values) cs += "    " + v.name + " = " + v.value.dump() + ",\n";

        const size_t top = cs.size();
        auto section = [&, first = true](const char* title) mutable {
            if (!first || cs.size() > top) cs += "\n";
            first = false;
            cs += std::string("    // ") + title + "\n";
        };
        if (!t.fields.empty()) section("Fields");
        for (auto& f : t.fields) {
            cs += "    " + space(f.access) + (f.is_const ? "const " : f.is_static ? "static " : "");
            if (f.extra.is_object() && f.extra.value("readonly", false)) cs += "readonly ";
            cs += f.type + " " + f.name;
            if (f.count > 1) cs += std::format("[{}]", f.count);
            if (!f.value.empty()) cs += " = " + f.value;
            cs += ";";
            if (!f.is_const && f.offset >= 0) cs += std::format(" // 0x{:X}", f.offset);
            cs += "\n";
        }
        if (!t.properties.empty()) section("Properties");
        for (auto& p : t.properties)
            cs += "    " + space(p.access) + (p.is_static ? "static " : "") + p.type + " " + p.name + " { " + (p.get ? "get; " : "") + (p.set ? "set; " : "") + "}\n";
        if (!t.events.empty()) section("Events");
        const json statics = t.extra.is_object() ? t.extra.value("static_events", json::array()) : json::array();
        for (auto& [type, name] : t.events) {
            const bool is_static = std::find(statics.begin(), statics.end(), name) != statics.end();
            cs += std::string("    ") + (is_static ? "static " : "") + "event " + type + " " + name + ";\n";
        }
        if (!t.methods.empty()) section("Methods");
        for (auto& m : t.methods) {
            if (!t.native.empty()) cs += "    // RVA: " + (m.rva >= 0 ? std::format("0x{:X}", m.rva) : std::string("none")) + "\n";
            cs += "    " + space(m.access);
            cs += m.is_static ? "static " : m.is_abstract ? "abstract " : m.is_virtual ? "virtual " : "";
            cs += space(m.ret) + m.name + "(" + params(m) + ") { }\n";
            if (!t.native.empty()) cs += "\n";
        }
        cs += "}\n\n";
        m_file.write(cs);
    }
    void finish(Written& out) override { m_file.finish(out); }

    static std::string params(const types::Method& m)
    {
        std::string s;
        for (auto& p : m.params) s += (s.empty() ? "" : ", ") + p.type + (p.name.empty() ? "" : " " + p.name);
        return s;
    }

private:
    static std::string space(const std::string& s) { return s.empty() ? s : s + " "; }
    static std::string word(const json& extra, const char* key) { return extra.is_object() ? space(extra.value(key, "")) : ""; }
    static std::string one_line(std::string s)
    {
        std::replace(s.begin(), s.end(), '\n', ' ');
        return s;
    }

    Stream m_file;
    std::string m_module;
};

class MethodsCsv : public Writer
{
public:
    MethodsCsv(const std::filesystem::path& dump, const std::string& folder) : m_file(dump, folder + "/methods.csv")
    {
        m_file.write("assembly,namespace,class,method,rva,return,params,static\n");
    }
    void add(const types::Type& t) override
    {
        for (auto& m : t.methods) {
            const std::string rva = m.rva >= 0 ? std::format("0x{:X}", m.rva) : "", params = CSharp::params(m);
            std::string row;
            for (const std::string* value : { &t.module, &t.ns, &t.name, &m.name, &rva, &m.ret, &params }) {
                row += '"';
                for (char c : *value) {
                    if (c == '"') row += '"';
                    row += c;
                }
                row += "\",";
            }
            m_file.write(row + (m.is_static ? "1\n" : "0\n"));
        }
    }
    void finish(Written& out) override { m_file.finish(out); }

private:
    Stream m_file;
};

}

// What the last-version comparison needs to know about this run of the game.
Build current_build()
{
    const json info = game_info();
    const std::string engine = info.value("engine", "");
    // The exe alone does not change when only a managed DLL does, so every file the history watches counts.
    Build b{ detail::game_build() + " " + fingerprint(engine, paths::exe_path()).dump(), info.value("version", "") };
    if (b.label.empty()) b.label = steam_build(install_folder(paths::exe_path()));
    if (b.label.empty()) b.label = detail::game_build();
    return b;
}

std::vector<std::unique_ptr<Writer>> writers_for(const Engine& engine, const std::filesystem::path& dump, const json& facts,
                                                 const Formats& formats)
{
    std::vector<std::unique_ptr<Writer>> out;
    const std::string folder = engine.dump_folder();
    out.push_back(std::make_unique<TypeLines>(dump, folder));
    if (formats.contains("code") && (folder == "mono" || folder == "dotnet" || folder == "il2cpp"))
        out.push_back(std::make_unique<CSharp>(dump, folder));
    if (formats.contains("code") && folder == "il2cpp") out.push_back(std::make_unique<MethodsCsv>(dump, folder));
    if (formats.contains("ida") && folder == "il2cpp") out.push_back(make_il2cpp_writer(dump, facts));
    if (folder == "unreal" && (formats.contains("sdk") || formats.contains("offsets") || formats.contains("ida") || formats.contains("usmap")))
        out.push_back(unreal_writer(dump, facts, formats));
    // An exported menu keeps no record of the game.
    if (const auto base = snapshot_base(); !detail::player() && !base.empty())
        out.push_back(make_changes_writer(dump, folder, engine.label(), base, current_build(),
                                          { { "features", features::list_json() }, { "bindings", targets::document() } }));
    return out;
}

bool write_types(Engine& engine, const std::filesystem::path& dump, const Formats& formats, Written& out)
{
    auto writers = writers_for(engine, dump, engine.dump_facts(), formats);
    size_t count = 0;
    if (!engine.types([&](const types::Type& t) {
            for (auto& w : writers) w->add(t);
            count++;
        }))
        return false;
    // One format that fails must not take the others with it.
    for (auto& w : writers) {
        try {
            w->finish(out);
        } catch (const std::exception& e) {
            log::warn("Dump", "{}", e.what());
            out.notes.push_back(std::string("Problem: ") + e.what());
        }
    }
    out.notes.push_back(std::format("{}: {} types.", engine.label(), count));
    return true;
}
}
