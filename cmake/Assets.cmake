# Shared pieces that go inside every mod DLL, built once per build tree:
#   LOATHE_DASHBOARD_GZ  the web dashboard as one gzipped HTML file
#   LOATHE_DASHBOARD_CSP the Content Security Policy that goes with that file
#   LOATHE_BRIDGE_DLL    LoatheBridge.dll, the C# side for Unity Mono games
#   LOATHE_BRIDGE_NET_DLL LoatheBridgeNet.dll, the same code built for .NET games (Godot C# and others)
#   LOATHE_HARMONY_DLL   0Harmony.dll (from Deps.cmake)
# They are cached because loathe_add_mod() also runs in projects that include Seer,
# where plain variables from this folder are not visible.

set(LOATHE_SDK_DIR ${CMAKE_CURRENT_LIST_DIR}/.. CACHE INTERNAL "")
get_filename_component(LOATHE_SDK_DIR ${LOATHE_SDK_DIR} ABSOLUTE)

if(LOATHE_WITH_DASHBOARD)
  set(_dash ${LOATHE_SDK_DIR}/dashboard)
  set(LOATHE_DASHBOARD_GZ ${_dash}/dist/dashboard.html.gz CACHE INTERNAL "")
  set(LOATHE_DASHBOARD_CSP ${_dash}/dist/dashboard.csp CACHE INTERNAL "")
  find_program(NPM_EXE NAMES npm npm.cmd)
  file(GLOB_RECURSE _dash_src CONFIGURE_DEPENDS
    ${_dash}/src/*.ts ${_dash}/src/*.tsx ${_dash}/src/*.css ${_dash}/src/*.svg)
  list(APPEND _dash_src ${_dash}/index.html ${_dash}/package.json ${_dash}/vite.config.ts
    ${_dash}/package-lock.json ${_dash}/tsconfig.json ${_dash}/scripts/embed.mjs ${_dash}/scripts/csp.mjs)
  if(NPM_EXE)
    # npm is a batch file on Windows. Run directly, it would end the build step before the next command.
    set(_npm ${NPM_EXE})
    if(CMAKE_HOST_WIN32)
      set(_npm cmd /c ${NPM_EXE})
    endif()
    # npm writes this file last, so it is older than the lock file only when packages are missing or out of date.
    set(_dash_modules ${_dash}/node_modules/.package-lock.json)
    add_custom_command(
      OUTPUT ${_dash_modules}
      COMMAND ${_npm} ci --no-audit --no-fund
      WORKING_DIRECTORY ${_dash}
      DEPENDS ${_dash}/package-lock.json
      COMMENT "Installing the dashboard's packages"
      VERBATIM)
    add_custom_command(
      OUTPUT ${LOATHE_DASHBOARD_GZ} ${LOATHE_DASHBOARD_CSP}
      COMMAND ${_npm} run build:embed
      WORKING_DIRECTORY ${_dash}
      DEPENDS ${_dash_src} ${_dash_modules}
      COMMENT "Building the web dashboard"
      VERBATIM)
  elseif(NOT EXISTS ${LOATHE_DASHBOARD_GZ} OR NOT EXISTS ${LOATHE_DASHBOARD_CSP})
    message(FATAL_ERROR "npm was not found and ${LOATHE_DASHBOARD_GZ} does not exist. Install Node 20.19 or 22.12+, or set LOATHE_WITH_DASHBOARD=OFF.")
  endif()
  add_custom_target(loathe_dashboard DEPENDS ${LOATHE_DASHBOARD_GZ} ${LOATHE_DASHBOARD_CSP})
endif()

if(LOATHE_WITH_MANAGED)
  set(_mdir ${LOATHE_SDK_DIR}/managed/LoatheBridge)
  set(LOATHE_BRIDGE_DLL ${CMAKE_BINARY_DIR}/loathe_assets/LoatheBridge.dll CACHE INTERNAL "")
  set(LOATHE_BRIDGE_NET_DLL ${CMAKE_BINARY_DIR}/loathe_assets/LoatheBridgeNet.dll CACHE INTERNAL "")
  file(GLOB _cs CONFIGURE_DEPENDS ${_mdir}/*.cs)
  # The .NET build leaves out the Unity overlay and Harmony (SEER_DOTNET).
  set(_cs_net ${_cs})
  list(FILTER _cs_net EXCLUDE REGEX "Overlay\\.cs$")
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
    add_custom_command(
      OUTPUT ${LOATHE_BRIDGE_NET_DLL}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/loathe_assets
      COMMAND ${MCS_EXE} -target:library -optimize+ -langversion:7.2 -nologo -warn:4 -define:SEER_DOTNET
              -r:System.dll -r:System.Core.dll -out:${LOATHE_BRIDGE_NET_DLL} ${_cs_net}
      DEPENDS ${_cs_net}
      COMMENT "Building LoatheBridgeNet.dll with mcs"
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
    add_custom_command(
      OUTPUT ${LOATHE_BRIDGE_NET_DLL}
      COMMAND ${DOTNET_EXE} build ${_mdir}/LoatheBridge.csproj -c Release -nologo -v q -p:SeerDotnet=true
              -p:HarmonyPath=${LOATHE_HARMONY_DLL} -p:UnityStubPath=${_stub_dll} -p:OutDir=${CMAKE_BINARY_DIR}/loathe_assets/
      DEPENDS ${_cs_net} ${LOATHE_BRIDGE_DLL}
      COMMENT "Building LoatheBridgeNet.dll with dotnet"
      VERBATIM)
  else()
    message(FATAL_ERROR "LOATHE_WITH_MANAGED needs mcs (Mono) or the dotnet SDK to build the C# bridge.")
  endif()
  add_custom_target(loathe_bridge DEPENDS ${LOATHE_BRIDGE_DLL} ${LOATHE_BRIDGE_NET_DLL})

  # SeerCode, the C# reader behind the code view: a separate program the DLL carries and writes
  # out only when someone opens C# code. It needs the dotnet SDK for its NuGet package.
  # LOATHE_HELPER_RC is the line a DLL or test exe adds to its .rc to carry it.
  set(LOATHE_HELPER_RC "" CACHE INTERNAL "")
  set(LOATHE_HELPER_DEPS "" CACHE INTERNAL "")
  if(DOTNET_EXE)
    set(LOATHE_HELPER_FILES SeerCode.exe SeerCode.exe.config ICSharpCode.Decompiler.dll System.Buffers.dll
        System.Collections.Immutable.dll System.Memory.dll System.Numerics.Vectors.dll System.Reflection.Metadata.dll
        System.Runtime.CompilerServices.Unsafe.dll)
    set(_hbin ${CMAKE_BINARY_DIR}/loathe_assets/helper/bin)
    set(_hout ${CMAKE_BINARY_DIR}/loathe_assets/helper)
    string(REPLACE ";" "|" _hfiles "${LOATHE_HELPER_FILES}")
    string(REPLACE ";" "\n" _hnames "${LOATHE_HELPER_FILES}")
    file(CONFIGURE OUTPUT ${_hout}/names.txt CONTENT "${_hnames}\n")
    set(_rc "HELPER_NAMES RCDATA \"${_hout}/names.txt\"\n")
    set(_gz)
    set(_i 0)
    foreach(_f IN LISTS LOATHE_HELPER_FILES)
      list(APPEND _gz ${_hout}/helper${_i}.gz)
      string(APPEND _rc "HELPER${_i} RCDATA \"${_hout}/helper${_i}.gz\"\n")
      math(EXPR _i "${_i} + 1")
    endforeach()
    set(_hsrc ${LOATHE_SDK_DIR}/managed/SeerCode)
    file(GLOB _hcs CONFIGURE_DEPENDS ${_hsrc}/*.cs)
    add_custom_command(
      OUTPUT ${_gz}
      COMMAND ${DOTNET_EXE} build ${_hsrc}/SeerCode.csproj -c Release -nologo -v q -p:OutDir=${_hbin}/
      COMMAND ${CMAKE_COMMAND} -DBIN=${_hbin} -DOUT=${_hout} "-DFILES=${_hfiles}" -P ${LOATHE_SDK_DIR}/cmake/PackHelper.cmake
      DEPENDS ${_hcs} ${_hsrc}/SeerCode.csproj ${_mdir}/Json.cs ${LOATHE_SDK_DIR}/cmake/PackHelper.cmake
      COMMENT "Building the C# reader"
      VERBATIM)
    add_custom_target(loathe_helper DEPENDS ${_gz})
    file(CONFIGURE OUTPUT ${_hout}/helper.rc CONTENT "${_rc}" @ONLY)
    set(LOATHE_HELPER_RC "#include \"${_hout}/helper.rc\"" CACHE INTERNAL "")
    set(LOATHE_HELPER_DEPS "${_gz}" CACHE INTERNAL "")
  else()
    message(STATUS "Seer: no dotnet SDK, so this build has no C# reader for the code view")
  endif()
endif()
