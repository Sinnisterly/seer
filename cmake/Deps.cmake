# Third party code, fetched at configure time and pinned to immutable revisions or archive digests.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# nlohmann/json, header only.
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  DOWNLOAD_EXTRACT_TIMESTAMP ON)
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# Zydis decodes instructions for string xrefs, callers and callees.
FetchContent_Declare(zydis
  GIT_REPOSITORY https://github.com/zyantific/zydis.git
  GIT_TAG a2278f1d254e492f6a6b39f6cb5d1f5d515659dc  # v4.1.1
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
    GIT_TAG c3f3f306a0f12d1811c0b713ad2ed2a8ddc6cf55  # v0.6.9
    )
  set(SAFETYHOOK_FETCH_ZYDIS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(safetyhook)
else()
  # MinHook is plain C. We build its sources ourselves so it works the same on MinGW and MSVC.
  FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG c3fcafdc10146beb5919319d0683e44e3c30d537  # v1.3.4
    )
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

# Lua, for scripts in menus. Built as C++ so that a Lua error unwinds C++ objects properly, and
# without its file, process, loader and debug libraries, so that code is not in the DLL at all.
FetchContent_Declare(lua
  URL https://www.lua.org/ftp/lua-5.4.9.tar.gz
  URL_HASH SHA256=2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6  # as published on lua.org/ftp
  )
FetchContent_GetProperties(lua)
if(NOT lua_POPULATED)
  FetchContent_Populate(lua)
endif()
set(_lua lapi lauxlib lbaselib lcode lcorolib lctype ldebug ldo ldump lfunc lgc llex lmathlib lmem lobject lopcodes
  lparser lstate lstring lstrlib ltable ltablib ltm lundump lutf8lib lvm lzio)
list(TRANSFORM _lua PREPEND ${lua_SOURCE_DIR}/src/)
list(TRANSFORM _lua APPEND .c)
set_source_files_properties(${_lua} PROPERTIES LANGUAGE CXX)
add_library(loathe_lua STATIC ${_lua})
target_include_directories(loathe_lua PUBLIC ${lua_SOURCE_DIR}/src)
set_target_properties(loathe_lua PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(loathe_lua PRIVATE /w /EHsc)
else()
  target_compile_options(loathe_lua PRIVATE -w)
endif()

# Header files only, for the Vulkan overlay. vulkan-1.dll comes with the graphics driver.
FetchContent_Declare(vulkan_headers
  GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
  GIT_TAG b379292b2ab6df5771ba9870d53cf8b2c9295daf  # vulkan-sdk-1.3.290.0
  )
FetchContent_GetProperties(vulkan_headers)
if(NOT vulkan_headers_POPULATED)
  FetchContent_Populate(vulkan_headers)
endif()

# Dear ImGui for the standalone in-game menu (DX9, DX11, DX12, Vulkan and OpenGL). The DX11 and DX12
# backends' one link-time import (D3DCompile) is rewritten to a runtime-loaded copy, so the
# proxy DLL never imports d3dcompiler, d3d11 or opengl32 itself.
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG f5befd2d29e66809cd1110a152e375a7f1981f06  # v1.91.9b
  )
FetchContent_GetProperties(imgui)
if(NOT imgui_POPULATED)
  FetchContent_Populate(imgui)
endif()
set(_imgui_dx11 ${CMAKE_BINARY_DIR}/loathe_imgui/imgui_impl_dx11.cpp)
file(READ ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp _dx11)
string(REPLACE "#pragma comment(lib, \"d3dcompiler\")" "" _dx11 "${_dx11}")
string(REPLACE "D3DCompile(" "loathe_D3DCompile(" _dx11 "${_dx11}")
string(REPLACE "#include <d3dcompiler.h>" "#include <d3dcompiler.h>\nextern \"C\" HRESULT WINAPI loathe_D3DCompile(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);" _dx11 "${_dx11}")
file(CONFIGURE OUTPUT ${_imgui_dx11} CONTENT "${_dx11}" @ONLY)
# The DX12 backend gets the same D3DCompile rewrite. It already loads d3d12.dll at runtime.
set(_imgui_dx12 ${CMAKE_BINARY_DIR}/loathe_imgui/imgui_impl_dx12.cpp)
file(READ ${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.cpp _dx12)
string(REPLACE "#pragma comment(lib, \"d3dcompiler\")" "" _dx12 "${_dx12}")
string(REPLACE "D3DCompile(" "loathe_D3DCompile(" _dx12 "${_dx12}")
string(REPLACE "#include <d3dcompiler.h>" "#include <d3dcompiler.h>\nextern \"C\" HRESULT WINAPI loathe_D3DCompile(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);" _dx12 "${_dx12}")
# MinGW's d3d12.h has no PFN_D3D12_SERIALIZE_ROOT_SIGNATURE typedef.
string(REPLACE "PFN_D3D12_SERIALIZE_ROOT_SIGNATURE" "loathe_PFN_SERIALIZE_RS" _dx12 "${_dx12}")
string(REPLACE "#include <d3d12.h>" "#include <d3d12.h>\ntypedef HRESULT(WINAPI* loathe_PFN_SERIALIZE_RS)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);" _dx12 "${_dx12}")
string(REPLACE "#include \"imgui_impl_dx12.h\"" "#include \"${imgui_SOURCE_DIR}/backends/imgui_impl_dx12.h\"" _dx12 "${_dx12}")
file(CONFIGURE OUTPUT ${_imgui_dx12} CONTENT "${_dx12}" @ONLY)
# The Win32 backend calls dwmapi for an optional see-through window helper we never use.
# Stub it out so the DLL does not import dwmapi.dll.
set(_imgui_win32 ${CMAKE_BINARY_DIR}/loathe_imgui/imgui_impl_win32.cpp)
file(READ ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp _w32)
string(REPLACE "void ImGui_ImplWin32_EnableAlphaCompositing(void* hwnd)\n{" "void ImGui_ImplWin32_EnableAlphaCompositing(void*) {}\n#if 0\nstatic void loathe_unused_alpha(void* hwnd)\n{" _w32 "${_w32}")
string(REPLACE "        ::DwmEnableBlurBehindWindow((HWND)hwnd, &bb);\n    }\n}" "        ::DwmEnableBlurBehindWindow((HWND)hwnd, &bb);\n    }\n}\n#endif" _w32 "${_w32}")
string(REPLACE "#include \"imgui_impl_win32.h\"" "#include \"${imgui_SOURCE_DIR}/backends/imgui_impl_win32.h\"" _w32 "${_w32}")
file(CONFIGURE OUTPUT ${_imgui_win32} CONTENT "${_w32}" @ONLY)
add_library(loathe_imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${_imgui_win32} ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp ${_imgui_dx11}
  ${imgui_SOURCE_DIR}/backends/imgui_impl_dx9.cpp ${_imgui_dx12}
  ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(loathe_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${vulkan_headers_SOURCE_DIR}/include)
# WIDL_EXPLICIT_AGGREGATE_RETURNS: MinGW's d3d12.h then returns structs the way Windows does.
target_compile_definitions(loathe_imgui PUBLIC WIDL_EXPLICIT_AGGREGATE_RETURNS IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS IMGUI_IMPL_VULKAN_NO_PROTOTYPES IMGUI_IMPL_WIN32_DISABLE_GAMEPAD
  IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS)
set_target_properties(loathe_imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
  target_compile_options(loathe_imgui PRIVATE -w)
endif()

# Lib.Harmony for Unity Mono games. Only the net472 build goes in the DLL.
if(LOATHE_WITH_MANAGED)
  set(_harmony_ver 2.4.1)
  set(_harmony_pkg ${CMAKE_BINARY_DIR}/_deps/lib.harmony.${_harmony_ver}.nupkg)
  set(LOATHE_HARMONY_DLL ${CMAKE_BINARY_DIR}/_deps/harmony/lib/net472/0Harmony.dll CACHE INTERNAL "")
  if(NOT EXISTS ${LOATHE_HARMONY_DLL})
    file(DOWNLOAD https://api.nuget.org/v3-flatcontainer/lib.harmony/${_harmony_ver}/lib.harmony.${_harmony_ver}.nupkg
      ${_harmony_pkg} EXPECTED_HASH SHA256=ff0183a1f27167f3543a0e095b4930a96c833ce783453e85a1e8a8ed33cd2f6d
      STATUS _st TLS_VERIFY ON)
    list(GET _st 0 _code)
    if(NOT _code EQUAL 0)
      message(FATAL_ERROR "Could not download Lib.Harmony ${_harmony_ver}: ${_st}")
    endif()
    file(ARCHIVE_EXTRACT INPUT ${_harmony_pkg} DESTINATION ${CMAKE_BINARY_DIR}/_deps/harmony PATTERNS lib/net472/0Harmony.dll)
  endif()
  file(SHA256 "${LOATHE_HARMONY_DLL}" _harmony_hash)
  if(NOT _harmony_hash STREQUAL "353daafec180bb8e7bbe4da78f2a7cdc78067392e3a4e79dc8e7af295f2371e6")
    message(FATAL_ERROR "Lib.Harmony DLL digest mismatch. Check the build cache.")
  endif()
endif()
