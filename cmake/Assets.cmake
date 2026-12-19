# Shared pieces that go inside every mod DLL, built once per build tree:
#   LOATHE_DASHBOARD_GZ  the web dashboard as one gzipped HTML file
#   LOATHE_BRIDGE_DLL    LoatheBridge.dll, the C# side for Unity Mono games
#   LOATHE_HARMONY_DLL   0Harmony.dll (from Deps.cmake)

set(LOATHE_SDK_DIR ${CMAKE_CURRENT_LIST_DIR}/.. CACHE INTERNAL "")
get_filename_component(LOATHE_SDK_DIR ${LOATHE_SDK_DIR} ABSOLUTE)

if(LOATHE_WITH_DASHBOARD)
  set(_dash ${LOATHE_SDK_DIR}/dashboard)
  set(LOATHE_DASHBOARD_GZ ${_dash}/dist/dashboard.html.gz)
  find_program(NPM_EXE NAMES npm npm.cmd)
  file(GLOB_RECURSE _dash_src CONFIGURE_DEPENDS
    ${_dash}/src/*.ts ${_dash}/src/*.tsx ${_dash}/src/*.css ${_dash}/src/*.svg)
  list(APPEND _dash_src ${_dash}/index.html ${_dash}/package.json ${_dash}/vite.config.ts)
  if(NPM_EXE)
    add_custom_command(
      OUTPUT ${LOATHE_DASHBOARD_GZ}
      COMMAND ${NPM_EXE} run build:embed
      WORKING_DIRECTORY ${_dash}
      DEPENDS ${_dash_src}
      COMMENT "Building the web dashboard"
      VERBATIM)
  elseif(NOT EXISTS ${LOATHE_DASHBOARD_GZ})
    message(FATAL_ERROR "npm was not found and ${LOATHE_DASHBOARD_GZ} does not exist. Install Node 20+ or set LOATHE_WITH_DASHBOARD=OFF.")
  endif()
  add_custom_target(loathe_dashboard DEPENDS ${LOATHE_DASHBOARD_GZ})
endif()

if(LOATHE_WITH_MANAGED)
  set(_mdir ${LOATHE_SDK_DIR}/managed/LoatheBridge)
  set(LOATHE_BRIDGE_DLL ${CMAKE_BINARY_DIR}/loathe_assets/LoatheBridge.dll)
  file(GLOB _cs CONFIGURE_DEPENDS ${_mdir}/*.cs)
  find_program(MCS_EXE NAMES mcs)
  find_program(DOTNET_EXE NAMES dotnet dotnet.exe)
  # A stand-in for UnityEngine.CoreModule so the bridge can subclass MonoBehaviour.
  # Reference only: it is never embedded, the game's real module is used at runtime.
  set(_stub_src ${LOATHE_SDK_DIR}/managed/stubs/UnityEngine.CoreModule.cs)
  set(_stub_dll ${CMAKE_BINARY_DIR}/loathe_assets/stubs/UnityEngine.CoreModule.dll)
  if(MCS_EXE)
    add_custom_command(
      OUTPUT ${LOATHE_BRIDGE_DLL}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/loathe_assets/stubs
      COMMAND ${MCS_EXE} -target:library -nologo -out:${_stub_dll} ${_stub_src}
      COMMAND ${MCS_EXE} -target:library -optimize+ -langversion:7.2 -nologo -warn:4
              -r:System.dll -r:System.Core.dll -r:${LOATHE_HARMONY_DLL} -r:${_stub_dll} -out:${LOATHE_BRIDGE_DLL} ${_cs}
      DEPENDS ${_cs} ${_stub_src} ${LOATHE_HARMONY_DLL}
      COMMENT "Building LoatheBridge.dll with mcs"
      VERBATIM)
  elseif(DOTNET_EXE)
    add_custom_command(
      OUTPUT ${LOATHE_BRIDGE_DLL}
      COMMAND ${DOTNET_EXE} build ${LOATHE_SDK_DIR}/managed/stubs/UnityStub.csproj -c Release -nologo -v q
              -p:OutDir=${CMAKE_BINARY_DIR}/loathe_assets/stubs/
      COMMAND ${DOTNET_EXE} build ${_mdir}/LoatheBridge.csproj -c Release -nologo -v q
              -p:HarmonyPath=${LOATHE_HARMONY_DLL} -p:UnityStubPath=${_stub_dll} -p:OutDir=${CMAKE_BINARY_DIR}/loathe_assets/
      DEPENDS ${_cs} ${_stub_src} ${LOATHE_HARMONY_DLL}
      COMMENT "Building LoatheBridge.dll with dotnet"
      VERBATIM)
  else()
    message(FATAL_ERROR "LOATHE_WITH_MANAGED needs mcs (Mono) or the dotnet SDK to build the C# bridge.")
  endif()
  add_custom_target(loathe_bridge DEPENDS ${LOATHE_BRIDGE_DLL})
endif()
