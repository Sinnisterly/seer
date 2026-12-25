// A fake game in this program's own memory: names, an object table, and ProcessEvent.
#include <windows.h>  // first, so its macros are live while the SDK is read
#include "sdk/SDK.hpp"
#include "expected.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace seer_sdk;

#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)

void RunOnGameThread();  // example.cpp

namespace {
constexpr std::size_t P = sizeof(void*);
unsigned char image[0x1000];
unsigned char pool[0x4000];
std::size_t pool_used = 2;

struct Name { std::uint32_t id, number; };
Name name(const char* text)
{
    const std::size_t length = std::strlen(text), at = pool_used;
    const std::uint16_t header = static_cast<std::uint16_t>(length << 6);
    std::memcpy(pool + at, &header, 2);
    std::memcpy(pool + at + 2, text, length);
    pool_used += (2 + length + 1) & ~std::size_t(1);
    return { static_cast<std::uint32_t>(at / 2), 0 };
}

struct Call { std::string object, function; std::vector<unsigned char> params; };
std::vector<Call> calls;
std::wstring seen_label;
int items_data[3] = { 7, 8, 9 };

struct Object
{
    virtual void a() {}
    virtual void b() {}
    virtual void c() {}
    virtual void ProcessEvent(void* function, void* params);  // index 3, thiscall on x86
    std::int32_t flags = 0, index = 0;
    Object* cls = nullptr;
    Name fname{};
    Object* outer = nullptr;
    Object* super = nullptr;  // only meaningful for classes
    unsigned char data[0x400] = {};
};
static_assert(sizeof(Name) == 8);

void Object::ProcessEvent(void* function, void* params)
{
    Call call{ NameOf(this), NameOf(function), {} };
    auto* p = static_cast<unsigned char*>(params);
    if (call.function == "K2_GetActorLocation") {
        const float v[3] = { 1, 2, 3 };
        call.params.assign(p, p + 12);
        std::memcpy(p, v, 12);
    } else if (call.function == "SetHealth") {
        call.params.assign(p, p + 5);
    } else if (call.function == "Inspect") {
        const std::int32_t count = 42;
        std::memcpy(p, &count, 4);
        seen_label = reinterpret_cast<const FString*>(p + 8)->ToWString();
        TArray<std::int32_t> items{ items_data, 3, 3 };
        std::memcpy(p + 8 + sizeof(FString), &items, sizeof(items));
        const float result = 2.5f;
        std::memcpy(p + 8 + sizeof(FString) + sizeof(items), &result, 4);
    } else if (call.function == "Toggle") {
        call.params.assign(p, p + 8);
        const std::uint32_t result = 2;
        std::memcpy(p + 4, &result, 4);
    } else if (call.function == "Add") {
        std::int32_t a, b;
        std::memcpy(&a, p, 4);
        std::memcpy(&b, p + 4, 4);
        const std::int32_t sum = a + b;
        std::memcpy(p + 8, &sum, 4);
    }
    calls.push_back(call);
}

std::vector<Object*> table;
Object* make(const char* text, Object* cls, Object* outer)
{
    Object* o = new Object;
    o->index = static_cast<std::int32_t>(table.size());
    o->cls = cls, o->outer = outer, o->fname = name(text);
    table.push_back(o);
    return o;
}
template<class T> void put(void* at, std::size_t offset, const T& v) { std::memcpy(static_cast<char*>(at) + offset, &v, sizeof(v)); }
}

int main()
{
    Object* package_class = make("Package", nullptr, nullptr);
    Object* class_class = make("Class", nullptr, nullptr);
    Object* function_class = make("Function", class_class, nullptr);
    Object* engine = make("/Script/Engine", package_class, nullptr);
    auto cls = [&](const char* text, Object* super) {
        Object* c = make(text, class_class, engine);
        c->super = super;
        return c;
    };
    Object* actor = cls("Actor", nullptr);
    Object* pawn_class = cls("Pawn", actor);
    Object* controller = cls("Controller", actor);
    Object* player_controller = cls("PlayerController", controller);
    Object* math = cls("Math", nullptr);
    Object* world_class = cls("World", nullptr);
    for (const char* f : { "K2_GetActorLocation", "SetHealth", "Inspect", "Toggle", "Reset" }) make(f, function_class, actor);
    make("Add", function_class, math);
    make("Default__Math", math, engine);
    make("Default__PlayerController", player_controller, engine);
    Object* my_pawn = make("BP_Hero", pawn_class, engine);
    Object* my_controller = make("PC", player_controller, engine);
    Object* world = make("Level", world_class, engine);

    // The object table: chunks of 4 behind FUObjectArray.
    std::vector<std::vector<unsigned char>> chunks;
    std::vector<unsigned char*> chunk_list;
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (i % 4 == 0) chunks.emplace_back(4 * at::item, 0);
        put(chunks.back().data(), (i % 4) * at::item, table[i]);
    }
    for (auto& c : chunks) chunk_list.push_back(c.data());
    put(image, 0x100 + 0x10, chunk_list.data());
    put(image, 0x100 + 0x10 + 2 * P + 4, static_cast<std::int32_t>(table.size()));
    put(image, 0x400 + 0x10, static_cast<unsigned char*>(pool));
    put(image, 0x800, world);

    CHECK(Init(image));
    CHECK(ObjectCount() == static_cast<std::int32_t>(table.size()));
    CHECK(reinterpret_cast<void*>(GetWorld()) == world);
    CHECK(reinterpret_cast<void*>(AActor::StaticClass()) == actor);
    CHECK(reinterpret_cast<void*>(APlayerController::StaticClass()) == player_controller);
    CHECK(reinterpret_cast<void*>(FindObject("/Script/Engine.Pawn")) == pawn_class);
    CHECK(reinterpret_cast<void*>(FindFirst<APlayerController>()) == my_controller);
    auto* object = reinterpret_cast<UObject*>(my_pawn);
    CHECK(object->GetName() == "BP_Hero" && object->GetFullName() == "/Script/Engine.BP_Hero");
    CHECK(IsA<AActor>(object) && !IsA<AController>(object));

    // Fields read the bytes at the offsets the type list gave.
    put(my_pawn, at::Position + 4, 12.5f);
    put(my_pawn, at::Health, 77.0f);
    put(my_pawn, at::Health_2, std::int32_t(5));
    put(my_pawn, at::class_, std::int32_t(6));
    put(my_pawn, at::FVector_, std::int32_t(9));
    put(my_pawn, at::bits, std::uint8_t(0x11));
    put(my_pawn, at::bits + 1, std::uint8_t(0x02));
    put(my_pawn, at::bits + 3, std::uint8_t(0x04));
    put(my_pawn, at::Armor, std::int32_t(31));
    put(my_pawn, at::Speed, 4.0f);
    put(my_pawn, at::Slots + 8, std::int32_t(3));
    put(my_pawn, at::Tag, name("Hero"));
    put(my_pawn, at::Tag + 4, std::uint32_t(3));
    static wchar_t text[] = L"Ren\u00e9";
    put(my_pawn, at::Label, TArray<wchar_t>{ text, 5, 5 });
    static unsigned char loose[32] = {}, wide[64] = {};
    put(loose, 16, std::int32_t(21));
    put(wide, 32 + 0x10, std::int32_t(22));
    put(my_pawn, at::Loose, TArray<unsigned char>{ loose, 2, 2 });
    put(my_pawn, at::Wide, TArray<unsigned char>{ wide, 2, 2 });
    put(my_pawn, at::Buddy, std::int32_t(my_controller->index));
    put(my_pawn, at::Buddy + 4, std::int32_t(1));
    put(my_pawn, at::State, std::uint8_t(1));
    put(my_controller, at::Pawn, my_pawn);

    auto* pawn = reinterpret_cast<APawn*>(my_pawn);
    CHECK(pawn->Position.Y == 12.5f);
    CHECK(pawn->Health == 77.0f && pawn->Health_2 == 5 && pawn->class_ == 6 && pawn->FVector_2 == 9);
    CHECK(pawn->bHidden && pawn->bTick && pawn->bSecondByte && pawn->bHighBit);
    CHECK(pawn->Armor() == 31 && pawn->Speed == 4.0f);
    CHECK(pawn->Slots[2] == 3);
    CHECK(pawn->Tag.ToString() == "Hero_2");
    CHECK(pawn->Label.ToString() == "Ren\xc3\xa9");
    CHECK(pawn->Loose.Num() == 2 && pawn->Loose[1].Id == 21);
    CHECK(pawn->Wide[1].Id == 22);
    int seen = 0;
    for (auto& each : pawn->Loose) seen += each.Id;
    CHECK(seen == 21);
    CHECK(reinterpret_cast<void*>(pawn->Buddy.Get()) == my_controller);
    CHECK(pawn->State == EState::Running && EState::default_ != EState::TRUE_ && EState::Idle_2 != EState::Idle);
    CHECK(static_cast<std::int64_t>(EBig::High) == 76561198000000001);
    CHECK(reinterpret_cast<APlayerController*>(my_controller)->Pawn == pawn);

    // Calls put the right bytes in the parameter block and hand back the answers.
    const FVector where = pawn->K2_GetActorLocation();
    CHECK(where.X == 1 && where.Y == 2 && where.Z == 3);
    CHECK(calls.back().object == "BP_Hero" && calls.back().function == "K2_GetActorLocation");
    pawn->SetHealth(1.0f, true);
    CHECK((calls.back().params == std::vector<unsigned char>{ 0, 0, 0x80, 0x3F, 1 }));
    std::int32_t count = 0;
    TArray<std::int32_t> items{};
    CHECK(pawn->Inspect(count, FString(L"hi"), items) == 2.5f);
    CHECK(count == 42 && seen_label == L"hi" && items.Num() == 3 && items[2] == 9);
    CHECK(pawn->Toggle(true));
    CHECK((calls.back().params == std::vector<unsigned char>{ 1, 0, 0, 0, 0, 0, 0, 0 }));
    pawn->Reset();
    CHECK(calls.back().function == "Reset");
    CHECK(UMath::Add(2, 3) == 5);
    CHECK(calls.back().object == "Default__Math");
    // A function the game does not have is not called, and returns zero.
    const std::size_t before = calls.size();
    pawn->Health_3();
    CHECK(calls.size() == before);
    RunOnGameThread();
    CHECK(calls.back().function == "K2_GetActorLocation" && calls.size() == before + 1);
    return 0;
}
