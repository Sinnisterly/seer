#include "engines/unreal_signature.hpp"

using loathe::engines::unreal_sdk::signature;
int main()
{
    if (signature("Test", {{"float", "Local", 1, 0}, {"int", "In", 1, 0x80},
        {"bool", "ReturnValue", 1, 0x580}, {"float", "Output", 2, 0x180}})
        != "bool Test(int In, out float Output[2])") return 1;
    if (signature("F", {{"T", "A", 1, 0x8000182}}) != "void F(const ref T A)") return 2;
    if (!signature("F", {{"T", "A", 1, 0x400}}).empty()) return 3;
    if (!signature("F", {{"T", "A", 1, 0x480}, {"T", "B", 1, 0x480}}).empty()) return 4;
    if (!signature("F", {{"T", "Local", 1, 0}}).empty()) return 5;
    return 0;
}
