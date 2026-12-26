#pragma once
// Where an Unreal build keeps its reflection data: one known layout per engine
// family, and code that measures the layout in the running game. Measuring starts
// from types every game has (Class, Guid, Color), so it also works for versions and
// studio changes that no table lists. The approach, and the table shapes in kShapes,
// come from Dumper-7 (https://github.com/Encryqed/Dumper-7). The code is Seer's own.
#include "engines/common.hpp"

#include <windows.h>

#include <array>
#include <bit>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace loathe::engines {

constexpr size_t P = sizeof(void*);

enum class Names { Pool, Chunked, Array };      // FNamePool (4.23+), TNameEntryArray (4.x), UE3 TArray
enum class Objects { Chunked, Flat, Array };    // FChunkedFixedUObjectArray, TUObjectArray, UE3 TArray
enum class Props { FField, UProperty };         // 4.25+ FProperty, older UProperty

struct Layout
{
    std::string name = "ue5";
    Names names = Names::Pool;
    Objects objects = Objects::Chunked;
    Props props = Props::FField;
    // UObject
    int64_t index = 0x0C, cls = 0x10, oname = 0x18, outer = 0x20;
    // Object array
    int64_t objobjects = 0x10, item_size = 0x18, chunk = 64 * 1024;
    int64_t item_object = 0;  // the object pointer inside one item, 8 since UE5.7
    int64_t arr_data = 0, arr_max = 2 * P, arr_num = 2 * P + 4;  // inside ObjObjects, chunked tables only
    // Names
    int64_t pool_blocks = 0x10, name_stride = 2, entry_name = 0x10, names_chunk = 16384;
    int64_t pool_text = 2, pool_shift = 6;  // case-preserving builds put a 4 byte id before the header
    int64_t name_number = 4, name_size = 8; // -1 when numbers are part of the name entry
    // UStruct / UField
    int64_t super = 0x40, children = 0x48, child_props = 0x50, props_size = 0x58, field_next = 0x28;
    // FField
    int64_t ff_class = 0x08, ff_next = 0x20, ff_name = 0x28, ffc_name = 0;
    // Property
    int64_t array_dim = 0x38, elem_size = 0x3C, offset = 0x4C, bool_bytes = 0x78, obj_class = 0x78;
    int64_t property_flags = 0x40;
    int64_t array_inner = -1, map_key = -1, set_element = -1;  // -1: same place as obj_class
    int64_t func_flags = -1, enum_names = -1;
    bool enum_split = false;  // names and values in two arrays, UE5.6+
    int64_t enum_value = 8;   // bytes of one value, 1 before UE4.15
    int64_t process_event = -1;  // vtable index, -1 means invoke is off
    // Only dumps read these. -1: not found.
    int64_t func = -1, num_parms = -1, parms_size = -1, return_offset = -1;  // UFunction
    int64_t default_object = -1, cast_flags = -1, min_align = -1;           // UClass, UStruct
};

inline Layout layout_for(const std::string& id)
{
    Layout l;
    l.name = id;
    if (id == "ue3") {
        l.names = Names::Array;
        l.objects = Objects::Array;
        l.props = Props::UProperty;
        if (P == 4) l.index = 0x04, l.outer = 0x28, l.oname = 0x2C, l.cls = 0x34, l.entry_name = 0x10;
        // Packed to 4 bytes. Index and entry text were read in A Hat in Time, the rest is measured.
        else l.index = 0x38, l.outer = 0x40, l.oname = 0x48, l.cls = 0x50, l.entry_name = 0x14;
        l.field_next = P == 4 ? 0x3C : 0x60;
        l.super = P == 4 ? 0x44 : 0x70;
        l.children = P == 4 ? 0x48 : 0x78;
        l.props_size = P == 4 ? 0x4C : 0x80;
        l.array_dim = P == 4 ? 0x40 : 0x68;
        l.elem_size = l.array_dim + 4;
        l.offset = P == 4 ? 0x60 : 0x90;
        l.bool_bytes = -1;  // the mask's place differs between builds: measured
    } else if (id == "ue4.13") {
        l = layout_for("ue4");
        l.name = id;
        l.objects = Objects::Flat;
    } else if (id == "ue4" || id == "ue4.20") {  // 4.20 to 4.22
        l.names = Names::Chunked;
        l.props = Props::UProperty;
        l.super = 0x40, l.children = 0x48, l.props_size = 0x50, l.field_next = 0x28;
        l.array_dim = 0x30, l.elem_size = 0x34, l.offset = 0x44, l.bool_bytes = 0x70, l.obj_class = 0x70;
    } else if (id == "ue4.23") {  // 4.23 and 4.24
        l.props = Props::UProperty;
        l.super = 0x40, l.children = 0x48, l.props_size = 0x50, l.field_next = 0x28;
        l.array_dim = 0x30, l.elem_size = 0x34, l.offset = 0x44, l.bool_bytes = 0x70, l.obj_class = 0x70;
    } else if (id == "ue4.25" || id == "ue4.26" || id == "ue4.27") {
        l.super = 0x40, l.children = 0x48, l.child_props = 0x50, l.props_size = 0x58;
        l.ff_class = 0x08, l.ff_next = 0x20, l.ff_name = 0x28;
        l.array_dim = 0x38, l.elem_size = 0x3C, l.offset = 0x4C;
    } else if (id == "ue5.3" || id == "ue5.7" || id == "ue5.8") {  // each up to the next one
        l.ff_next = 0x18, l.ff_name = 0x20;
        l.array_dim = 0x30, l.elem_size = 0x34, l.offset = 0x44, l.bool_bytes = 0x70, l.obj_class = 0x70, l.array_inner = 0x78;
        if (id != "ue5.3") l.item_object = 8;
        if (id == "ue5.8") l.objobjects = 0, l.arr_num = 0x08, l.arr_max = 0x0C, l.ffc_name = P;
    }
    l.property_flags = id == "ue3" ? -1 : l.elem_size + 4;
    return l;
}

// Every offset and table number under the name mod_offsets.json and the dumps use.
struct Key { const char* key; int64_t* v; };
inline std::vector<Key> layout_keys(Layout& l)
{
    return {
        { "UObject.Index", &l.index }, { "UObject.Class", &l.cls }, { "UObject.Name", &l.oname }, { "UObject.Outer", &l.outer },
        { "FUObjectArray.ObjObjects", &l.objobjects }, { "FUObjectArray.Objects", &l.arr_data }, { "FUObjectArray.Max", &l.arr_max }, { "FUObjectArray.Num", &l.arr_num },
        { "FUObjectItem.Size", &l.item_size }, { "FUObjectItem.Object", &l.item_object }, { "FUObjectArray.ChunkSize", &l.chunk },
        { "FName.Size", &l.name_size }, { "FName.Number", &l.name_number },
        { "FNamePool.Blocks", &l.pool_blocks }, { "FNamePool.Stride", &l.name_stride }, { "FNamePool.Text", &l.pool_text }, { "FNamePool.LengthShift", &l.pool_shift },
        { "FNameEntry.Name", &l.entry_name }, { "TNameEntryArray.ChunkSize", &l.names_chunk },
        { "UStruct.SuperStruct", &l.super }, { "UStruct.Children", &l.children }, { "UStruct.ChildProperties", &l.child_props },
        { "UStruct.PropertiesSize", &l.props_size }, { "UStruct.MinAlignment", &l.min_align }, { "UField.Next", &l.field_next },
        { "FField.Class", &l.ff_class }, { "FField.Next", &l.ff_next }, { "FField.Name", &l.ff_name }, { "FFieldClass.Name", &l.ffc_name },
        { "Property.PropertyFlags", &l.property_flags }, { "Property.ArrayDim", &l.array_dim }, { "Property.ElementSize", &l.elem_size }, { "Property.Offset", &l.offset },
        { "BoolProperty.FieldSize", &l.bool_bytes }, { "ObjectProperty.PropertyClass", &l.obj_class }, { "ArrayProperty.Inner", &l.array_inner },
        { "MapProperty.KeyProp", &l.map_key }, { "SetProperty.ElementProp", &l.set_element }, { "UEnum.Names", &l.enum_names }, { "UEnum.ValueSize", &l.enum_value },
        { "UFunction.FunctionFlags", &l.func_flags }, { "UFunction.Func", &l.func }, { "UFunction.NumParms", &l.num_parms },
        { "UFunction.ParmsSize", &l.parms_size }, { "UFunction.ReturnValueOffset", &l.return_offset },
        { "UClass.ClassDefaultObject", &l.default_object }, { "UClass.ClassCastFlags", &l.cast_flags },
        { "UObject.ProcessEvent", &l.process_event },
    };
}

inline void apply_overrides(Layout& l, const json& o)
{
    if (!o.is_object()) return;
    for (auto& m : layout_keys(l)) *m.v = jnum(o, m.key, *m.v);
}

// ---- object table -----------------------------------------------------------

struct Shape { int64_t objobjects, data, max, num, max_chunks, num_chunks; };

// FChunkedFixedUObjectArray. Studios and newer engines reorder its fields.
inline constexpr Shape kShapes[] = {
    { 0x10, 0x00, 2 * P, 2 * P + 4, 2 * P + 8, 2 * P + 12 },  // 4.20 to 5.7
    { 0x00, 0x00, 0x0C, 0x08, 0x14, 0x10 },                   // 5.8
    { 0x00, 0x10, 0x00, 0x04, 0x08, 0x0C },
    { 0x00, 0x18, 0x10, 0x00, 0x14, 0x20 },
    { 0x00, 0x18, 0x00, 0x14, 0x10, 0x04 },
    { 0x00, 0x10, 0x20, 0x24, 0x04, 0x08 },
};

// Finds the item size and the object pointer inside an item. Every object stores its
// own index, so the right pair is the one where item i leads to an object holding i.
inline bool fit_items(Layout& l, uintptr_t items, bool any_index)
{
    if (!items) return false;
    auto fits = [&](int64_t size, int64_t at, int64_t index) {
        for (int i : { 1, 3, 7, 15, 31 }) {
            const uintptr_t o = ptr_at(items + i * size + at);
            if (!o || val_at<int32_t>(o + index, -1) != i) return false;
        }
        return true;
    };
    std::vector<int64_t> indices{ l.index };
    if (any_index)
        for (int64_t i = P; i <= 0x38; i += 4)
            if (i != l.index) indices.push_back(i);
    for (int64_t index : indices)
        for (int64_t size : { 0x18, 0x10, 0x14, 0x0C, 0x20, 0x28, 0x30 })
            for (int64_t at = 0; at + int64_t(P) <= size && at <= 0x10; at += P)
                if (fits(size, at, index)) {
                    l.item_size = size, l.item_object = at, l.index = index;
                    return true;
                }
    return false;
}

// Checks whether base is the object table, in any known shape, and adapts the layout.
inline bool fit_objects(Layout& l, uintptr_t base)
{
    std::array<int32_t, 16> head;  // one read: this runs on every slot of the game's data
    if (!mem::read(base, head.data(), sizeof head)) return false;
    auto num32 = [&](int64_t at) { return head[at / 4]; };
    auto sane = [](int32_t num, int32_t max) { return num > 100 && num <= max && max <= 10'000'000; };
    for (const Shape& s : kShapes) {
        const bool usual = &s == kShapes;
        if (!usual && P == 4) break;
        const int32_t num = num32(s.objobjects + s.num), max = num32(s.objobjects + s.max);
        if (!sane(num, max)) continue;
        const int32_t chunks = num32(s.objobjects + s.num_chunks), max_chunks = num32(s.objobjects + s.max_chunks);
        const int32_t per = max_chunks > 0 && max % max_chunks == 0 ? max / max_chunks : 0;
        // Four numbers that agree with each other are not a coincidence.
        const bool agree = per >= 0x400 && per <= 0x100000 && per % 16 == 0 && chunks > 0 && chunks <= max_chunks &&
                           (chunks == num / per + 1 || chunks == (num + per - 1) / per);
        if (!usual && !agree) continue;
        Layout fit = l;
        fit.objects = Objects::Chunked;
        fit.objobjects = s.objobjects, fit.arr_data = s.data, fit.arr_max = s.max, fit.arr_num = s.num;
        fit.chunk = agree ? per : 64 * 1024;
        if (!fit_items(fit, ptr_at(ptr_at(base + s.objobjects + s.data)), agree)) continue;
        l = fit;
        return true;
    }
    if (sane(num32(0x10 + P + 4), num32(0x10 + P))) {  // one flat array, up to 4.19
        Layout fit = l;
        fit.objects = Objects::Flat;
        fit.objobjects = 0x10;
        if (fit_items(fit, ptr_at(base + 0x10), false)) {
            l = fit;
            return true;
        }
    }
    return false;
}

// ---- names --------------------------------------------------------------------

// Reads the shape of the name pool from its first entry, which is always "None".
inline bool fit_pool(Layout& l, uintptr_t base)
{
    const uintptr_t first = ptr_at(base + l.pool_blocks);
    if (!first) return false;
    for (int64_t text : { 2, 6 }) {
        if (mem::read_cstr(first + text, 4) != "None") continue;
        const auto header = val_at<uint16_t>(first + text - 2);
        if (header < 4) return false;
        const int shift = std::bit_width(header) - 3;  // the length 4 is the top of the header
        if (header >> shift != 4 || shift < 1) return false;
        l.pool_text = text, l.pool_shift = shift, l.name_stride = text == 2 ? 2 : 4;
        return true;
    }
    return false;
}

// ---- functions ------------------------------------------------------------------

inline bool executable(uintptr_t at)
{
    MEMORY_BASIC_INFORMATION m{};
    return at && VirtualQuery(reinterpret_cast<void*>(at), &m, sizeof m) && m.State == MEM_COMMIT && (m.Protect & 0xF0);
}

// UFunction::Func, the native thunk or the script interpreter: the one pointer of a
// function that leads to code in every one of them. -1 unless exactly one place fits.
inline int64_t find_func(const Layout& l, const std::vector<uintptr_t>& functions)
{
    if (functions.size() < 8) return -1;
    int64_t found = -1;
    for (int64_t at = (l.props_size + 8 + P - 1) & ~int64_t(P - 1); at <= 0x180; at += P) {
        size_t bad = 0;
        for (size_t i = 0; i < functions.size() && bad * 100 <= functions.size(); i++)
            bad += !executable(ptr_at(functions[i] + at));
        if (bad * 100 > functions.size()) continue;
        if (found >= 0) return -1;
        found = at;
    }
    return found;
}

// Whether the u32 at `at` behaves as FunctionFlags: never two of public, private and
// protected, one of them on native functions (Blueprint ones can have none), and every
// function without FUNC_Native runs the same code, the script interpreter.
inline bool fits_flags(const Layout& l, const std::vector<uintptr_t>& functions, int64_t at)
{
    size_t native = 0, unclear = 0;
    std::unordered_set<uintptr_t> scripted, thunks;
    for (uintptr_t f : functions) {
        const auto v = val_at<uint32_t>(f + at);
        const int access = std::popcount(v & 0xE0000u);
        if (access > 1) return false;
        if (v & 0x400) native++, unclear += !access, thunks.insert(ptr_at(f + l.func));
        else scripted.insert(ptr_at(f + l.func));
    }
    return native >= 4 && unclear * 20 <= native && scripted.size() <= 1 &&
           (scripted.empty() || !thunks.contains(*scripted.begin()));
}

// For games without the known PlayerController functions. Needs l.func.
inline int64_t find_func_flags(const Layout& l, const std::vector<uintptr_t>& functions)
{
    if (l.func < 0 || functions.size() < 8) return -1;
    int64_t found = -1;
    for (int64_t at = l.props_size + 4; at <= 0x180; at += 4) {
        // Func itself splits functions the same way, being one address for script and others for native ones.
        if ((at >= l.func && at < l.func + int64_t(P)) || !fits_flags(l, functions, at)) continue;
        if (found >= 0) return -1;
        found = at;
    }
    return found;
}

// ---- reflection -----------------------------------------------------------------

// Fills in every offset below the object and name tables. Returns what could not be
// found, or an empty string. The layout only changes on success, except that 64-bit Unreal 3
// keeps the object's own fields as soon as they are found, since names need them.
inline std::string measure(Layout& out, const std::vector<uintptr_t>& objects, const std::function<std::string(int32_t)>& text)
{
    constexpr int64_t S = P;
    Layout l = out;
    const std::unordered_set<uintptr_t> live(objects.begin(), objects.end());
    auto word = [&](uintptr_t at) { return text(val_at<int32_t>(at, -1)); };
    if (objects.size() < 64) return "enough objects";
    // 64-bit Unreal 3 packs to 4 bytes, its fields sit further in, and a class is a state.
    const bool ue3 = out.names == Names::Array;
    const int64_t step = ue3 ? 4 : S, reach = ue3 ? 0x70 : 0x40;

    // The class of a class is Class, and Class is its own class.
    uintptr_t meta = 0;
    for (int64_t c = step; c <= reach && !meta; c += step) {
        std::map<uintptr_t, int> votes;
        for (size_t i = 0; i < 64; i++)
            if (uintptr_t m = ptr_at(ptr_at(objects[i] + c) + c); live.contains(m) && ptr_at(m + c) == m) ++votes[m];
        for (auto& [m, n] : votes)
            if (n >= 48) meta = m, l.cls = c;
    }
    if (!meta) return "the class pointer";
    auto apart = [&](int64_t a, int64_t size, int64_t b, int64_t bsize) { return a + size <= b || b + bsize <= a; };
    int64_t found = -1;
    for (int64_t n = step; n <= reach && found < 0; n += 4)
        if (apart(n, 4, l.cls, S) && n != l.index && word(meta + n) == "Class") found = n;
    if (found < 0) return "object names";
    l.oname = found;
    auto name = [&](uintptr_t o) { return o ? word(o + l.oname) : std::string(); };
    auto kind = [&](uintptr_t o) { return name(ptr_at(o + l.cls)); };
    found = -1;
    for (int64_t c = step; c <= std::max<int64_t>(reach, 0x48) && found < 0; c += step) {
        const uintptr_t package = ptr_at(meta + c);
        if (c != l.cls && live.contains(package) && kind(package) == "Package" && !ptr_at(package + c)) found = c;
    }
    if (found < 0) return "the outer pointer";
    l.outer = found;
    if (ue3) out.cls = l.cls, out.oname = l.oname, out.outer = l.outer;
    auto outer = [&](uintptr_t o) { return ptr_at(o + l.outer); };

    // One pass over the objects collects everything the rest needs.
    uintptr_t s_struct = 0, s_field = 0, s_object = 0, s_state = 0, guid = 0, color = 0;
    std::vector<uintptr_t> records, enums;
    std::unordered_set<uintptr_t> functions;
    std::unordered_map<uintptr_t, std::map<std::string, uintptr_t>> owned;  // UObject properties of Guid and Color
    struct Sample { uintptr_t at; std::string kind; };
    std::vector<Sample> samples;
    std::map<std::string, int> taken;
    auto sample = [&](uintptr_t at, const std::string& k) {
        static const std::set<std::string> wanted{ "StructProperty", "BoolProperty", "ArrayProperty", "MapProperty", "SetProperty", "NameProperty" };
        if (wanted.contains(k) && ++taken[k] <= 64) samples.push_back({ at, k });
    };
    for (uintptr_t o : objects) {
        const auto k = kind(o);
        if (k == "Class") {
            const auto n = name(o);
            if (n == "Struct") s_struct = o;
            else if (n == "Field") s_field = o;
            else if (n == "Object") s_object = o;
            else if (n == "State") s_state = o;
            records.push_back(o);
        } else if (k == "ScriptStruct") {
            const auto n = name(o);
            if (n == "Guid") guid = o;
            else if (n == "Color") color = o;
            records.push_back(o);
        } else if (k == "Function" && !name(o).starts_with("Default__")) functions.insert(o);  // Default__Function has no code
        else if (k == "Enum") enums.push_back(o);
        else if (k.ends_with("Property")) {
            sample(o, k);
            if (name(outer(o)).size() <= 5) owned[outer(o)][util::lower(name(o))] = o;
        }
    }
    if (!guid || !color || !s_struct || !s_field || !s_object) return "the Guid and Color structs";
    found = -1;
    for (int64_t c = l.outer + step; c <= (ue3 ? 0xC0 : 0x90) && found < 0; c += step) {
        const bool from_meta = ue3 ? s_state && ptr_at(meta + c) == s_state && ptr_at(s_state + c) == s_struct : ptr_at(meta + c) == s_struct;
        if (from_meta && ptr_at(s_struct + c) == s_field && ptr_at(s_field + c) == s_object) found = c;
    }
    if (found < 0) return "the super pointer";
    l.super = found;

    // Guid has the members A, B, C and D, in a list that can run either way.
    auto list = [&](uintptr_t f, int64_t next, int64_t at) {
        std::map<std::string, uintptr_t> all;
        for (int i = 0; f && i < 5; i++, f = ptr_at(f + next))
            if (auto w = word(f + at); w.empty() || !all.emplace(util::lower(w), f).second) return decltype(all){};
        return all;
    };
    auto complete = [](const std::map<std::string, uintptr_t>& m, std::string_view names) {
        if (m.size() != names.size()) return false;
        for (char c : names)
            if (!m.contains(std::string(1, c))) return false;
        return true;
    };
    std::map<std::string, uintptr_t> g, c4;
    bool linked = false;
    for (int64_t c = l.super + step; c <= 0xC0 && !linked; c += step) {
        const uintptr_t f = ptr_at(guid + c);
        if (!f) continue;
        const bool object = live.contains(f);
        for (int64_t n = object ? l.oname : S; n <= (object ? l.oname : 0x50) && !linked; n += 4) {
            if (auto w = word(f + n); w != "A" && w != "D") continue;
            for (int64_t x = step; x <= (ue3 ? 0x90 : 0x60) && !linked; x += step) {
                g = list(f, x, n);
                if (!complete(g, "abcd")) continue;
                c4 = list(ptr_at(color + c), x, n);
                if (!complete(c4, "bgra")) continue;
                linked = true;
                l.props = object ? Props::UProperty : Props::FField;
                if (object) l.children = c, l.field_next = x;
                else l.child_props = c, l.ff_next = x, l.ff_name = n;
            }
        }
    }
    if (!linked) {  // some 4.1x games keep only the first link: use the owners instead
        g = owned[guid], c4 = owned[color];
        if (!complete(g, "abcd") || !complete(c4, "bgra")) return "the members of Guid";
        l.props = Props::UProperty;
        for (int64_t c = l.super + step; c <= 0xC0; c += step)
            if (uintptr_t f = ptr_at(guid + c); live.contains(f) && outer(f) == guid) { l.children = c; break; }
    }
    const bool ffield = l.props == Props::FField;
    if (ffield) {
        found = -1;
        for (int64_t c = S; c <= 0x30 && found < 0; c += S)
            for (int64_t n : { int64_t(0), S }) {
                bool all = true;
                for (auto& [_, f] : g) all = all && word(ptr_at(f + c) + n) == "IntProperty";
                for (auto& [_, f] : c4) all = all && word(ptr_at(f + c) + n) == "ByteProperty";
                if (all) { found = c, l.ffc_name = n; break; }
            }
        if (found < 0) return "property classes";
        l.ff_class = found;
        // Functions are still objects, in a list of their own.
        std::map<int64_t, int> first, next;
        int looked = 0;
        for (uintptr_t f : functions) {
            if (++looked > 400) break;
            for (int64_t c = l.super + S; c <= 0xC0; c += S)
                if (uintptr_t q = ptr_at(outer(f) + c); c != l.child_props && functions.contains(q) && outer(q) == outer(f)) ++first[c];
            for (int64_t c = l.outer + S; c <= 0x60; c += S)
                if (uintptr_t q = ptr_at(f + c); q != f && functions.contains(q) && outer(q) == outer(f)) ++next[c];
        }
        auto most = [](const std::map<int64_t, int>& votes, int64_t otherwise) {
            int best = 0;
            for (auto& [at, n] : votes)
                if (n > best) best = n, otherwise = at;
            return otherwise;
        };
        l.children = most(first, l.child_props - S);
        l.field_next = most(next, l.outer + S);
        for (uintptr_t r : records) {
            std::unordered_set<uintptr_t> seen;
            for (uintptr_t f = ptr_at(r + l.child_props); f && seen.size() < 512 && seen.insert(f).second; f = ptr_at(f + l.ff_next))
                sample(f, word(ptr_at(f + l.ff_class) + l.ffc_name));
        }
    }

    // Known values of known members.
    auto holds = [&](int64_t at, std::initializer_list<int32_t> abcd, std::initializer_list<int32_t> bgra) {
        auto same = [&](auto& members, std::string_view order, std::initializer_list<int32_t> values) {
            auto v = values.begin();
            for (char c : order)
                if (val_at<int32_t>(members.at(std::string(1, c)) + at, -1) != *v++) return false;
            return true;
        };
        return same(g, "abcd", abcd) && same(c4, "bgra", bgra);
    };
    auto search = [&](int64_t from, int64_t to, auto&& test) -> int64_t {
        for (int64_t at = from; at <= to; at += 4)
            if (test(at)) return at;
        return -1;
    };
    l.elem_size = search(S * 3, 0xA0, [&](int64_t at) { return holds(at, { 4, 4, 4, 4 }, { 1, 1, 1, 1 }); });
    if (l.elem_size < 0) return "property sizes";
    l.offset = search(l.elem_size + 4, 0xC0, [&](int64_t at) { return holds(at, { 0, 4, 8, 12 }, { 0, 1, 2, 3 }); });
    if (l.offset < 0) return "property offsets";
    l.array_dim = l.elem_size - 4;
    if (!holds(l.array_dim, { 1, 1, 1, 1 }, { 1, 1, 1, 1 })) {
        l.array_dim = search(l.elem_size - 0x10, l.elem_size + 0x10, [&](int64_t at) { return holds(at, { 1, 1, 1, 1 }, { 1, 1, 1, 1 }); });
        if (l.array_dim < 0) return "array sizes";
    }
    // Unreal 3 uses other bits: measure_ue3 finds its flags.
    l.property_flags = ue3 ? -1 : search(l.elem_size + 4, l.offset - 8, [&](int64_t at) {  // CPF_Edit and CPF_ZeroConstructor
        for (auto& [_, f] : g)
            if ((val_at<uint64_t>(f + at) & 0x201) != 0x201) return false;
        return true;
    });
    l.props_size = search(l.super + S, 0xC0, [&](int64_t at) { return val_at<int32_t>(guid + at) == 16 && val_at<int32_t>(color + at) == 4; });
    if (l.props_size < 0) return "struct sizes";

    // Data after the common part of a property. Each guess is checked on real members.
    auto is_property = [&](uintptr_t q, uintptr_t owner) {
        if (!q || q == owner) return false;
        if (!ffield) return live.contains(q) && outer(q) == owner && kind(q).ends_with("Property");
        return !live.contains(q) && word(ptr_at(q + l.ff_class) + l.ffc_name).ends_with("Property");
    };
    const int64_t start = (l.offset + 4 + step - 1) & ~(step - 1);
    auto vote = [&](const char* which, int64_t from, auto&& test) -> int64_t {
        std::map<int64_t, int> votes;
        for (auto& p : samples)
            if (p.kind == which)
                for (int64_t at = from; at <= 0xC8; at += step)
                    if (test(p.at, at)) ++votes[at];
        int64_t best = -1;
        int most = 0;
        for (auto& [at, n] : votes)
            if (n > most) most = n, best = at;
        return best;
    };
    int64_t payload = vote("StructProperty", start, [&](uintptr_t p, int64_t at) {
        const uintptr_t q = ptr_at(p + at);
        return live.contains(q) && kind(q) == "ScriptStruct" && val_at<int32_t>(q + l.props_size) == val_at<int32_t>(p + l.elem_size);
    });
    if (payload < 0 && ue3) return "property data";
    if (payload < 0) payload = l.offset + (P == 8 ? 0x2C : 0x20);  // holds for 4.20 to 5.8
    l.obj_class = l.bool_bytes = payload;
    int good = 0, bad = 0;
    for (auto& p : samples)
        if (p.kind == "BoolProperty") {
            const auto b = val_at<std::array<uint8_t, 4>>(p.at + payload);  // size, byte, mask of the byte, mask of the field
            ++(b[0] >= 1 && b[0] <= 8 && b[1] < b[0] && b[2] && b[3] ? good : bad);
        }
    if (bad > good / 8) l.bool_bytes = -1;
    l.array_inner = vote("ArrayProperty", payload, [&](uintptr_t p, int64_t at) { return is_property(ptr_at(p + at), p); });
    l.map_key = vote("MapProperty", payload, [&](uintptr_t p, int64_t at) { return is_property(ptr_at(p + at), p) && is_property(ptr_at(p + at + S), p); });
    l.set_element = vote("SetProperty", payload, [&](uintptr_t p, int64_t at) { return is_property(ptr_at(p + at), p); });
    if (ue3) {  // the rest is UE4 and 5 only
        l.bool_bytes = -1;  // measure_ue3 finds the mask
        out = l;
        return "";
    }

    // A name is an index, plus a number unless the pool holds it, plus a display index in case-preserving builds.
    for (auto& p : samples)
        if (p.kind == "NameProperty") {
            const auto size = val_at<int32_t>(p.at + l.elem_size);
            if (size != 4 && size != 8 && size != 12) continue;
            const bool twice = val_at<int32_t>(meta + l.oname) == val_at<int32_t>(meta + l.oname + 4);
            l.name_size = size;
            l.name_number = size == 4 || (size == 8 && l.pool_text == 6) ? -1 : size == 12 && twice ? 8 : 4;
            break;
        }

    // Enum entries are {name, value} pairs, or since 5.6 two arrays whose pointers carry a tag bit.
    std::map<std::pair<int64_t, bool>, int> tables;
    std::map<int64_t, int> bytes;  // tables that read right with one-byte values
    for (size_t i = 0; i < enums.size() && i < 64; i++)
        for (int64_t at = l.outer + S; at <= 0x70; at += S) {
            const uintptr_t data = ptr_at(enums[i] + at) & ~uintptr_t(1), values = ptr_at(enums[i] + at + S) & ~uintptr_t(1);
            if (word(data).empty()) continue;
            const int64_t stride = ((l.name_size + 7) & ~int64_t(7)) + 8;
            auto counts = [&](auto&& value) { return value(0) == 0 && value(1) == 1; };
            const int32_t num = val_at<int32_t>(enums[i] + at + S), cap = val_at<int32_t>(enums[i] + at + S + 4);
            if (num > 1 && num <= cap && cap < 65536) {
                if (counts([&](int64_t k) { return val_at<int64_t>(data + k * stride + stride - 8, -1); })) ++tables[{ at, false }];
                if (counts([&](int64_t k) { return int64_t(val_at<uint8_t>(data + k * stride + stride - 8, 0xFF)); })) ++bytes[at];
            }
            const int32_t count = val_at<int32_t>(enums[i] + at + 2 * S);
            if (count > 1 && count < 65536 && values && counts([&](int64_t k) { return val_at<int64_t>(values + k * 8, -1); })) ++tables[{ at, true }];
        }
    int most = 0;
    for (auto& [key, n] : tables)
        if (n > most) most = n, l.enum_names = key.first, l.enum_split = key.second;
    // Before 4.15 a value is one byte and the seven after it are left over memory. Newer
    // engines read the same both ways, so bytes win only when the whole numbers often fail.
    l.enum_value = 8;
    for (auto& [at, n] : bytes) {
        const int whole = tables.contains({ at, false }) ? tables[{ at, false }] : 0;
        if (n >= most && n > whole + n / 20) most = n, l.enum_names = at, l.enum_split = false, l.enum_value = 1;
    }

    // Functions of PlayerController whose flags never change, apart from the export bit.
    static const std::map<std::string, uint32_t> flags{
        { "WasInputKeyJustPressed", 0x54020401 }, { "ToggleSpeaking", 0x20600 }, { "SwitchLevel", 0x20600 }, { "FOV", 0x20600 } };
    std::vector<std::pair<uintptr_t, uint32_t>> known;
    for (uintptr_t f : functions)
        if (auto it = flags.find(name(f)); it != flags.end() && name(outer(f)) == "PlayerController") known.emplace_back(f, it->second);
    if (known.size() >= 2)
        l.func_flags = search(l.props_size + 4, 0x140, [&](int64_t at) {
            int same = 0;
            for (auto& [f, v] : known) same += (val_at<uint32_t>(f + at) & ~0x1000u) == v;
            return same >= 2;
        });
    if (l.func_flags < 0) {
        std::vector<uintptr_t> some;  // in table order, so every launch reads the same ones
        for (uintptr_t o : objects)
            if (some.size() < 512 && functions.contains(o)) some.push_back(o);
        Layout probe = l;
        probe.func = find_func(probe, some);
        l.func_flags = find_func_flags(probe, some);
    }

    if (!ffield) l.name = l.objects == Objects::Flat ? "ue4.13" : l.names == Names::Pool ? "ue4.23" : "ue4.20";
    else if (l.ff_next < 0x20 && P == 8) l.name = !l.item_object ? "ue5.3" : l.ffc_name ? "ue5.8" : "ue5.7";
    out = l;
    return "";
}

// UObject::ProcessEvent tests two bits of the function's flags: FUNC_Native near its start
// and FUNC_HasOutParms later. Returns the vtable index of the only function that does, or -1.
inline int64_t find_process_event(const Layout& l, uintptr_t object)
{
    if (l.func_flags < 0) return -1;
    auto tests = [&](const std::vector<uint8_t>& code, size_t limit, uint32_t bits) {
        for (size_t i = 0; i + 10 <= code.size() && i < limit; i++) {
            if (code[i] != 0xF7) continue;
            const uint8_t mode = code[i + 1] >> 6;  // test dword ptr [reg + flags], bits
            if ((code[i + 1] & 0x38) || (mode != 1 && mode != 2)) continue;
            const size_t at = i + ((code[i + 1] & 7) == 4 ? 3 : 2);
            int32_t disp = 0;
            uint32_t mask = 0;
            if (mode == 1) disp = static_cast<int8_t>(code[at]);
            else std::memcpy(&disp, &code[at], 4);
            const size_t imm = at + (mode == 1 ? 1 : 4);
            if (imm + 4 > code.size()) continue;
            std::memcpy(&mask, &code[imm], 4);
            if (disp == l.func_flags && mask == bits) return true;
        }
        return false;
    };
    const uintptr_t table = ptr_at(object);
    // Neighbors in memory can hold one of the tests. A function with both of its own wins.
    struct { int64_t index = -1; uintptr_t at = 0; int matches = 0; } own, near_by;
    auto add = [](auto& c, int64_t i, uintptr_t f) { if (c.at != f) c.matches++; if (c.at == 0) c.index = i, c.at = f; };
    for (int64_t i = 0; i < 160; i++) {
        uintptr_t f = ptr_at(table + i * P);
        if (!executable(f)) break;
        if (val_at<uint8_t>(f) == 0xE9) f += 5 + val_at<int32_t>(f + 1);
        size_t n = 0xF00;
        while (n >= 0x100 && !mem::readable(f, n)) n /= 2;
        std::vector<uint8_t> code(n);
        if (n < 0x100 || !mem::read(f, code.data(), n)) continue;
        // Functions start on 16 bytes, with int3 in the gap before the next one.
        size_t end = n;
        for (size_t next = 16 - f % 16; next < n && end == n; next += 16)
            if (code[next - 1] == 0xCC) end = next;
        while (end < n && end > 0 && code[end - 1] == 0xCC) end--;
        if (!tests(code, std::min<size_t>(end, 0x400), 0x400) || !tests(code, n, 0x400000)) continue;
        add(tests(code, end, 0x400000) ? own : near_by, i, f);
    }
    return own.matches == 1 ? own.index : own.matches == 0 && near_by.matches == 1 ? near_by.index : -1;
}

}
