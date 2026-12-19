#pragma once
#include <memory>

#include "loathe/engine.hpp"

namespace loathe::engines {

std::unique_ptr<Engine> make_native();
std::unique_ptr<Engine> make_unity_mono(void* mono_module);
std::unique_ptr<Engine> make_unity_il2cpp(void* gameassembly_module);
std::unique_ptr<Engine> make_unreal();
std::unique_ptr<Engine> make_godot();

}
