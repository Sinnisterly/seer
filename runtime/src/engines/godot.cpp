// Godot 3 and 4 scene tree explorer. Godot has no runtime reflection we can reach
// from outside, so this walks the SceneTree with offsets from the "godot"
// section of mod_offsets.json. Defaults match official x64 release builds; check
// them per game with the raw memory view and override what differs.
#include "engines/collection_path.hpp"
#include "engines/common.hpp"
#include "engines/factories.hpp"
#include "loathe/game.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/scan.hpp"
#include "loathe/targets.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace loathe::engines {

namespace {

struct Layout
{
    int version = 4;
    int64_t tree_root = 0x2B0;       // SceneTree::root (Window* / Viewport*)
    int64_t node_name = 0x190;       // Node::data.name (StringName)
    int64_t node_parent = 0x170;     // Node::data.parent
    int64_t node_children = 0x1A8;   // 4.x: LocalVector<Node*> children_cache {count, cap, data}. 3.x: Vector<Node*>
    int64_t sn_name = 0x10;          // StringName::_Data::name (String)
    int64_t sn_cname = 0x08;         // StringName::_Data::cname (const char*)
};

Layout layout_for(int version)
{
    Layout l;
    l.version = version;
    if (version == 3) {
        l.tree_root = 0x1D8;
        l.node_parent = 0x110;
        l.node_name = 0x128;
        l.node_children = 0x118;
        l.sn_cname = 0x08;
        l.sn_name = 0x10;
    }
    return l;
}

class GodotEngine : public Engine
{
public:
    std::string id() const override { return "godot"; }
    std::string label() const override { return "Godot " + std::to_string(m_l.version); }
    bool ready() const override { return scene_tree() != 0; }
    json info() const override { return { { "version", m_l.version }, { "SceneTree", util::hex(scene_tree()) } }; }

    void resolve_bindings() override
    {
        std::lock_guard lock(m_mutex);
        json sec = targets::section("godot");
        int ver = static_cast<int>(jnum(sec, "version", 0));
        if (!ver) {
            const GameInfo* g = current_game();
            ver = g && util::lower(g->engine) == "godot3" ? 3 : 4;
        }
        m_l = layout_for(ver);
        json o = sec.value("offsets", json::object());
        m_l.tree_root = jnum(o, "SceneTree.root", m_l.tree_root);
        m_l.node_name = jnum(o, "Node.name", m_l.node_name);
        m_l.node_parent = jnum(o, "Node.parent", m_l.node_parent);
        m_l.node_children = jnum(o, "Node.children", m_l.node_children);
        m_l.sn_name = jnum(o, "StringName.name", m_l.sn_name);
        m_l.sn_cname = jnum(o, "StringName.cname", m_l.sn_cname);

        m_slot = 0;
        if (auto exe = scan::module()) m_img = Image::open(*exe);
        if (sec.contains("SceneTree") && sec["SceneTree"].is_object()) {
            // The anchor points at SceneTree::singleton, a static pointer. Keep the
            // address: the game may create or replace the tree after this.
            m_slot = targets::resolve_def("godot", "SceneTree", sec["SceneTree"]).address;
        } else {
            targets::Target t;
            t.name = "SceneTree";
            t.section = "godot";
            t.reason = "add a SceneTree anchor under \"godot\" in mod_offsets.json";
            targets::report(t);
        }
        if (ready()) log::info("Godot", "SceneTree at {}, root {}", util::hex(scene_tree()), util::hex(root()));
    }

    json layout_dump() override
    {
        std::lock_guard lock(m_mutex);
        return { { "version", m_l.version }, { "SceneTree", util::hex(scene_tree()) }, { "root", util::hex(root()) },
                 { "offsets", { { "SceneTree.root", util::hex(m_l.tree_root) }, { "Node.name", util::hex(m_l.node_name) },
                                { "Node.parent", util::hex(m_l.node_parent) }, { "Node.children", util::hex(m_l.node_children) } } } };
    }

    json tree(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        std::string parent = a.value("parent", "");
        json nodes = json::array();
        std::vector<uintptr_t> list;
        if (parent.empty()) list.push_back(root());
        else list = children(from_id(parent));
        for (uintptr_t n : list) {
            if (!n) continue;
            nodes.push_back(node(to_id(n), name_of(n), class_of(n), (int)children(n).size(), util::hex(n)));
            if (nodes.size() >= 5000) break;
        }
        return { { "nodes", nodes } };
    }

    json inspect(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        uintptr_t n = from_id(a.value("id", ""));
        if (!n) throw std::runtime_error("pick a node");
        json info = json::array();
        info.push_back(member("path", "string", path_of(n)));
        info.push_back(member("class", "string", class_of(n)));
        uintptr_t p = ptr_at(n + m_l.node_parent);
        info.push_back(member("parent", "object", p ? json(to_id(p)) : json()));
        info.push_back(member("children", "int32", (int)children(n).size()));
        return { { "title", name_of(n) }, { "type", class_of(n) }, { "address", util::hex(n) },
                 { "sections", json::array({ section("Node", info), section("Memory", raw_rows(n, 0x200)) }) } };
    }

    json set(const json&) override { throw std::runtime_error("edit Godot values from the memory view, then save the offset as a feature"); }
    json invoke(const json&) override { throw std::runtime_error("calling Godot methods is not supported yet"); }

    json classes(const json& a) override
    {
        std::lock_guard lock(m_mutex);
        need_ready();
        std::string f = util::lower(a.value("filter", ""));
        std::map<std::string, std::string> seen;
        walk_tree(root(), [this](uintptr_t n) { return children(n); }, [&](uintptr_t n) {
            std::string c = class_of(n);
            if (f.empty() || util::lower(c).find(f) != std::string::npos) seen.emplace(c, to_id(n));
        });
        json out = json::array();
        for (auto& [c, id] : seen) out.push_back({ { "id", id }, { "name", c }, { "ns", "" }, { "assembly", "" } });
        return { { "classes", out } };
    }

    json class_info(const json& a) override { return inspect(a); }

    // ref: {"engine":"godot","path":"/root/Main/Player","offset":"0x2A0","type":"float"}
    json read_ref(const json& ref) override
    {
        std::lock_guard lock(m_mutex);
        uintptr_t n = ready() ? by_path(ref.value("path", "")) : 0;
        return n ? read_typed(n + jnum(ref, "offset", 0), ref.value("type", "float")) : json();
    }

    bool write_ref(const json& ref, const json& v) override
    {
        std::lock_guard lock(m_mutex);
        uintptr_t n = ready() ? by_path(ref.value("path", "")) : 0;
        return n && write_typed(n + jnum(ref, "offset", 0), ref.value("type", "float"), v);
    }

private:
    std::recursive_mutex m_mutex;
    Layout m_l;
    uintptr_t m_slot = 0;  // address of SceneTree::singleton
    std::shared_ptr<Image> m_img;

    void need_ready() const
    {
        if (!m_slot) throw std::runtime_error("SceneTree not found. Add a SceneTree anchor under \"godot\" in mod_offsets.json");
        if (!ready()) throw std::runtime_error("The game has not created its SceneTree yet, so try again in a moment.");
    }

    static std::string to_id(uintptr_t n) { return "gnode:" + util::hex(n); }
    static uintptr_t from_id(const std::string& id)
    {
        if (id.rfind("gnode:", 0) != 0) return 0;
        return static_cast<uintptr_t>(util::parse_hex(id.substr(6)).value_or(0));
    }

    uintptr_t scene_tree() const { return ptr_at(m_slot); }
    uintptr_t root() const
    {
        const uintptr_t t = scene_tree();
        return t ? ptr_at(t + m_l.tree_root) : 0;
    }

    std::vector<uintptr_t> children(uintptr_t n) const
    {
        std::vector<uintptr_t> out;
        if (!n) return out;
        uintptr_t at = n + m_l.node_children;
        uintptr_t data = 0;
        uint32_t count = 0;
        if (m_l.version >= 4) {
            count = val_at<uint32_t>(at);
            data = ptr_at(at + 8);
        } else {
            data = ptr_at(at);  // CowData: size lives just before the elements
            count = data ? val_at<uint32_t>(data - 4) : 0;
        }
        if (!data || count > 100000) return out;
        for (uint32_t i = 0; i < count; i++)
            if (uintptr_t c = ptr_at(data + i * sizeof(void*))) out.push_back(c);
        return out;
    }

    std::string string_name(uintptr_t sn_data) const
    {
        if (!sn_data) return "";
        if (uintptr_t c = ptr_at(sn_data + m_l.sn_cname)) return mem::read_cstr(c, 256);
        uintptr_t s = ptr_at(sn_data + m_l.sn_name);
        if (!s) return "";
        if (m_l.version >= 4) {  // char32_t
            std::string out;
            for (int i = 0; i < 256; i++) {
                uint32_t ch = val_at<uint32_t>(s + i * 4);
                if (!ch) break;
                std::wstring w(1, ch < 0x10000 ? static_cast<wchar_t>(ch) : L'?');
                out += util::narrow(w);
            }
            return out;
        }
        return mem::read_wstr(s, 256);  // wchar_t on Windows
    }

    std::string name_of(uintptr_t n) const { return string_name(ptr_at(n + m_l.node_name)); }

    std::string class_of(uintptr_t n) const
    {
        if (m_img) {
            std::string r = m_img->rtti_name(n);
            if (!r.empty()) return r;
        }
        return "Node";
    }

    std::string path_of(uintptr_t n) const
    {
        std::string s;
        for (int i = 0; n && i < 64; i++, n = ptr_at(n + m_l.node_parent)) s = "/" + name_of(n) + s;
        return s;
    }

    uintptr_t by_path(const std::string& path) const
    {
        auto parts = util::split(path, '/');
        uintptr_t cur = root();
        bool first = true;
        for (auto& p : parts) {
            if (p.empty()) continue;
            if (first) {
                first = false;
                if (p == name_of(cur)) continue;
            }
            uintptr_t next = 0;
            for (uintptr_t c : children(cur))
                if (name_of(c) == p) next = c;
            if (!next) return 0;
            cur = next;
        }
        return cur;
    }
};

}

std::unique_ptr<Engine> make_godot() { return std::make_unique<GodotEngine>(); }

}
