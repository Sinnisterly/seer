#pragma once
// il2cpp.h, script.json and stringliteral.json, in the layout Il2CppDumper's IDA and Ghidra scripts read.
#include "self/writers.hpp"

namespace loathe::self {

// A name C and the disassemblers accept: "List`1" -> "List_1".
std::string c_name(std::string_view name);

// facts: Il2cppEngine::dump_facts(). Types carry extra "c_name", "c_base" and fields "c_type".
std::unique_ptr<Writer> make_il2cpp_writer(const std::filesystem::path& dump, const json& facts);

}
