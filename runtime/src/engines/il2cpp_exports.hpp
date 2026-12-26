#pragma once
// Finds the il2cpp functions of a game, also when GameAssembly.dll does not export them.
#include <windows.h>

#include <string>
#include <vector>

namespace loathe::engines::il2cpp {

struct Function
{
    const char* name;    // without "il2cpp_"
    void** to;
    bool required;
};

// Fills in what it can and logs how. Returns the required names that are still missing, "" if none.
std::string find(HMODULE game_assembly, const std::vector<Function>& functions);

}
