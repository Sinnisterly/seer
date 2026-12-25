#pragma once
#include <cstddef>
#include <string>

namespace loathe::overlay {

// ImGui tells tabs apart by ID, and two tabs may share a name, so the ID is the position.
inline std::string tab_label(const std::string& name, size_t index)
{
    return name + "###tab" + std::to_string(index);
}

}
