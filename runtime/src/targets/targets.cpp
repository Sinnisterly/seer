#include "core/main_thread.hpp"
#include "loathe/targets.hpp"

#include <set>

#include "core/internal.hpp"
#include "loathe/engine.hpp"
#include "loathe/files.hpp"
#include "loathe/image.hpp"
#include "loathe/log.hpp"
#include "loathe/memory.hpp"
#include "loathe/paths.hpp"
#include "loathe/scan.hpp"
#include "loathe/settings.hpp"
#include "loathe/symbols.hpp"
#include "loathe/util.hpp"

#include <Zydis/Zydis.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <set>

namespace loathe::targets {

namespace {

const char* kFile = "mod_offsets.json";
const char* kDictSections[] = { "rvas", "unity", "dotnet", "unreal", "godot", "structs" };

// Held while the engines resolve their bindings, which waits for the engine's own lock and
// so for the game's thread.
main_thread::Mutex g_mutex;
json g_doc = json::object();       // merged defaults + mod_offsets.json
json g_pins = json::object();      // section -> name -> entry, not saved yet
std::map<std::string, Target> g_targets;
std::map<std::string, std::shared_ptr<Image>> g_images;
std::set<std::string> g_busy;      // cycle guard for "target" anchors
bool g_unsaved = false;
std::atomic<uint64_t> g_rev{ 1 };
bool g_in_resolve_all = false;  // engine reports are logged by resolve_all itself
Policy g_policy = Policy::Auto;

void bump()
{
    g_rev++;
    detail::emit("targets", json{ { "revision", g_rev.load() }, { "unsaved", g_unsaved } });
}

std::shared_ptr<Image> image_for(const std::string& module)
{
    auto it = g_images.find(module);
    if (it != g_images.end()) return it->second;
    auto m = scan::module(module);
    auto img = m ? Image::open(*m) : nullptr;
    g_images[module] = img;
    return img;
}

std::optional<uint32_t> hex32(const json& j, const char* key)
{
    if (!j.is_object() || !j.contains(key)) return std::nullopt;
    const json& v = j[key];
    if (v.is_number_unsigned() || v.is_number_integer()) return (uint32_t)v.get<int64_t>();
    if (v.is_string()) if (auto x = util::parse_hex(v.get<std::string>())) return (uint32_t)*x;
    return std::nullopt;
}

// ---------- validation: drop bad entries, keep the rest ----------

bool valid_target(const json& t, std::string& why)
{
    if (!t.is_object()) { why = "not an object"; return false; }
    if (!t.contains("name") || !t["name"].is_string() || t["name"].get<std::string>().empty()) { why = "missing name"; return false; }
    if (t.contains("module") && !t["module"].is_string()) { why = "module must be text"; return false; }
    if (!t.contains("anchors") || !t["anchors"].is_array() || t["anchors"].empty()) { why = "needs at least one anchor"; return false; }
    for (auto& a : t["anchors"]) {
        if (!a.is_object() || !a.contains("kind") || !a["kind"].is_string()) { why = "an anchor has no kind"; return false; }
        std::string k = a["kind"];
        if ((k == "aob" || k == "sig") && (!a.contains("pattern") || !a["pattern"].is_string() || !scan::Pattern::parse(a["pattern"].get<std::string>()))) {
            why = "a pattern is not valid"; return false;
        }
    }
    return true;
}

json clean(const json& in, std::vector<std::string>& problems)
{
    json out = json::object();
    for (auto& [k, v] : in.items()) {
        if (k == "targets") {
            if (!v.is_array()) { problems.push_back("\"targets\" must be a list"); continue; }
            json arr = json::array();
            for (auto& t : v) {
                std::string why;
                if (valid_target(t, why)) arr.push_back(t);
                else problems.push_back(std::format("target {} skipped: {}", t.is_object() && t.contains("name") && t["name"].is_string() ? t["name"].get<std::string>() : "?", why));
            }
            out[k] = arr;
        } else if (std::find(std::begin(kDictSections), std::end(kDictSections), k) != std::end(kDictSections)) {
            if (!v.is_object()) { problems.push_back(std::format("\"{}\" must be an object", k)); continue; }
            json obj = json::object();
            for (auto& [name, e] : v.items()) {
                if (e.is_object() || (k == "unreal" || k == "godot")) obj[name] = e;
                else problems.push_back(std::format("{}.{} skipped: not an object", k, name));
            }
            out[k] = obj;
        } else {
            out[k] = v;
        }
    }
    return out;
}

json merge(json base, const json& over)
{
    for (auto& [k, v] : over.items()) {
        if (k == "targets" && base.contains("targets") && base["targets"].is_array()) {
            for (auto& t : v) {
                auto& arr = base["targets"];
                auto it = std::find_if(arr.begin(), arr.end(), [&](const json& x) { return x.value("name", "") == t.value("name", ""); });
                if (it != arr.end()) *it = t;
                else arr.push_back(t);
            }
        } else if (v.is_object() && base.contains(k) && base[k].is_object()) {
            for (auto& [n, e] : v.items()) base[k][n] = e;
        } else {
            base[k] = v;
        }
    }
    return base;
}

// ---------- anchor resolution ----------

bool bytes_match(uintptr_t at, const scan::Pattern& p)
{
    std::vector<uint8_t> buf(p.size());
    if (!mem::read(at, buf.data(), buf.size())) return false;
    for (size_t i = 0; i < p.size(); i++)
        if (p.bytes[i] >= 0 && buf[i] != (uint8_t)p.bytes[i]) return false;
    return true;
}

std::vector<uintptr_t> apply_hops(Image& img, std::vector<uintptr_t> funcs, const json& a)
{
    if (!a.contains("hops") || !a["hops"].is_array()) return funcs;
    for (auto& h : a["hops"]) {
        std::set<uintptr_t> next;
        for (uintptr_t f : funcs) {
            if (h.contains("callees")) for (auto g : img.callees(f, h["callees"].get<int>())) next.insert(g);
            else if (h.contains("callers")) for (auto g : img.callers(f)) next.insert(g);
        }
        funcs.assign(next.begin(), next.end());
    }
    return funcs;
}

std::optional<uintptr_t> resolve_one(const std::string& name);

// Returns function starts (or sites for aob) that one anchor points at.
// raw: how many places a pattern matched, before owners and hops.
std::vector<uintptr_t> run_anchor(Image& img, const json& a, bool& yields_site, size_t* raw = nullptr)
{
    std::string k = a.value("kind", "");
    int off = a.value("offset", 0);
    std::vector<uintptr_t> base;
    yields_site = false;
    if (k == "aob" || k == "sig") {
        auto p = scan::Pattern::parse(a.value("pattern", ""));
        if (p) for (auto h : scan::find(*p, img.code(), 16)) base.push_back(h + off);
        if (raw) *raw = base.size();
        std::string y = k == "sig" ? "func" : a.value("yields", "site");
        if (y == "owner") {
            std::set<uintptr_t> fs;
            for (auto h : base) if (auto f = img.func_of(h)) fs.insert(*f);
            base.assign(fs.begin(), fs.end());
        } else if (y == "site") {
            yields_site = true;
        }
    } else if (k == "string_xref") {
        std::set<uintptr_t> fs;
        for (auto s : img.find_string(a.value("string", "")))
            for (auto ref : img.code_refs(s, 16)) {
                if (a.value("yields", "func") == "site") { fs.insert(ref + off); yields_site = true; }
                else if (auto f = img.func_of(ref)) fs.insert(*f);
            }
        base.assign(fs.begin(), fs.end());
    } else if (k == "rtti_vfunc") {
        for (auto vt : img.vtables(a.value("class", ""))) {
            if (auto fn = mem::read_ptr(vt + sizeof(void*) * a.value("index", 0)); fn && img.in_code(*fn)) base.push_back(*fn);
        }
        std::sort(base.begin(), base.end());
        base.erase(std::unique(base.begin(), base.end()), base.end());
    } else if (k == "target") {
        if (auto f = resolve_one(a.value("name", ""))) base.push_back(*f);
    } else if (k == "rva") {
        if (auto r = hex32(a, "rva")) base.push_back(img.at(*r));
    }
    if (!yields_site) base = apply_hops(img, base, a);
    return base;
}

// Turns a function start into the final address using "site" and "resolve".
std::optional<uintptr_t> apply_site(Image& img, const json& t, uintptr_t func, bool is_site, bool& verified)
{
    verified = false;
    json site = t.value("site", json{ { "kind", "entry" } });
    uintptr_t at = func;
    if (!is_site && site.value("kind", "entry") == "pattern") {
        auto p = scan::Pattern::parse(site.value("pattern", ""));
        auto end = img.func_end(func);
        if (!p || !end) return std::nullopt;
        auto hits = scan::find(*p, std::vector<scan::Range>{ { func, *end } }, 8);
        size_t idx = site.value("index", 0);
        if (idx >= hits.size()) return std::nullopt;
        at = hits[idx] + site.value("offset", 0);
        verified = true;
    } else if (site.contains("verify")) {
        auto p = scan::Pattern::parse(site.value("verify", ""));
        if (!p || !bytes_match(at, *p)) return std::nullopt;
        verified = true;
    }
    // "resolve": {"rip": true} reads the RIP relative operand of the instruction at the site.
    if (t.contains("resolve") && t["resolve"].is_object()) {
        auto& r = t["resolve"];
        if (r.value("rip", false)) {
            auto ins = img.decode(at);
            if (!ins || !ins->mem_target) return std::nullopt;
            at = *ins->mem_target;
        }
        if (r.value("deref", false)) {
            auto p = mem::read_ptr(at);
            if (!p) return std::nullopt;
            at = *p;
        }
        at += r.value("add", 0);
    }
    return at;
}

// Builds looser versions of a broken pattern: displacements and immediates become
// wildcards, then the pattern is shortened.
std::vector<scan::Pattern> relaxed(const scan::Pattern& p)
{
    std::vector<scan::Pattern> out;
    scan::Pattern w = p;
    std::vector<uint8_t> buf(p.size() + 16, 0x90);
    for (size_t i = 0; i < p.size(); i++) buf[i] = p.bytes[i] < 0 ? 0 : (uint8_t)p.bytes[i];
    ZydisDecoder dec;
#if defined(_WIN64)
    ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
#else
    ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
#endif
    for (size_t i = 0; i < p.size();) {
        ZydisDecodedInstruction ins;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, nullptr, buf.data() + i, buf.size() - i, &ins))) break;
        auto wild = [&](size_t off, size_t bits) {
            for (size_t b = 0; b < bits / 8 && i + off + b < w.size(); b++) w.bytes[i + off + b] = -1;
        };
        if (ins.raw.disp.size >= 32) wild(ins.raw.disp.offset, ins.raw.disp.size);
        if (ins.raw.imm[0].size >= 32 || (ins.attributes & ZYDIS_ATTRIB_IS_RELATIVE)) wild(ins.raw.imm[0].offset, ins.raw.imm[0].size);
        i += ins.length;
    }
    if (w.bytes != p.bytes && w.fixed() >= 6) out.push_back(w);
    for (size_t len : { w.size() * 3 / 4, w.size() / 2 }) {
        scan::Pattern s;
        s.bytes.assign(w.bytes.begin(), w.bytes.begin() + len);
        while (!s.bytes.empty() && s.bytes.back() < 0) s.bytes.pop_back();
        if (s.fixed() >= 8) out.push_back(s);
    }
    return out;
}

Target resolve_code(const json& t)
{
    Target r;
    r.name = t.value("name", "");
    r.section = "targets";
    r.module = t.value("module", "");
    if (t.contains("seen")) {
        r.seen = hex32(t["seen"], "site");
        if (!r.seen) r.seen = hex32(t["seen"], "func");
    }
    // Set when the user picked the saved match: the anchors that found it then.
    json approved;
    if (r.seen && t["seen"].contains("approved") && t["seen"]["approved"].is_array()) approved = t["seen"]["approved"];
    auto img = image_for(r.module);
    if (!img) {
        r.reason = std::format("module {} is not loaded", r.module.empty() ? "exe" : r.module);
        return r;
    }

    std::map<uintptr_t, Candidate> cands;
    const auto& anchors = t["anchors"];
    std::optional<uintptr_t> first_pick;
    std::string first_via;

    // One piece of evidence is one vote. A pattern listed twice, or one that matches
    // both as written and loosened, counts once.
    std::map<uintptr_t, std::set<std::string>> votes, exact;
    std::set<uintptr_t> confirmed;  // the pattern found it as written and loosened
    auto evidence = [](const json& a) {
        std::string k = a.value("kind", "");
        if (k == "aob" || k == "sig")
            if (auto p = scan::Pattern::parse(a.value("pattern", ""))) return p->str();
        return a.dump();
    };
    auto vote = [&](uintptr_t at, const std::string& src, const std::string& key, bool verified) -> Candidate& {
        auto& c = cands[at];
        c.address = at;
        c.rva = img->rva(at);
        if (std::find(c.sources.begin(), c.sources.end(), src) == c.sources.end()) c.sources.push_back(src);
        votes[at].insert(key);
        c.votes = (int)votes[at].size();
        c.verified = c.verified || verified;
        return c;
    };

    auto run_all = [&](bool stop_at_seen) {
        for (size_t i = 0; i < anchors.size(); i++) {
            const json& a = anchors[i];
            bool is_site = false;
            std::vector<uintptr_t> hits;
            try {
                hits = run_anchor(*img, a, is_site);
            } catch (const std::exception& e) {
                log::warn("Targets", "{}: anchor {} failed: {}", r.name, i, e.what());
            }
            std::string src = std::format("{}#{}", a.value("kind", "?"), i);
            std::vector<uintptr_t> finals;
            for (auto h : hits) {
                bool verified = false;
                if (auto f = apply_site(*img, t, h, is_site, verified)) {
                    vote(*f, src, evidence(a), verified);
                    exact[*f].insert(evidence(a));
                    finals.push_back(*f);
                }
            }
            std::sort(finals.begin(), finals.end());
            finals.erase(std::unique(finals.begin(), finals.end()), finals.end());
            if (!first_pick && finals.size() == 1) {
                first_pick = finals[0];
                first_via = src;
                if (stop_at_seen && (!r.seen || img->rva(finals[0]) == *r.seen)) return;
            }
        }
    };
    run_all(true);

    if (first_pick && (!r.seen || img->rva(*first_pick) == *r.seen)) {
        r.status = Status::Ok;
        r.address = *first_pick;
        r.rva = img->rva(*first_pick);
        r.via = first_via;
        if (!approved.is_null()) r.extra["approved"] = approved;
        return r;
    }

    // Something moved or nothing hit. run_all only stops early on a match with
    // "seen", so every anchor has voted by now.
    // Loosen broken patterns.
    for (size_t i = 0; i < anchors.size(); i++) {
        const json& a = anchors[i];
        std::string k = a.value("kind", "");
        if (k != "aob" && k != "sig") continue;
        auto p = scan::Pattern::parse(a.value("pattern", ""));
        if (!p) continue;
        for (auto& rp : relaxed(*p)) {
            json loose = a;
            loose["pattern"] = rp.str();
            bool is_site = false;
            size_t raw = 0;
            std::vector<uintptr_t> hits;
            try {
                hits = run_anchor(*img, loose, is_site, &raw);  // same offset, yields and hops
            } catch (const std::exception& e) {
                log::warn("Targets", "{}: anchor {} failed: {}", r.name, i, e.what());
            }
            if (!raw || raw > 4) continue;
            for (auto h : hits) {
                bool verified = false;
                if (auto f = apply_site(*img, t, h, is_site, verified)) {
                    auto& c = vote(*f, std::format("relaxed {}#{} ({} bytes)", k, i, rp.fixed()), evidence(a), verified);
                    if (exact[*f].count(evidence(a))) confirmed.insert(*f);
                    if (raw == 1) c.note = "only match of the loosened pattern";
                }
            }
            break;
        }
    }

    // The user's choice stands while one of its anchors still finds it there. Once
    // none does, ask again instead of healing to something they did not pick.
    bool choice_gone = false;
    if (!approved.is_null() && !cands.empty()) {
        for (auto& [addr, c] : cands) {
            if (c.rva != *r.seen || std::none_of(c.sources.begin(), c.sources.end(), [&](const std::string& s) {
                    return std::find(approved.begin(), approved.end(), s) != approved.end();
                })) continue;
            r.status = Status::Ok;
            r.address = c.address;
            r.rva = c.rva;
            r.via = "approved by you";
            r.extra["approved"] = approved;
            return r;
        }
        choice_gone = true;
    }

    for (auto& [addr, c] : cands) {
        bool near_seen = r.seen && std::llabs((long long)c.rva - (long long)*r.seen) < (long long)(img->module().size / 20);
        c.strong = c.votes >= 2 || (cands.size() == 1 && (c.verified || confirmed.count(addr) || (near_seen && !c.note.empty())));
        r.candidates.push_back(c);
    }
    std::sort(r.candidates.begin(), r.candidates.end(), [](auto& a, auto& b) {
        if (a.strong != b.strong) return a.strong;
        if (a.votes != b.votes) return a.votes > b.votes;
        return a.verified && !b.verified;
    });
    if (r.candidates.size() > 8) r.candidates.resize(8);

    int strong = (int)std::count_if(r.candidates.begin(), r.candidates.end(), [](auto& c) { return c.strong; });
    if (r.candidates.empty()) {
        r.status = Status::Broken;
        r.reason = "no anchor found a match";
    } else if (choice_gone) {
        r.status = Status::Pending;
        r.reason = "the match you approved is no longer there, pick again";
    } else if (strong == 1 && g_policy == Policy::Auto) {
        auto& c = r.candidates.front();
        r.status = Status::Healed;
        r.address = c.address;
        r.rva = c.rva;
        r.via = c.sources.empty() ? "" : c.sources.front();
        r.reason = r.seen ? std::format("moved from {} to {}", util::hex(*r.seen), util::hex(c.rva)) : "found by a backup anchor";
        g_unsaved = true;
    } else {
        r.status = Status::Pending;
        r.reason = strong == 1 ? "a fix was found, waiting for you to approve it (repair policy is ask)"
                   : strong > 1 ? "several possible fixes, pick one" : "only weak matches, pick one or update the signature";
    }
    return r;
}

Target resolve_rva(const std::string& name, const json& e)
{
    Target r;
    r.name = name;
    r.section = "rvas";
    r.module = e.value("module", "");
    r.extra = e;
    auto m = scan::module(r.module);
    auto rva = hex32(e, "rva");
    r.seen = rva;
    if (!m) { r.reason = std::format("module {} is not loaded", r.module.empty() ? "exe" : r.module); return r; }
    if (!rva) { r.reason = "rva is missing or not a hex number"; return r; }
    // An RVA can also follow another target: {"from":"Player.Update","rva":"0x10"}.
    uintptr_t base = m->base;
    if (e.contains("from")) {
        auto f = resolve_one(e.value("from", ""));
        if (!f) { r.reason = "the target it follows is broken"; return r; }
        base = *f;
    }
    r.address = base + *rva;
    r.rva = (uint32_t)(r.address - m->base);
    if (!mem::readable(r.address, 1)) { r.reason = "address is not readable"; r.address = 0; return r; }
    r.status = Status::Ok;
    r.via = "rva";
    return r;
}

// A field of the wrong type in one entry breaks that target, not the whole start up.
template <class F> Target contained(const std::string& name, const char* section, F&& resolve)
{
    try {
        return resolve();
    } catch (const std::exception& e) {
        Target r;
        r.name = name;
        r.section = section;
        r.reason = std::format("the entry is not valid: {}", e.what());
        return r;
    }
}

std::optional<uintptr_t> resolve_one(const std::string& name)
{
    if (auto it = g_targets.find(name); it != g_targets.end())
        return (it->second.status == Status::Ok || it->second.status == Status::Healed) ? std::optional(it->second.address) : std::nullopt;
    if (g_busy.count(name)) return std::nullopt;
    g_busy.insert(name);
    std::optional<uintptr_t> out;
    if (g_doc.contains("targets")) {
        for (auto& t : g_doc["targets"]) {
            if (t.value("name", "") != name) continue;
            Target r = contained(name, "targets", [&] { return resolve_code(t); });
            g_targets[name] = r;
            if (r.status == Status::Ok || r.status == Status::Healed) out = r.address;
            break;
        }
    }
    g_busy.erase(name);
    return out;
}

void log_result(const Target& t)
{
    switch (t.status) {
    case Status::Ok: log::debug("Targets", "{} ok at {} via {}", t.name, util::hex(t.rva), t.via); break;
    case Status::Healed: log::warn("Targets", "{} healed: {} (via {})", t.name, t.reason, t.via); break;
    case Status::Pending: log::warn("Targets", "{} needs you: {}", t.name, t.reason); break;
    case Status::Broken: log::error("Targets", "{} is broken: {}", t.name, t.reason); break;
    }
}

}

const char* status_name(Status s)
{
    switch (s) {
    case Status::Ok: return "ok";
    case Status::Healed: return "healed";
    case Status::Pending: return "pending";
    case Status::Broken: return "broken";
    }
    return "broken";
}

void load()
{
    std::lock_guard lock(g_mutex);
    json defaults = json::object();
    auto& m = detail::mod();
    if (m.game >= 0) {
        if (auto res = detail::resource(std::format("GAME_OFFSETS_{}", m.game))) {
            if (auto d = files::parse_relaxed(*res); d && d->is_object()) defaults = *d;
            else log::error("Targets", "The built-in offsets do not parse. Rebuild the mod.");
        }
    }
    std::vector<std::string> ignored;
    defaults = clean(defaults, ignored);

    if (detail::player()) {
        // Exported menu: the offsets it was made with are packed in the DLL. They still heal in memory.
        json packed = detail::pack_section("offsets");
        if (packed.is_object()) defaults = merge(defaults, clean(packed, ignored));
        g_doc = defaults;
        g_policy = Policy::Auto;
        if (g_doc.contains("structs")) symbols::load_from(g_doc["structs"]);
        return;
    }

    auto path = paths::file(kFile);
    auto loaded = files::load_json(path);
    json over = json::object();
    if (loaded.doc.is_object()) {
        std::vector<std::string> problems;
        over = clean(loaded.doc, problems);
        if (!problems.empty()) {
            for (auto& p : problems) log::warn("Targets", "mod_offsets.json: {}", p);
            files::rewrite_clean(path, merge(defaults, over));
        }
        log::info("Targets", "Using mod_offsets.json ({} overrides)", over.size());
    } else {
        log::info("Targets", "No mod_offsets.json, using the built-in offsets");
    }
    g_doc = merge(defaults, over);
    g_policy = settings::get().repair_policy == "ask" ? Policy::Ask : Policy::Auto;
    if (g_doc.contains("structs")) symbols::load_from(g_doc["structs"]);
}

void resolve_all()
{
    std::lock_guard lock(g_mutex);
    g_targets.clear();
    g_images.clear();
    g_in_resolve_all = true;
    if (g_doc.contains("targets"))
        for (auto& t : g_doc["targets"]) resolve_one(t.value("name", ""));
    if (g_doc.contains("rvas"))
        for (auto& [name, e] : g_doc["rvas"].items()) g_targets[name] = contained(name, "rvas", [&] { return resolve_rva(name, e); });
    for (auto* e : engines::all()) {
        try {
            e->resolve_bindings();
        } catch (const std::exception& ex) {
            log::error("Targets", "{} bindings failed: {}", e->label(), ex.what());
        }
    }
    g_in_resolve_all = false;

    int ok = 0, healed = 0, pending = 0, broken = 0;
    for (auto& [n, t] : g_targets) {
        log_result(t);
        ok += t.status == Status::Ok;
        healed += t.status == Status::Healed;
        pending += t.status == Status::Pending;
        broken += t.status == Status::Broken;
    }
    log::info("Targets", "{} ok, {} healed, {} need you, {} broken", ok, healed, pending, broken);
    if (healed + pending + broken > 0) {
        dump(healed ? "auto repair" : "broken offsets");
        if (healed)
            log::warn("Targets", "Repairs are live for this session only. Press Save in the dashboard to keep them in mod_offsets.json.");
    }
    bump();
}

bool rescan(const std::string& name)
{
    std::lock_guard lock(g_mutex);
    g_images.clear();
    if (name.empty()) {
        resolve_all();
        return true;
    }
    g_targets.erase(name);
    if (g_doc.contains("rvas") && g_doc["rvas"].contains(name)) {
        g_targets[name] = contained(name, "rvas", [&] { return resolve_rva(name, g_doc["rvas"][name]); });
    } else if (!resolve_one(name) && !g_targets.count(name)) {
        for (auto* e : engines::all()) e->resolve_bindings();
    }
    if (auto it = g_targets.find(name); it != g_targets.end()) log_result(it->second);
    bump();
    return g_targets.count(name) > 0;
}

std::optional<Target> get(const std::string& name)
{
    std::lock_guard lock(g_mutex);
    auto it = g_targets.find(name);
    if (it == g_targets.end()) return std::nullopt;
    return it->second;
}

uintptr_t address(const std::string& name)
{
    std::lock_guard lock(g_mutex);
    auto it = g_targets.find(name);
    if (it == g_targets.end()) return 0;
    return (it->second.status == Status::Ok || it->second.status == Status::Healed) ? it->second.address : 0;
}

std::vector<Target> list()
{
    std::lock_guard lock(g_mutex);
    std::vector<Target> out;
    for (auto& [n, t] : g_targets) out.push_back(t);
    return out;
}

bool approve(const std::string& name, uint32_t rva, int index)
{
    std::lock_guard lock(g_mutex);
    auto it = g_targets.find(name);
    if (it == g_targets.end()) return false;
    auto& t = it->second;
    for (size_t i = 0; i < t.candidates.size(); i++) {
        auto& c = t.candidates[i];
        bool named = !c.entry.is_null();  // engine bindings have no address, only a corrected entry
        if (index >= 0 ? (int)i != index : (named || c.rva != rva)) continue;
        t.status = Status::Healed;
        t.via = "approved by you";
        if (named) {
            t.extra["entry"] = c.entry;
            // Into the loaded file too, so a rescan finds it and Save keeps it.
            json* at = &g_doc[t.section];
            if (at->contains("bindings") && (*at)["bindings"].contains(name)) at = &(*at)["bindings"];
            (*at)[name] = c.entry;
            t.reason = c.note.empty() ? "you picked this match" : c.note;
            log::info("Targets", "{}: you approved {}", name, c.note.empty() ? "the match" : c.note);
        } else {
            t.address = c.address;
            t.rva = c.rva;
            t.extra["approved"] = c.sources;
            t.reason = std::format("you picked {}", util::hex(c.rva));
            log::info("Targets", "{} set to {} by the user", name, util::hex(c.rva));
        }
        g_unsaved = true;
        bump();
        return true;
    }
    return false;
}

bool pin(const std::string& section, const std::string& name, const json& entry)
{
    std::lock_guard lock(g_mutex);
    if (name.empty() || name.size() > 120 || !entry.is_object()) return false;
    // Only the sections the runtime reads, so a pin can never write junk keys.
    static const std::set<std::string> kSections = { "targets", "rvas", "unity", "dotnet", "unreal.bindings" };
    if (!kSections.count(section)) return false;
    if (section == "targets") {
        json t = entry;
        t["name"] = name;
        std::string why;
        if (!valid_target(t, why)) return false;
        g_doc = merge(g_doc, json{ { "targets", json::array({ t }) } });
    } else {
        // "unreal.bindings" pins into a nested object.
        json* at = &g_doc;
        for (auto& part : util::split(section, '.')) {
            if (!(*at)[part].is_object()) (*at)[part] = json::object();
            at = &(*at)[part];
        }
        (*at)[name] = entry;
    }
    g_unsaved = true;
    log::info("Targets", "Pinned {}.{} (not saved yet)", section, name);
    rescan(name);
    return true;
}

Policy policy() { return g_policy; }

void set_policy(Policy p)
{
    g_policy = p;
    auto s = settings::get();
    s.repair_policy = p == Policy::Ask ? "ask" : "auto";
    settings::update(s);
    bump();
}

json document()
{
    std::lock_guard lock(g_mutex);
    json doc = g_doc;
    doc["version"] = 2;
    if (auto* g = current_game()) doc["game"] = g->id;
    doc["game_build"] = detail::game_build();
    std::string build = detail::game_build();
    if (doc.contains("targets")) {
        for (auto& t : doc["targets"]) {
            auto it = g_targets.find(t.value("name", ""));
            if (it == g_targets.end()) continue;
            auto& r = it->second;
            if (r.status != Status::Ok && r.status != Status::Healed) continue;
            t["seen"] = json{ { "build", build }, { "site", util::hex(r.rva) } };
            if (auto img = image_for(r.module); img && r.address)
                if (auto f = img->func_of(r.address)) t["seen"]["func"] = util::hex(img->rva(*f));
            if (r.extra.contains("approved")) t["seen"]["approved"] = r.extra["approved"];
        }
    }
    // Engine bindings keep their own "seen" in extra.
    for (auto& [n, r] : g_targets) {
        if (r.section == "targets" || r.section == "rvas") continue;
        if ((r.status != Status::Ok && r.status != Status::Healed) || !r.extra.contains("entry") || !doc.contains(r.section)) continue;
        json entry = r.extra["entry"];
        if (r.extra.contains("approved"))
            entry["seen"] = json{ { "build", build }, { "site", util::hex(r.rva) }, { "approved", r.extra["approved"] } };
        // Unreal keeps its property bindings one level down.
        json* at = &doc[r.section];
        if (at->contains("bindings") && (*at)["bindings"].contains(n)) at = &(*at)["bindings"];
        (*at)[n] = entry;
    }
    return doc;
}

bool save()
{
    json doc = document();
    auto path = paths::file(kFile);
    bool ok = files::write_atomic(path, doc.dump(2));
    if (ok) {
        files::keep_backup(path);
        std::lock_guard lock(g_mutex);
        g_unsaved = false;
        g_pins = json::object();
        log::info("Targets", "Saved mod_offsets.json");
        bump();
    }
    return ok;
}

std::filesystem::path dump(const std::string& why)
{
    if (detail::player()) return {};  // players get no offset dumps in their game folder
    json doc;
    json info;
    {
        std::lock_guard lock(g_mutex);
        doc = document();
        info["reason"] = why;
        info["created"] = util::now_iso();
        info["exe"] = paths::exe_name();
        info["build"] = detail::game_build();
        json mods = json::array();
        for (auto& m : scan::modules())
            mods.push_back({ { "name", m.name }, { "base", util::hex(m.base) }, { "size", util::hex(m.size) } });
        info["modules"] = mods;
        json ts = json::array();
        for (auto& [n, t] : g_targets) {
            json row = { { "name", n }, { "section", t.section }, { "status", status_name(t.status) }, { "reason", t.reason } };
            if (t.seen) row["seen"] = util::hex(*t.seen);
            if (t.address) row["rva"] = util::hex(t.rva);
            json cs = json::array();
            for (auto& c : t.candidates)
                cs.push_back({ { "rva", util::hex(c.rva) }, { "votes", c.votes }, { "strong", c.strong }, { "verified", c.verified }, { "sources", c.sources }, { "note", c.note } });
            if (!cs.empty()) row["candidates"] = cs;
            ts.push_back(row);
        }
        info["targets"] = ts;
    }
    json layouts = json::object();
    for (auto* e : engines::all()) {
        try {
            if (auto l = e->layout_dump(); !l.empty()) layouts[e->id()] = l;
        } catch (...) {
        }
    }
    info["layouts"] = layouts;
    doc["_dump"] = info;
    auto path = paths::file("mod_offsets(" + util::now_stamp() + ").json");
    if (files::write_atomic(path, doc.dump(2))) log::info("Targets", "Wrote {}", util::narrow(path.filename().wstring()));
    return path;
}

bool unsaved()
{
    std::lock_guard lock(g_mutex);
    return g_unsaved;
}

uint64_t revision() { return g_rev.load(); }

// ---------- entries that came with a shared menu ----------

namespace {
// The entries of one section, by name. Unreal keeps its property bindings one level down.
void take_out(json& doc, const json& entries)
{
    for (auto& [section, v] : entries.items()) {
        if (!doc.contains(section)) continue;
        if (section == "targets") {
            json& list = doc[section];
            for (auto& t : v)
                for (size_t i = list.size(); i--;)
                    if (list[i].value("name", "") == t.value("name", "")) list.erase(i);
            continue;
        }
        for (auto& [name, e] : v.items()) {
            if (section == "unreal" && name == "bindings") {
                if (doc[section].contains(name))
                    for (auto& [n, b] : e.items()) doc[section][name].erase(n);
            } else {
                doc[section].erase(name);
            }
        }
    }
}

void put_in(json& doc, const json& entries, const json& merged)
{
    for (auto& [section, v] : entries.items()) {
        if (section == "targets") {
            if (!doc.contains(section)) doc[section] = json::array();
            for (auto& t : v) doc[section].push_back(t);
            continue;
        }
        for (auto& [name, e] : v.items()) {
            // merge() replaces "bindings" as a whole on load, so the file needs all of them.
            doc[section][name] = section == "unreal" && name == "bindings" ? merged[section][name] : e;
        }
    }
}

json read_offsets_file(const std::filesystem::path& path)
{
    auto text = files::read(path);
    if (!text) return json{ { "version", 2 } };
    auto doc = files::parse_relaxed(*text);
    if (!doc || !doc->is_object()) throw std::runtime_error("mod_offsets.json cannot be read. Fix or delete it, then try again.");
    return *doc;
}
}

Target resolve_def(const std::string& section, const std::string& name, const json& def)
{
    std::lock_guard lock(g_mutex);
    json t = def;
    t["name"] = name;
    Target r;
    std::string why;
    if (!valid_target(t, why)) {
        r.name = name;
        r.section = section;
        r.reason = why;
    } else {
        r = contained(name, "targets", [&] { return resolve_code(t); });
        r.section = section;
        // Kept while pending too, so an approval has something to be saved into.
        json entry = def;
        if (r.status == Status::Ok || r.status == Status::Healed)
            entry["seen"] = json{ { "build", detail::game_build() }, { "site", util::hex(r.rva) } };
        if (r.extra.contains("approved")) entry["seen"]["approved"] = r.extra["approved"];
        r.extra["entry"] = entry;
    }
    g_targets[name] = r;
    if (r.status == Status::Healed) g_unsaved = true;
    if (!g_in_resolve_all) log_result(r);
    bump();
    return r;
}

void report(const Target& t)
{
    std::lock_guard lock(g_mutex);
    g_targets[t.name] = t;
    if (t.status == Status::Healed) g_unsaved = true;
    if (!g_in_resolve_all) log_result(t);
    bump();
}

json section(const std::string& name)
{
    std::lock_guard lock(g_mutex);
    return g_doc.contains(name) ? g_doc[name] : json::object();
}

}

namespace loathe::detail {

bool valid_offset_target(const json& entry, std::string& why) { return targets::valid_target(entry, why); }

void add_offsets(const json& entries)
{
    using namespace targets;
    if (entries.empty()) return;
    std::lock_guard lock(g_mutex);
    const auto path = paths::file(kFile);
    json merged = g_doc;
    if (entries.contains("targets"))
        for (auto& t : entries["targets"]) merged["targets"].push_back(t);
    for (auto& [section, v] : entries.items()) {
        if (section == "targets") continue;
        for (auto& [name, e] : v.items()) {
            if (section == "unreal" && name == "bindings")
                for (auto& [n, b] : e.items()) merged[section][name][n] = b;
            else
                merged[section][name] = e;
        }
    }
    json file = read_offsets_file(path);
    put_in(file, entries, merged);
    if (!files::write_atomic(path, file.dump(2))) throw std::runtime_error("Could not save the offsets. Check folder permissions. Nothing was changed.");
    g_doc = std::move(merged);

    // Resolved like any other entry, so one that a game update moved is repaired.
    if (entries.contains("targets"))
        for (auto& t : entries["targets"]) {
            const std::string name = t.value("name", "");
            g_targets.erase(name);
            resolve_one(name);
        }
    if (entries.contains("rvas"))
        for (auto& [name, e] : entries["rvas"].items()) g_targets[name] = contained(name, "rvas", [&] { return resolve_rva(name, g_doc["rvas"][name]); });
    if (entries.contains("unity") || entries.contains("dotnet") || entries.contains("unreal") || entries.contains("godot"))
        for (auto* e : engines::all()) {
            try {
                e->resolve_bindings();
            } catch (const std::exception& ex) {
                log::warn("Targets", "{} bindings failed: {}", e->label(), ex.what());
            }
        }
    bump();
}

void remove_offsets(const json& entries)
{
    using namespace targets;
    if (entries.empty()) return;
    std::lock_guard lock(g_mutex);
    const auto path = paths::file(kFile);
    json file = read_offsets_file(path);
    take_out(file, entries);
    if (!files::write_atomic(path, file.dump(2))) throw std::runtime_error("Could not save the offsets. Check folder permissions.");
    take_out(g_doc, entries);
    if (entries.contains("targets"))
        for (auto& t : entries["targets"]) g_targets.erase(t.value("name", ""));
    for (auto& [section, v] : entries.items()) {
        if (section == "targets") continue;
        for (auto& [name, e] : v.items()) {
            if (section == "unreal" && name == "bindings")
                for (auto& [n, b] : e.items()) g_targets.erase(n);
            else
                g_targets.erase(name);
        }
    }
    bump();
}

}
