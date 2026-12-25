#pragma once
// A hand-made Unreal type list and facts, shaped as the engine reports them, for one pointer size.
#include "core/types.hpp"

#include <map>
#include <string>
#include <vector>

namespace fake {
using loathe::json;
using loathe::types::Field;
using loathe::types::Method;
using loathe::types::Param;
using loathe::types::Type;

struct Game
{
    std::vector<Type> types;
    json facts;
    std::map<std::string, int64_t> at;  // offsets and sizes the check program needs
};

inline json prop(const char* kind, int64_t size, json more = json::object())
{
    more["property"] = kind;
    more["size"] = size;
    return more;
}
inline Field field(const std::string& name, const std::string& type, int64_t offset, int64_t size, json extra)
{
    Field f;
    f.name = name, f.type = type, f.offset = offset, f.size = size, f.extra = std::move(extra);
    return f;
}
inline Param param(const std::string& name, const std::string& type, int64_t offset, int64_t size, json extra, bool out = false, bool ret = false)
{
    Param p;
    p.name = name, p.type = type, p.offset = offset, p.size = size, p.extra = std::move(extra), p.out = out, p.returns = ret;
    return p;
}
inline Method method(const std::string& name, const std::string& ret, int64_t total, std::vector<Param> params, bool is_static = false, int64_t rva = -1)
{
    Method m;
    m.name = name, m.ret = ret, m.params = std::move(params), m.is_static = is_static, m.rva = rva;
    m.flags = { "Native", "Public" };
    if (is_static) m.flags.push_back("Static");
    if (!ret.empty()) m.extra = { { "params_size", total } };
    return m;
}
inline Type type(const char* kind, const std::string& module, const std::string& name, const std::string& engine, const std::string& base, int64_t size, int64_t align = 0)
{
    Type t;
    t.kind = kind, t.module = module, t.name = name, t.base = base, t.size = size, t.align = align;
    t.path = "/Script/" + module + "." + engine;
    if (engine != name) t.extra = { { "name", engine } };
    return t;
}

inline Game make(int64_t P)
{
    Game g;
    const int64_t object = 3 * P + 16, str = P + 8, array = P + 8, map = P == 8 ? 0x50 : 0x3C;
    auto& types = g.types;
    const json float_ = prop("FloatProperty", 4), int_ = prop("IntProperty", 4);
    const json bool_ = prop("BoolProperty", 1), name_ = prop("NameProperty", 8), str_ = prop("StrProperty", str);
    auto object_of = [&](const char* cls) { return prop("ObjectProperty", P, { { "class", cls } }); };
    auto struct_of = [&](const char* s, int64_t size) { return prop("StructProperty", size, { { "struct", s } }); };
    auto array_of = [&](json inner) { return prop("ArrayProperty", array, { { "inner", std::move(inner) } }); };

    types.push_back(type("class", "CoreUObject", "UObject", "Object", "", object, P));
    types.push_back(type("class", "CoreUObject", "UClass", "Class", "UObject", object + P, 8));

    Type vector = type("struct", "CoreUObject", "FVector", "Vector", "", 12, 4);
    vector.fields = { field("X", "float", 0, 4, float_), field("Y", "float", 4, 4, float_), field("Z", "float", 8, 4, float_) };
    types.push_back(vector);

    Type state = type("enum", "Engine", "EState", "EState", "", 1);
    state.underlying = "uint8";
    state.values = { { "Idle", 0 }, { "Running", 1 }, { "default", 2 }, { "TRUE", 3 }, { "Idle", 4 }, { "EState_MAX", 256 } };
    types.push_back(state);
    Type big = type("enum", "Engine", "EBig", "EBig", "", 8);
    big.underlying = "int64";
    big.values = { { "Low", -1 }, { "High", int64_t(76561198000000001) } };
    types.push_back(big);

    // A struct whose elements sit further apart than its size, and one the engine pads to 16.
    Type loose = type("struct", "Engine", "FLoose", "Loose", "", 12);
    loose.fields = { field("Id", "int32", 0, 4, int_) };
    types.push_back(loose);
    Type wide = type("struct", "Engine", "FWide", "Wide", "", 0x14, 16);
    wide.fields = { field("Id", "int32", 0x10, 4, int_) };
    types.push_back(wide);
    // Basic type names are taken, and these two contain each other.
    types.push_back(type("struct", "Engine", "FString", "String", "", 4));
    Type loop_a = type("struct", "Engine", "FLoopA", "LoopA", "", 8), loop_b = type("struct", "Engine", "FLoopB", "LoopB", "", 8);
    loop_a.fields = { field("B", "FLoopB", 0, 8, struct_of("FLoopB", 8)) };
    loop_b.fields = { field("A", "FLoopA", 0, 8, struct_of("FLoopA", 8)) };
    types.push_back(loop_a);
    types.push_back(loop_b);
    // Two packages that need each other, and one type that needs a type listed after it.
    Type first = type("struct", "PackA", "FFirst", "First", "", 4), second = type("struct", "PackB", "FSecond", "Second", "", 4), third = type("struct", "PackA", "FThird", "Third", "", 4);
    first.fields = { field("Next", "FSecond", 0, 4, struct_of("FSecond", 4)) };
    second.fields = { field("Next", "FThird", 0, 4, struct_of("FThird", 4)) };
    third.fields = { field("Value", "int32", 0, 4, int_) };
    types.push_back(first);
    types.push_back(second);
    types.push_back(third);

    // AActor, listed before nothing it needs by value except FVector.
    Type actor = type("class", "Engine", "AActor", "Actor", "UObject", 0, 8);
    int64_t cursor = (object + 7) / 8 * 8;
    auto add = [&](const std::string& name, const std::string& text, int64_t size, json extra, int64_t count = 1) -> Field& {
        Field f = field(name, text, cursor, size, std::move(extra));
        f.count = count;
        g.at[name] = cursor;
        cursor += (size * count + 7) / 8 * 8;
        actor.fields.push_back(f);
        return actor.fields.back();
    };
    add("Position", "FVector", 12, struct_of("FVector", 12));
    const int64_t bits = cursor;
    g.at["bits"] = bits;
    auto flag = [&](const char* name, int64_t offset, uint32_t mask, int64_t byte, int64_t size) {
        json extra = bool_;
        if (byte) extra["byte"] = byte;
        Field f = field(name, "bool", offset, size, extra);
        f.mask = mask;
        actor.fields.push_back(f);
    };
    flag("bHidden", bits, 0x01, 0, 1);
    flag("bTick", bits, 0x10, 0, 1);
    flag("bSecondByte", bits, 0x02, 1, 4);
    flag("bHighBit", bits, 0x04000000, 0, 4);  // UE3 keeps the mask in a 4 byte word
    cursor += 8;
    add("Health", "float", 4, float_);
    actor.fields.push_back(field("Health", "int32", cursor, 4, int_));  // a second field of one name
    g.at["Health_2"] = cursor;
    cursor += 8;
    actor.fields.push_back(field("Alias", "float", g.at["Health"], 4, float_));
    add("class", "int32", 4, int_);
    add("FVector", "int32", 4, int_);  // named like a type
    add("Mystery", "Unresolved", 24, prop("SomethingProperty", 24));
    actor.fields.push_back(field("Outside", "int32", 0x10000, 4, int_));
    add("Children", "TArray<AActor*>", array, array_of(object_of("AActor")));
    add("Loose", "TArray<FLoose>", array, array_of(struct_of("FLoose", 16)));
    add("Wide", "TArray<FWide>", array, array_of(struct_of("FWide", 32)));
    add("Strange", "TArray<Unresolved>", array, array_of(prop("SomethingProperty", 4)));
    add("Label", "FString", str, str_);
    add("Tag", "FName", 8, name_);
    add("Slots", "int32", 4, int_, 4);
    add("Scores", "TMap<FName, int32>", map, prop("MapProperty", map, { { "key", name_ }, { "value", int_ } }));
    add("Seen", "TSet<int32>", map, prop("SetProperty", map, { { "inner", int_ } }));
    add("Buddy", "TWeakObjectPtr<AActor>", 8, prop("WeakObjectProperty", 8, { { "class", "AActor" } }));
    add("Spawns", "TSubclassOf<AActor>", P, prop("ClassProperty", P, { { "class", "AActor" } }));
    add("AnyClass", "UClass*", P, prop("ClassProperty", P));
    add("Icon", "TSoftObjectPtr<UObject>", 0x28, prop("SoftObjectProperty", 0x28, { { "class", "UObject" } }));
    add("Title", "FText", 0x18, prop("TextProperty", 0x18));
    add("OnDied", "FMulticastScriptDelegate", 16, prop("MulticastDelegateProperty", 16));
    add("State", "EState", 1, prop("EnumProperty", 1, { { "enum", "EState" }, { "inner", prop("ByteProperty", 1) } }));
    add("Byte", "TEnumAsByte<EState>", 1, prop("ByteProperty", 1, { { "enum", "EState" } }));
    add("Big", "EBig", 8, prop("EnumProperty", 8, { { "enum", "EBig" }, { "inner", prop("Int64Property", 8) } }));
    add("Owner", "UObject*", P, object_of("UObject"));
    actor.size = cursor + 4;  // ends 4 bytes short of its alignment
    g.at["AActor.data_end"] = cursor;
    g.at["sizeof(AActor)"] = (actor.size + 7) / 8 * 8;

    const int64_t label = 8, items = label + str, total = items + array + 8;
    actor.methods = {
        method("K2_GetActorLocation", "FVector", 12, { param("ReturnValue", "FVector", 0, 12, struct_of("FVector", 12), false, true) }, false, 0x1234),
        method("SetHealth", "void", 5, { param("NewHealth", "float", 0, 4, float_), param("bClamp", "bool", 4, 1, bool_) }),
        method("Inspect", "float", total, { param("Count", "int32", 0, 4, int_, true), param("Label", "FString", label, str, str_),
            param("Items", "TArray<int32>", items, array, array_of(int_), true), param("ReturnValue", "float", items + array, 4, float_, false, true) }),
        method("Toggle", "bool", 8, { param("On", "bool", 0, 4, [&] { auto e = prop("BoolProperty", 4); e["mask"] = 1; return e; }()),
            param("ReturnValue", "bool", 4, 4, [&] { auto e = prop("BoolProperty", 4); e["mask"] = 2; return e; }(), false, true) }),
        method("Reset", "void", 0, {}, false, 0x2000),
        method("Health", "void", 0, {}),       // named like a field
        method("StaticClass", "void", 0, {}),  // named like the SDK's own
        method("Unknowable", "void", 24, { param("What", "Unresolved", 0, 24, prop("SomethingProperty", 24)) }),
        method("Unverified", "", 0, {}),
    };
    types.push_back(actor);

    // Its first field sits in AActor's unused end, the next one past it.
    const int64_t end = g.at["sizeof(AActor)"];
    Type pawn = type("class", "Engine", "APawn", "Pawn", "AActor", end + 8, 8);
    pawn.fields = { field("Armor", "int32", cursor + 4, 4, int_), field("Speed", "float", end, 4, float_),
                    field("Inside", "int32", g.at["Health"], 4, int_) };
    g.at["Armor"] = cursor + 4, g.at["Speed"] = end;
    types.push_back(pawn);

    Type controller = type("class", "Engine", "AController", "Controller", "AActor", end + 8, 8);
    controller.fields = { field("Pawn", "APawn*", end, P, object_of("APawn")) };
    g.at["Pawn"] = end;
    types.push_back(controller);
    types.push_back(type("class", "Engine", "APlayerController", "PlayerController", "AController", end + 8, 8));
    types.push_back(type("class", "Engine", "UWorld", "World", "UObject", object, 8));

    Type math = type("class", "Engine", "UMath", "Math", "UObject", object, 8);
    math.methods = { method("Add", "int32", 12, { param("A", "int32", 0, 4, int_), param("B", "int32", 4, 4, int_), param("ReturnValue", "int32", 8, 4, int_, false, true) }, true, 0x3000) };
    types.push_back(math);

    const int64_t item = P == 8 ? 0x18 : 0x10;
    g.facts = { { "engine_version", "5.3" }, { "module", "Fake-Game.exe" }, { "image_base", 0x140000000 }, { "pointer_size", P },
        { "GObjects", 0x100 }, { "GNames", 0x400 }, { "GWorld", 0x800 }, { "ProcessEvent", { { "index", 3 }, { "rva", 0x999 } } },
        { "layout", { { "layout", "ue5.3" }, { "names", "pool" }, { "objects", "chunked" },
            { "UObject.Class", P + 8 }, { "UObject.Name", 2 * P + 8 }, { "UObject.Outer", 2 * P + 16 }, { "UStruct.SuperStruct", 3 * P + 16 },
            { "FUObjectArray.ObjObjects", 0x10 }, { "FUObjectArray.Objects", 0 }, { "FUObjectArray.Num", 2 * P + 4 }, { "FUObjectArray.ChunkSize", 4 },
            { "FUObjectItem.Size", item }, { "FUObjectItem.Object", 0 },
            { "FNamePool.Blocks", 0x10 }, { "FNamePool.Stride", 2 }, { "FNamePool.Text", 2 }, { "FNamePool.LengthShift", 6 },
            { "FName.Size", 8 }, { "FName.Number", 4 } } },
        { "missing", json::array() } };
    g.at["object"] = object, g.at["item"] = item;
    return g;
}
}
