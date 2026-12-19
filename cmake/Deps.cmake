# Third party code, fetched at configure time and pinned to a tag.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# nlohmann/json, header only.
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# Zydis decodes instructions for string xrefs, callers and callees.
FetchContent_Declare(zydis
  GIT_REPOSITORY https://github.com/zyantific/zydis.git
  GIT_TAG v4.1.1
  GIT_SHALLOW ON
  GIT_SUBMODULES_RECURSE ON
  OVERRIDE_FIND_PACKAGE)  # SafetyHook calls find_package(Zydis); give it this copy
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(ZYAN_SYSTEM_ZYCORE OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(zydis)

if(LOATHE_HOOK_BACKEND STREQUAL "safetyhook")
  FetchContent_Declare(safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG v0.6.9
    GIT_SHALLOW ON)
  set(SAFETYHOOK_FETCH_ZYDIS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(safetyhook)
else()
  # MinHook is plain C. We build its sources ourselves so it works the same on MinGW and MSVC.
  FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG v1.3.4
    GIT_SHALLOW ON)
  FetchContent_GetProperties(minhook)
  if(NOT minhook_POPULATED)
    FetchContent_Populate(minhook)
  endif()
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_hde ${minhook_SOURCE_DIR}/src/hde/hde64.c)
  else()
    set(_hde ${minhook_SOURCE_DIR}/src/hde/hde32.c)
  endif()
  add_library(loathe_minhook STATIC
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${_hde})
  target_include_directories(loathe_minhook PUBLIC ${minhook_SOURCE_DIR}/include)
  set_target_properties(loathe_minhook PROPERTIES POSITION_INDEPENDENT_CODE ON)
  if(NOT MSVC)
    target_compile_options(loathe_minhook PRIVATE -w)
  endif()
endif()

# Lib.Harmony for Unity Mono games. Only the net472 build goes in the DLL.
if(LOATHE_WITH_MANAGED)
  set(_harmony_ver 2.4.1)
  set(_harmony_pkg ${CMAKE_BINARY_DIR}/_deps/lib.harmony.${_harmony_ver}.nupkg)
  set(LOATHE_HARMONY_DLL ${CMAKE_BINARY_DIR}/_deps/harmony/lib/net472/0Harmony.dll)
  if(NOT EXISTS ${LOATHE_HARMONY_DLL})
    file(DOWNLOAD https://api.nuget.org/v3-flatcontainer/lib.harmony/${_harmony_ver}/lib.harmony.${_harmony_ver}.nupkg
      ${_harmony_pkg} STATUS _st TLS_VERIFY ON)
    list(GET _st 0 _code)
    if(NOT _code EQUAL 0)
      message(FATAL_ERROR "Could not download Lib.Harmony ${_harmony_ver}: ${_st}")
    endif()
    file(ARCHIVE_EXTRACT INPUT ${_harmony_pkg} DESTINATION ${CMAKE_BINARY_DIR}/_deps/harmony PATTERNS lib/net472/0Harmony.dll)
  endif()
endif()
