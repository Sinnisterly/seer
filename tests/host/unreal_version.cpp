// The engine's version text and Unreal 3's own texts, in made-up memory.
#include "self/self.hpp"

#include <cstdio>
#include <string>

using namespace loathe;

namespace {
std::vector<scan::Range> range(const std::wstring& s)
{
    const auto a = reinterpret_cast<uintptr_t>(s.data());
    return { { a, a + s.size() * sizeof(wchar_t) } };
}
}

int main()
{
    int failed = 0;
    auto check = [&](bool ok, const char* what) {
        if (ok) return;
        printf("failed: %s\n", what);
        failed = 1;
    };
    const std::wstring ue5 = L"x++UE5+Release-5.1\0", ue4 = L"++UE4+Release-4.25Plus", junk = L"++UE4+Release-abc";
    check(self::unreal_release_in(range(ue5)) == "5.1", "UE5 version text");
    check(self::unreal_release_in(range(ue4)) == "4.25", "UE4 version text");
    check(self::unreal_release_in(range(junk)).empty(), "not a version");
    const std::wstring ue3 = L"SOFTWARE\\UnrealEngine3 Hardcoded name '%s' at index %i was duplicated";
    check(self::unreal3_in(range(ue3)), "Unreal 3");
    check(!self::unreal3_in(range(ue3 + L"++UE4+Release-4.0")), "early Unreal 4 has the same texts");
    check(!self::unreal3_in(range(ue4)), "no Unreal 3 texts");

    return failed;
}
