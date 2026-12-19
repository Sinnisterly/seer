#pragma once
// Struct and type metadata for native games, so the explorer can show
// "Player.health = 87.5" instead of raw bytes.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace loathe::symbols {

enum class Type { I8, U8, I16, U16, I32, U32, I64, U64, F32, F64, Bool, Ptr, CStr, WStr, Bytes };

struct Field
{
    std::string name;
    uint32_t offset = 0;
    Type type = Type::I32;
    uint32_t size = 0;  // only for Bytes and strings
};

struct Struct
{
    std::string name;
    uint32_t size = 0;
    std::vector<Field> fields;
};

void add(Struct s);  // replaces a struct with the same name
const Struct* find(std::string_view name);
std::vector<std::string> names();
void load_from(const json& section);  // "structs" in mod_offsets.json

size_t type_size(Type t);
const char* type_name(Type t);
std::optional<Type> type_from(std::string_view name);

json read_value(uintptr_t addr, Type t, uint32_t size = 0);  // null when unreadable
bool write_value(uintptr_t addr, Type t, const json& value);

}
