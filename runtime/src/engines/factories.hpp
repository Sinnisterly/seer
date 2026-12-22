#pragma once
#include <memory>

#include "loathe/engine.hpp"

namespace loathe::engines {

std::unique_ptr<Engine> make_native();
std::unique_ptr<Engine> make_unity_mono(void* mono_module);
std::unique_ptr<Engine> make_unity_il2cpp(void* gameassembly_module);
std::unique_ptr<Engine> make_unreal();
std::unique_ptr<Engine> make_godot();
std::unique_ptr<Engine> make_godot_script(std::unique_ptr<Engine> memory);  // Godot 4.1+, or memory itself when the exe has no interface
std::unique_ptr<Engine> make_dotnet(const std::string& label);  // CoreCLR: Godot C# and other .NET games
bool has_dotnet();  // .NET runtime files next to the game, or .NET already loaded

}
