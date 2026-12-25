#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>

namespace loathe::engines::unreal_sdk {

inline std::string identifier(const std::string& raw)
{
    std::string s;
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            s += static_cast<char>(c);
        else if (!s.empty() && s.back() != '_') s += '_';
    }
    if (!s.empty() && s.back() == '_') s.pop_back();
    return s.empty() ? "Unknown" : s;
}

inline std::string unique(std::unordered_set<std::string>& names, std::string base)
{
    std::string s = base;
    for (int n = 2; !names.insert(s).second; ++n) s = base + "_" + std::to_string(n);
    return s;
}

// The fixed part of the generated SDK (sdk/Basic.hpp). Facts.hpp, written from the
// game's facts, comes before it. Split in pieces because MSVC limits one literal.
inline const char* basic_types = R"SDK(#pragma once
// Basic types with the engine's own memory layout, and the few helpers the SDK needs.
//
// READ ONLY: this SDK never frees or grows the game's memory. A TArray or FString the
// game gives you points into the game's memory. Do not free it, and do not change its
// size. Strings and arrays a function returns are never freed, so avoid calling such
// functions every frame.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "Facts.hpp"

struct HINSTANCE__;
extern "C" __declspec(dllimport) HINSTANCE__* __stdcall GetModuleHandleA(const char*);

namespace seer_sdk {
struct UObject;
struct UClass;
struct Unresolved;  // a type Seer could not work out. Pointers to it are fine.

inline std::uintptr_t& ModuleBase() { static std::uintptr_t base = 0; return base; }

// Call once before anything else. With no argument it finds the game's program file itself.
// False means something the SDK needs was not found: see the notes at the top of Facts.hpp.
inline bool Init(const void* base = nullptr)
{
    if (base || !ModuleBase()) ModuleBase() = reinterpret_cast<std::uintptr_t>(base ? base : GetModuleHandleA(facts::Module));
    return ModuleBase() && facts::GObjects >= 0 && facts::GNames >= 0 && facts::ProcessEventIndex >= 0;
}

template<class T> T Read(const void* at, std::int64_t offset)
{
    T value;
    std::memcpy(&value, static_cast<const char*>(at) + offset, sizeof(T));
    return value;
}
constexpr std::int64_t PointerSize = sizeof(void*);

inline std::string ToUtf8(const wchar_t* text, int length)
{
    std::string out;
    for (int i = 0; i < length && text[i]; ++i) {
        std::uint32_t c = static_cast<std::uint16_t>(text[i]);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < length) c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<std::uint16_t>(text[++i]) - 0xDC00);
        if (c < 0x80) out += static_cast<char>(c);
        else {
            const int extra = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
            out += static_cast<char>((0xFF80 >> extra) | (c >> (6 * extra)));
            for (int n = extra - 1; n >= 0; --n) out += static_cast<char>(0x80 | ((c >> (6 * n)) & 0x3F));
        }
    }
    return out;
}

// One entry of the game's name table.
inline std::string NameText(std::int32_t id, int depth = 0)
{
    using namespace facts;
    if (!ModuleBase() || GNames < 0 || id < 0) return {};
    const char* names = reinterpret_cast<const char*>(ModuleBase() + static_cast<std::uintptr_t>(GNames));
    if (NameKind == 0) {  // FNamePool
        const char* block = Read<const char*>(names, PoolBlocks + (static_cast<std::uint32_t>(id) >> 16) * PointerSize);
        if (!block) return {};
        const char* entry = block + (id & 0xFFFF) * PoolStride;
        const std::uint16_t header = Read<std::uint16_t>(entry, PoolText - 2);
        const int length = header >> PoolLengthShift;
        if (!header && NameNumber < 0) {  // another entry and a number
            const std::int64_t at = PoolText + (PoolText == 6 ? 2 : 0);
            const std::int32_t other = Read<std::int32_t>(entry, at), number = Read<std::int32_t>(entry, at + 4);
            std::string text = other != id && depth < 4 ? NameText(other, depth + 1) : std::string();
            if (!text.empty() && number > 0) text += "_" + std::to_string(number - 1);
            return text;
        }
        if (length <= 0 || length > 1024) return {};
        if (header & 1) return ToUtf8(reinterpret_cast<const wchar_t*>(entry + PoolText), length);
        return std::string(entry + PoolText, length);
    }
    const char* entry = nullptr;
    bool wide = false;
    if (NameKind == 1) {  // chunked array, UE4 before 4.23
        const char* table = NamesIsPointer ? Read<const char*>(names, 0) : names;
        const char* chunk = table ? Read<const char*>(table, id / NamesPerChunk * PointerSize) : nullptr;
        entry = chunk ? Read<const char*>(chunk, id % NamesPerChunk * PointerSize) : nullptr;
        if (entry) wide = (Read<std::int32_t>(entry, 0) & 1) != 0;
    } else {  // UE3 array
        const char* data = Read<const char*>(names, 0);
        entry = data ? Read<const char*>(data, id * PointerSize) : nullptr;
        if (entry) wide = entry[NameEntryText] && !entry[NameEntryText + 1];
    }
    if (!entry) return {};
    const char* text = entry + NameEntryText;
    if (wide) return ToUtf8(reinterpret_cast<const wchar_t*>(text), 1024);
    int length = 0;
    while (length < 1024 && text[length]) ++length;
    return std::string(text, length);
}

struct FName {
    unsigned char bytes[facts::NameSize];
    std::int32_t Index() const { return Read<std::int32_t>(bytes, 0); }
    std::int32_t Number() const { return facts::NameNumber >= 0 && facts::NameNumber + 4 <= facts::NameSize ? Read<std::int32_t>(bytes, facts::NameNumber) : 0; }
    std::string ToString() const
    {
        std::string text = NameText(Index());
        const std::int32_t number = Number();
        if (number > 0 && !text.empty()) text += "_" + std::to_string(number - 1);
        return text;
    }
    bool operator==(const FName& other) const { return std::memcmp(bytes, other.bytes, sizeof(bytes)) == 0; }
    bool operator!=(const FName& other) const { return !(*this == other); }
};

// Stride is only set when the game's elements are further apart than sizeof(T).
template<class T, int Stride = 0>
struct TArray {
    T* Data;
    std::int32_t Count;
    std::int32_t Max;
    std::int32_t Num() const { return Data && Count > 0 ? Count : 0; }
    bool IsValidIndex(std::int32_t i) const { return i >= 0 && i < Num(); }
    // Check IsValidIndex first.
    T& operator[](std::int32_t i) const { return *reinterpret_cast<T*>(reinterpret_cast<char*>(Data) + static_cast<std::size_t>(i) * (Stride ? Stride : sizeof(T))); }
    struct Iterator {
        const TArray* array;
        std::int32_t i;
        T& operator*() const { return (*array)[i]; }
        Iterator& operator++() { ++i; return *this; }
        bool operator!=(const Iterator& other) const { return i != other.i; }
    };
    Iterator begin() const { return { this, 0 }; }
    Iterator end() const { return { this, Num() }; }
};

struct FString : TArray<wchar_t> {
    FString() : TArray<wchar_t>{ nullptr, 0, 0 } {}
    // Wraps your own text to pass it into a function. The text must outlive the call.
    FString(const wchar_t* text) : TArray<wchar_t>{ const_cast<wchar_t*>(text), 0, 0 }
    {
        if (text) {
            while (text[Count]) ++Count;
            Max = ++Count;
        }
    }
    std::wstring ToWString() const { return Num() ? std::wstring(Data, Data[Num() - 1] ? Num() : Num() - 1) : std::wstring(); }
    std::string ToString() const { return Num() ? ToUtf8(Data, Num()) : std::string(); }
};

)SDK";

inline const char* basic_objects = R"SDK(// ---- the object table ----

inline std::int32_t ObjectCount()
{
    using namespace facts;
    if (!ModuleBase() || GObjects < 0) return 0;
    const char* table = reinterpret_cast<const char*>(ModuleBase() + static_cast<std::uintptr_t>(GObjects));
    const std::int32_t n = ObjectKind == 0 ? Read<std::int32_t>(table, ObjObjects + NumOffset)
        : ObjectKind == 1 ? Read<std::int32_t>(table, ObjObjects + PointerSize + 4)
        : Read<std::int32_t>(table, PointerSize);
    return n > 0 && n <= 10000000 ? n : 0;
}

inline UObject* ObjectByIndex(std::int32_t i)
{
    using namespace facts;
    if (i < 0 || i >= ObjectCount()) return nullptr;
    const char* table = reinterpret_cast<const char*>(ModuleBase() + static_cast<std::uintptr_t>(GObjects));
    if (ObjectKind == 2) {
        const char* data = Read<const char*>(table, 0);
        return data ? Read<UObject*>(data, i * PointerSize) : nullptr;
    }
    const char* items = nullptr;
    if (ObjectKind == 0) {
        const char* chunks = Read<const char*>(table, ObjObjects + ChunksOffset);
        items = chunks ? Read<const char*>(chunks, i / ChunkSize * PointerSize) : nullptr;
        i = static_cast<std::int32_t>(i % ChunkSize);
    } else items = Read<const char*>(table, ObjObjects);
    return items ? Read<UObject*>(items, i * ItemSize + ItemObject) : nullptr;
}

inline UObject* ClassOf(const void* o) { return o ? Read<UObject*>(o, facts::ObjectClass) : nullptr; }
inline UObject* OuterOf(const void* o) { return o ? Read<UObject*>(o, facts::ObjectOuter) : nullptr; }
inline UObject* SuperOf(const void* c) { return c && facts::SuperStruct >= 0 ? Read<UObject*>(c, facts::SuperStruct) : nullptr; }
inline std::string NameOf(const void* o)
{
    if (!o) return {};
    FName name;
    std::memcpy(name.bytes, static_cast<const char*>(o) + facts::ObjectName, sizeof(name.bytes));
    return name.ToString();
}

// "/Script/Engine.Actor"
inline std::string PathOf(const void* o)
{
    std::string path = NameOf(o);
    const void* outer = OuterOf(o);
    for (int i = 0; outer && i < 16; ++i, outer = OuterOf(outer)) path = NameOf(outer) + "." + path;
    return path;
}

// ':' and '.' count as the same separator.
inline bool PathIs(const void* o, const char* path)
{
    std::string want = path;
    for (char& c : want) if (c == ':') c = '.';
    const std::string name = NameOf(o);
    if (name.empty() || want.size() < name.size() || want.compare(want.size() - name.size(), name.size(), name) != 0) return false;
    return PathOf(o) == want;
}

inline bool IsA(const void* object, const void* cls)
{
    const void* c = ClassOf(object);
    for (int i = 0; c && cls && i < 256; ++i, c = SuperOf(c))
        if (c == cls) return true;
    return false;
}
template<class T> bool IsA(const void* object) { return IsA(object, T::StaticClass()); }

inline UObject* FindObjectByPath(const char* path)
{
    for (std::int32_t i = 0, n = ObjectCount(); i < n; ++i)
        if (UObject* o = ObjectByIndex(i); o && PathIs(o, path)) return o;
    return nullptr;
}
template<class T = UObject> T* FindObject(const char* path) { return reinterpret_cast<T*>(FindObjectByPath(path)); }

// The first live object of a class or its subclasses, skipping the class defaults.
template<class T> T* FindFirst()
{
    const void* cls = T::StaticClass();
    for (std::int32_t i = 0, n = ObjectCount(); cls && i < n; ++i)
        if (UObject* o = ObjectByIndex(i); o && IsA(o, cls) && NameOf(o).rfind("Default__", 0) != 0) return reinterpret_cast<T*>(o);
    return nullptr;
}

// Remembers one object, and looks again when its slot in the table has changed.
struct Cached {
    UObject* object = nullptr;
    std::int32_t index = -1;
    template<class Match> UObject* Find(Match match)
    {
        if (object && ObjectByIndex(index) == object) return object;
        object = nullptr;
        for (std::int32_t i = 0, n = ObjectCount(); i < n; ++i)
            if (UObject* o = ObjectByIndex(i); o && match(o)) { object = o; index = i; break; }
        return object;
    }
};

inline UObject* FindClass(Cached& cache, const char* path) { return cache.Find([path](const UObject* o) { return PathIs(o, path); }); }
inline UObject* FindFunction(Cached& cache, const void* cls, const char* name)
{
    return cache.Find([cls, name](const UObject* o) {
        if (!cls || OuterOf(o) != cls || NameOf(o) != name) return false;
        const std::string kind = NameOf(ClassOf(o));
        return kind.size() >= 8 && kind.compare(kind.size() - 8, 8, "Function") == 0;
    });
}
inline UObject* FindDefault(Cached& cache, const void* cls, const char* name)
{
    return cache.Find([cls, name](const UObject* o) { return cls && ClassOf(o) == cls && NameOf(o) == name; });
}

// ---- calls ----
// Game functions must run on the game thread. Calling them from your own thread crashes
// the game sooner or later.
inline bool ProcessEvent(const void* object, void* function, void* params)
{
    if (!object || !function || facts::ProcessEventIndex < 0) return false;
    void* target = Read<void**>(object, 0)[facts::ProcessEventIndex];
    void* self = const_cast<void*>(object);
#ifdef _WIN64
    reinterpret_cast<void(*)(void*, void*, void*)>(target)(self, function, params);
#else
    // thiscall, written as fastcall with a spare second register. UE3 also takes a result pointer.
    if (facts::Unreal3) reinterpret_cast<void(__fastcall*)(void*, void*, void*, void*, void*)>(target)(self, nullptr, function, params, nullptr);
    else reinterpret_cast<void(__fastcall*)(void*, void*, void*, void*)>(target)(self, nullptr, function, params);
#endif
    return true;
}

// ---- references to other objects ----

template<class T> struct TSubclassOf {
    UClass* Class;
    UClass* Get() const { return Class; }
    operator UClass*() const { return Class; }
};

// Get() does not check the serial number, so a destroyed object's slot may hold a newer
// object. Check it with IsA before you use it.
template<class T> struct TWeakObjectPtr {
    std::int32_t ObjectIndex;
    std::int32_t SerialNumber;
    T* Get() const { return SerialNumber ? reinterpret_cast<T*>(ObjectByIndex(ObjectIndex)) : nullptr; }
};

template<class T> struct TScriptInterface {
    UObject* Object;
    void* Interface;
};

// The kinds below keep their size so that everything around them lines up. Their insides are not read.
template<class T, int Size> struct TSoftObjectPtr { unsigned char opaque[Size]; };
template<class T, int Size> struct TSoftClassPtr { unsigned char opaque[Size]; };
template<class T, int Size> struct TLazyObjectPtr { unsigned char opaque[Size]; };
template<class K, class V, int Size> struct TMap { unsigned char opaque[Size]; };
template<class T, int Size> struct TSet { unsigned char opaque[Size]; };
template<class T, int Size> struct TFieldPath { unsigned char opaque[Size]; };
)SDK";
}
