# The runtime is an object library so every mod DLL gets all of it, DllMain
# helpers and static registrations included.
file(GLOB_RECURSE _src CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
list(FILTER _src EXCLUDE REGEX "/src/mod/")

add_library(loathe_runtime OBJECT ${_src})
add_library(loathe::runtime ALIAS loathe_runtime)
# PUBLIC, so a mod project that pulls Seer in does not have to set the standard itself.
target_compile_features(loathe_runtime PUBLIC cxx_std_${CMAKE_CXX_STANDARD})
target_include_directories(loathe_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(loathe_runtime PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
  LOATHE_SDK_VERSION_STR="${LOATHE_SDK_VERSION}")
target_link_libraries(loathe_runtime PUBLIC nlohmann_json::nlohmann_json Zydis loathe_lua ws2_32 shlwapi shell32 ole32 psapi bcrypt)
set_target_properties(loathe_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(LOATHE_HOOK_BACKEND STREQUAL "safetyhook")
  target_link_libraries(loathe_runtime PUBLIC safetyhook::safetyhook)
  target_compile_definitions(loathe_runtime PUBLIC LOATHE_HOOKS_SAFETYHOOK=1)
else()
  target_link_libraries(loathe_runtime PUBLIC loathe_minhook)
  target_compile_definitions(loathe_runtime PUBLIC LOATHE_HOOKS_MINHOOK=1)
endif()

if(MSVC)
  target_compile_options(loathe_runtime PUBLIC /utf-8 /W4 /permissive- /Zi /EHsc)
else()
  target_compile_options(loathe_runtime PUBLIC -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-cast-function-type)
endif()

# The standalone in-game menu (Dear ImGui over DX9, DX11, DX12 or OpenGL). A separate object
# library so mods that ship their own ImGui can leave it out (NO_OVERLAY) without
# two copies of ImGui in one DLL. It registers itself with the runtime when linked.
add_library(loathe_overlay OBJECT ${CMAKE_CURRENT_SOURCE_DIR}/overlay/overlay.cpp ${CMAKE_CURRENT_SOURCE_DIR}/overlay/window.cpp)
# The menu window draws on its own thread, so ImGui's current context is per thread where one is set.
target_include_directories(loathe_imgui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/overlay)
target_compile_definitions(loathe_imgui PUBLIC IMGUI_USER_CONFIG="seer_imconfig.hpp")
# The menu reads its pictures with Windows Imaging and checks a font with GDI.
target_link_libraries(loathe_imgui PUBLIC windowscodecs ole32 gdi32)
target_include_directories(loathe_overlay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(loathe_overlay PRIVATE loathe_runtime loathe_imgui)
set_target_properties(loathe_overlay PROPERTIES POSITION_INDEPENDENT_CODE ON)
