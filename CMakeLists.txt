cmake_minimum_required(VERSION 3.25)
project(Seer VERSION 0.5.0 LANGUAGES C CXX)

# The SDK can be built on its own (examples, tests) or pulled into a mod menu
# repo with FetchContent / add_subdirectory. Mods then call loathe_add_mod().
# project() only takes numbers, so the pre-release suffix is added here.
set(LOATHE_SDK_VERSION ${PROJECT_VERSION}-beta.1 CACHE INTERNAL "")
set(LOATHE_SDK_VERSION_MAJOR ${PROJECT_VERSION_MAJOR} CACHE INTERNAL "")
set(LOATHE_SDK_VERSION_MINOR ${PROJECT_VERSION_MINOR} CACHE INTERNAL "")
set(LOATHE_SDK_VERSION_PATCH ${PROJECT_VERSION_PATCH} CACHE INTERNAL "")

set(LOATHE_HOOK_BACKEND "minhook" CACHE STRING "Hook library: minhook or safetyhook")
set_property(CACHE LOATHE_HOOK_BACKEND PROPERTY STRINGS minhook safetyhook)
option(LOATHE_WITH_MANAGED "Build the C# bridge and fetch Harmony (Unity Mono games)" OFF)
option(LOATHE_WITH_DASHBOARD "Embed the web dashboard (needs Node.js the first time)" ON)

# Only used when this repo is the top-level project (the example builds).
set(LOATHE_PROXY "version" CACHE STRING "Example builds: version, dinput8, winmm, dxgi or d3d9")
set(LOATHE_GAMES "example-native" CACHE STRING "Example builds: game folders from games/, separated by ;")
option(LOATHE_ANY_GAME "Example builds: universal mode, attach to any exe and detect the engine" OFF)
option(LOATHE_BUILD_TESTS "Build the test host exe" ${PROJECT_IS_TOP_LEVEL})

if(LOATHE_HOOK_BACKEND STREQUAL "safetyhook")
  set(CMAKE_CXX_STANDARD 23)
else()
  set(CMAKE_CXX_STANDARD 20)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
  message(FATAL_ERROR "Seer builds Windows DLLs. Use a MinGW preset or Visual Studio.")
endif()
if(MSVC)
  enable_language(ASM_MASM)
else()
  enable_language(ASM)
endif()

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(Deps)
include(Assets)
include(LoatheMod)

add_subdirectory(runtime)

if(PROJECT_IS_TOP_LEVEL)
  set(_managed "")
  if(LOATHE_WITH_MANAGED)
    set(_managed MANAGED)
  endif()
  set(_any "")
  if(LOATHE_ANY_GAME)
    set(_any ANY_GAME)
  endif()
  # The universal build answers to every proxy name, so one file works in any game.
  set(_proxy ${LOATHE_PROXY})
  if(LOATHE_ANY_GAME AND LOATHE_PROXY STREQUAL "version")
    set(_proxy any)
  endif()
  loathe_add_mod(seer
    PROXY ${_proxy}
    GAMES ${LOATHE_GAMES}
    ${_managed} ${_any}
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/out)
  if(LOATHE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/host)
  endif()
  message(STATUS "Seer: ${LOATHE_PROXY}.dll, games: ${LOATHE_GAMES}, hooks: ${LOATHE_HOOK_BACKEND}, managed: ${LOATHE_WITH_MANAGED}, any game: ${LOATHE_ANY_GAME}")
endif()
