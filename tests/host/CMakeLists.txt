# ExampleGame.exe: a fake game that imports version.dll, for smoke tests.
add_executable(loathe_test_host host.cpp)
set_target_properties(loathe_test_host PROPERTIES OUTPUT_NAME ExampleGame RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_link_libraries(loathe_test_host PRIVATE version)
if(NOT MSVC)
  target_link_options(loathe_test_host PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# RenderGame.exe: draws with DirectX 9, 11, 12 or OpenGL, to test the in-game overlay.
add_executable(loathe_test_render render.cpp)
set_target_properties(loathe_test_render PROPERTIES OUTPUT_NAME RenderGame RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_link_libraries(loathe_test_render PRIVATE version d3d9 d3d10 d3d11 d3d12 dxgi opengl32 gdi32)
if(MSVC)
  # So that its gdi mode is a game with no graphics DLL at all.
  target_link_libraries(loathe_test_render PRIVATE delayimp)
  foreach(dll d3d9 d3d10 d3d11 d3d12 dxgi opengl32)
    target_link_options(loathe_test_render PRIVATE /DELAYLOAD:${dll}.dll)
  endforeach()
endif()
# VulkanGame.exe: the same for Vulkan.
add_executable(loathe_test_render_vk render_vk.cpp)
set_target_properties(loathe_test_render_vk PROPERTIES OUTPUT_NAME VulkanGame RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_include_directories(loathe_test_render_vk PRIVATE ${vulkan_headers_SOURCE_DIR}/include)
target_link_libraries(loathe_test_render_vk PRIVATE version gdi32 user32)
if(NOT MSVC)
  target_link_options(loathe_test_render PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_options(loathe_test_render_vk PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# DotnetHost.exe: starts .NET like Godot's C# games do, to test the .NET bridge. See tests/dotnet.
add_executable(loathe_test_dotnet dotnet_host.cpp)
set_target_properties(loathe_test_dotnet PROPERTIES OUTPUT_NAME DotnetHost RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_link_libraries(loathe_test_dotnet PRIVATE version)
if(NOT MSVC)
  target_link_options(loathe_test_dotnet PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# FakeUnity.exe and a fake GameAssembly.dll: tests the IL2CPP engine without a real
# IL2CPP game. Both go to out/fake_il2cpp so other test games are not seen as Unity.
add_library(loathe_test_fake_ga SHARED ../il2cpp/fake_gameassembly.cpp)
set_target_properties(loathe_test_fake_ga PROPERTIES OUTPUT_NAME GameAssembly PREFIX "" RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_il2cpp)
add_executable(loathe_test_fake_unity ../il2cpp/fake_unity.cpp)
set_target_properties(loathe_test_fake_unity PROPERTIES OUTPUT_NAME FakeUnity RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_il2cpp)
target_link_libraries(loathe_test_fake_unity PRIVATE version user32)
if(NOT MSVC)
  target_link_options(loathe_test_fake_ga PRIVATE -static -static-libgcc -static-libstdc++)
  target_link_options(loathe_test_fake_unity PRIVATE -static -static-libgcc -static-libstdc++)
endif()
# The same game from a GameAssembly that lacks an optional export.
foreach(missing from_type from_name)
  string(TOUPPER ${missing} define)
  set(target loathe_test_fake_ga_no_${missing})
  add_library(${target} SHARED ../il2cpp/fake_gameassembly.cpp)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME GameAssembly PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_il2cpp_no_${missing}
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_il2cpp_no_${missing})
  target_compile_definitions(${target} PRIVATE FAKE_NO_CLASS_${define})
  if(NOT MSVC)
    target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
endforeach()
# Stand-ins for UnityPlayer.dll, for games whose GameAssembly exports are missing (64-bit only).
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  foreach(kind plain renamed no_getters)
    set(target loathe_test_fake_player_${kind})
    add_library(${target} SHARED ../il2cpp/fake_player.cpp)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME UnityPlayer
      RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_player_${kind}
      ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_player_${kind})
    string(TOUPPER ${kind} define)
    target_compile_definitions(${target} PRIVATE FAKE_PLAYER_${define})
  endforeach()
endif()
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM")
  target_sources(loathe_test_host PRIVATE fixture_x64.asm)
  target_compile_definitions(loathe_test_host PRIVATE SEER_MASM_FIXTURE)
endif()

if(WIN32 AND NOT CMAKE_CROSSCOMPILING AND LOATHE_PROXY STREQUAL "version")
  if("example-native" IN_LIST LOATHE_GAMES AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_test(NAME seer.native COMMAND ${CMAKE_COMMAND}
      "-DHOST=$<TARGET_FILE:loathe_test_host>" "-DDLL=$<TARGET_FILE:seer>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake")
    add_test(NAME seer.damaged_export COMMAND ${CMAKE_COMMAND}
      "-DHOST=$<TARGET_FILE:loathe_test_host>" "-DDLL=$<TARGET_FILE:seer>" -DDAMAGED=1
      -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake")
  endif()
  if(LOATHE_ANY_GAME)
    add_test(NAME seer.delayed_unity COMMAND ${CMAKE_COMMAND}
      "-DHOST=$<TARGET_FILE:loathe_test_fake_unity>" "-DDLL=$<TARGET_FILE:seer>"
      "-DASSEMBLY=$<TARGET_FILE:loathe_test_fake_ga>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake")
  endif()
endif()

add_executable(seer_metadata_test metadata_layout.cpp)
target_include_directories(seer_metadata_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
target_compile_features(seer_metadata_test PRIVATE cxx_std_20)
if(NOT CMAKE_CROSSCOMPILING)
  add_test(NAME seer.metadata_layout COMMAND seer_metadata_test)
endif()

if(WIN32 AND NOT CMAKE_CROSSCOMPILING AND LOATHE_WITH_DASHBOARD AND LOATHE_ANY_GAME AND LOATHE_PROXY STREQUAL "version")
  find_program(SEER_NODE node)
  if(SEER_NODE)
    execute_process(COMMAND ${SEER_NODE} -p "typeof WebSocket" OUTPUT_VARIABLE seer_ws OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(seer_ws STREQUAL "function")
      add_test(NAME seer.dashboard_restart COMMAND "${SEER_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/dashboard.mjs"
        "$<TARGET_FILE:loathe_test_fake_unity>" "$<TARGET_FILE:loathe_test_fake_ga>" "$<TARGET_FILE:seer>")
      set_tests_properties(seer.dashboard_restart PROPERTIES TIMEOUT 420 RUN_SERIAL TRUE)
      add_test(NAME seer.bindings COMMAND "${SEER_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/bindings.mjs"
        "$<TARGET_FILE:loathe_test_fake_unity>" "$<TARGET_FILE:loathe_test_fake_ga>" "$<TARGET_FILE:seer>")
      set_tests_properties(seer.bindings PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
      add_test(NAME seer.render_thread COMMAND "${SEER_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/render.mjs"
        "$<TARGET_FILE:loathe_test_fake_unity>" "$<TARGET_FILE:loathe_test_fake_ga>" "$<TARGET_FILE:seer>")
      set_tests_properties(seer.render_thread PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
      add_test(NAME seer.fallback COMMAND "${SEER_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/fallback.mjs"
        "$<TARGET_FILE:loathe_test_render>" "$<TARGET_FILE:seer>" "$<TARGET_FILE:loathe_test_render_vk>")
      set_tests_properties(seer.fallback PROPERTIES TIMEOUT 150 RUN_SERIAL TRUE)
      add_test(NAME seer.il2cpp_discover COMMAND "${SEER_NODE}" "${PROJECT_SOURCE_DIR}/tests/il2cpp/discover.mjs"
        "$<TARGET_FILE:loathe_test_fake_unity>" "$<TARGET_FILE:loathe_test_fake_ga>" "$<TARGET_FILE:seer>"
        "$<TARGET_FILE:loathe_test_fake_ga_no_from_type>" "$<TARGET_FILE:loathe_test_fake_ga_no_from_name>"
        "${CMAKE_C_COMPILER}")
      set_tests_properties(seer.il2cpp_discover PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
      if(TARGET loathe_test_fake_player_plain)
        add_test(NAME seer.il2cpp_exports COMMAND "${SEER_NODE}" "${PROJECT_SOURCE_DIR}/tests/il2cpp/exports.mjs"
          "$<TARGET_FILE:loathe_test_fake_unity>" "$<TARGET_FILE:loathe_test_fake_ga>" "$<TARGET_FILE:seer>"
          "$<TARGET_FILE:loathe_test_fake_player_plain>" "$<TARGET_FILE:loathe_test_fake_player_renamed>"
          "$<TARGET_FILE:loathe_test_fake_player_no_getters>")
        set_tests_properties(seer.il2cpp_exports PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE)
      endif()
    endif()
  endif()
endif()

add_executable(seer_sdk_test unreal_sdk.cpp)
target_include_directories(seer_sdk_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
target_link_libraries(seer_sdk_test PRIVATE loathe_runtime)
if(NOT CMAKE_CROSSCOMPILING)
  set(sdk_out "${CMAKE_CURRENT_BINARY_DIR}/unreal_sdk_out")
  add_test(NAME seer.unreal_sdk COMMAND seer_sdk_test "${sdk_out}")
  set_tests_properties(seer.unreal_sdk PROPERTIES FIXTURES_SETUP unreal_sdk TIMEOUT 300)
  # The generated SDK is compiled and run for both pointer sizes, as a mod would.
  if(MSVC)
    foreach(arch x64 Win32)
      add_test(NAME seer.unreal_sdk_${arch} COMMAND ${CMAKE_CTEST_COMMAND}
        --build-and-test "${CMAKE_CURRENT_SOURCE_DIR}/sdk_check" "${CMAKE_CURRENT_BINARY_DIR}/sdk_check_${arch}"
        --build-generator "${CMAKE_GENERATOR}" --build-generator-platform ${arch} --build-config Release
        --build-options "-DSEER_SDK_ROOT=${sdk_out}"
        --test-command sdk_check)
      set_tests_properties(seer.unreal_sdk_${arch} PROPERTIES FIXTURES_REQUIRED unreal_sdk TIMEOUT 300)
    endforeach()
  endif()
endif()

# Repair decisions on hand-written code. The fixtures use MSVC sections.
if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_repair_test repair.cpp)
  target_link_libraries(seer_repair_test PRIVATE loathe_runtime)
  add_test(NAME seer.repair COMMAND seer_repair_test)
endif()

if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_unreachable_test unreachable.cpp)
  target_link_libraries(seer_unreachable_test PRIVATE loathe_runtime)
  add_test(NAME seer.unreachable COMMAND seer_unreachable_test)
endif()

if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_save_retry_test save_retry.cpp)
  target_link_libraries(seer_save_retry_test PRIVATE loathe_runtime)
  add_test(NAME seer.save_retry COMMAND seer_save_retry_test)
endif()

if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_menu_test menu.cpp)
  target_link_libraries(seer_menu_test PRIVATE loathe_runtime)
  target_include_directories(seer_menu_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.menu COMMAND seer_menu_test ${CMAKE_CURRENT_SOURCE_DIR}/menu_rows.json)
  add_test(NAME seer.menu_player COMMAND seer_menu_test - player)
  add_executable(seer_anticheat_test anticheat.cpp)
  target_link_libraries(seer_anticheat_test PRIVATE loathe_runtime)
  target_include_directories(seer_anticheat_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.anticheat COMMAND seer_anticheat_test)
  add_executable(seer_unreal_version_test unreal_version.cpp)
  target_link_libraries(seer_unreal_version_test PRIVATE loathe_runtime)
  target_include_directories(seer_unreal_version_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.unreal_version COMMAND seer_unreal_version_test)
  add_executable(seer_paks_test paks.cpp)
  target_link_libraries(seer_paks_test PRIVATE loathe_runtime)
  target_include_directories(seer_paks_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.paks COMMAND seer_paks_test)
  add_executable(seer_world_test world.cpp)
  target_link_libraries(seer_world_test PRIVATE loathe_runtime)
  add_test(NAME seer.world COMMAND seer_world_test)
  add_executable(seer_trace_test trace.cpp)
  target_link_libraries(seer_trace_test PRIVATE loathe_runtime)
  target_include_directories(seer_trace_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.trace COMMAND seer_trace_test)
  add_executable(seer_share_test share.cpp)
  target_link_libraries(seer_share_test PRIVATE loathe_runtime)
  target_include_directories(seer_share_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.share COMMAND seer_share_test)
  add_executable(seer_script_test script.cpp)
  target_link_libraries(seer_script_test PRIVATE loathe_runtime)
  target_include_directories(seer_script_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.script COMMAND seer_script_test)
  add_test(NAME seer.script_player COMMAND seer_script_test player)
  # They all write next to the program.
  set_tests_properties(seer.menu seer.menu_player seer.share seer.script seer.script_player PROPERTIES RESOURCE_LOCK seer_menu)
endif()

if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_overflow_test overflow.cpp)
  target_link_libraries(seer_overflow_test PRIVATE loathe_runtime)
  add_test(NAME seer.overflow COMMAND seer_overflow_test)
endif()

# Incremental linking would put a jump stub between a function and its callers.
if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_used_by_test used_by.cpp)
  target_link_libraries(seer_used_by_test PRIVATE loathe_runtime)
  target_include_directories(seer_used_by_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  target_link_options(seer_used_by_test PRIVATE /INCREMENTAL:NO)
  add_test(NAME seer.used_by COMMAND seer_used_by_test)
endif()

add_executable(seer_discover_test discover.cpp ${PROJECT_SOURCE_DIR}/runtime/src/self/discover.cpp ${PROJECT_SOURCE_DIR}/runtime/src/core/util.cpp)
target_include_directories(seer_discover_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/runtime/include)
target_link_libraries(seer_discover_test PRIVATE nlohmann_json::nlohmann_json)
target_compile_features(seer_discover_test PRIVATE cxx_std_20)
target_compile_definitions(seer_discover_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(NOT CMAKE_CROSSCOMPILING)
  add_test(NAME seer.discover COMMAND seer_discover_test)
endif()

# Builds a separate project that includes Seer the documented way.
if(NOT CMAKE_CROSSCOMPILING AND LOATHE_WITH_DASHBOARD)
  set(_plat)
  if(CMAKE_GENERATOR_PLATFORM)
    set(_plat --build-generator-platform ${CMAKE_GENERATOR_PLATFORM})
  endif()
  add_test(NAME seer.consumer COMMAND ${CMAKE_CTEST_COMMAND}
    --build-and-test ${PROJECT_SOURCE_DIR}/tests/consumer ${CMAKE_BINARY_DIR}/tests/consumer
    --build-generator ${CMAKE_GENERATOR} ${_plat} --build-config $<CONFIG> --build-noclean
    --build-options -DSEER_DIR=${PROJECT_SOURCE_DIR} -DCMAKE_BUILD_TYPE=$<CONFIG>
      -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=${nlohmann_json_SOURCE_DIR} -DFETCHCONTENT_SOURCE_DIR_ZYDIS=${zydis_SOURCE_DIR}
      -DFETCHCONTENT_SOURCE_DIR_MINHOOK=${minhook_SOURCE_DIR} -DFETCHCONTENT_SOURCE_DIR_IMGUI=${imgui_SOURCE_DIR}
      -DFETCHCONTENT_SOURCE_DIR_LUA=${lua_SOURCE_DIR})
  set_tests_properties(seer.consumer PROPERTIES TIMEOUT 600)
endif()

# A fake UE3 game, with the 32-bit or the 64-bit layout.
if(NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_ue3_test ../unreal/fake_ue3.cpp)
  target_link_libraries(seer_ue3_test PRIVATE loathe_runtime)
  target_include_directories(seer_ue3_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.unreal_ue3 COMMAND seer_ue3_test)
  set_tests_properties(seer.unreal_ue3 PROPERTIES TIMEOUT 60)
  if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_executable(seer_ue3_shifted_test ../unreal/fake_ue3.cpp)
    target_compile_definitions(seer_ue3_shifted_test PRIVATE SEER_SHIFTED_UE3)
    target_link_libraries(seer_ue3_shifted_test PRIVATE loathe_runtime)
    target_include_directories(seer_ue3_shifted_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
    add_test(NAME seer.unreal_ue3_shifted COMMAND seer_ue3_shifted_test)
    set_tests_properties(seer.unreal_ue3_shifted PROPERTIES TIMEOUT 60)
  endif()
endif()

# A fake Unreal game with the memory layouts of UE4.18 to 5.8, see tests/unreal.
add_executable(loathe_test_fake_unreal ../unreal/fake_unreal.cpp)
set_target_properties(loathe_test_fake_unreal PROPERTIES OUTPUT_NAME FakeUE-Win64-Shipping RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out/fake_unreal)
target_link_libraries(loathe_test_fake_unreal PRIVATE version user32)
if(NOT MSVC)
  target_link_options(loathe_test_fake_unreal PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# The universal DLL plus link.cpp, for tests that run a real engine (tests/godot, tests/unreal).
if(LOATHE_ANY_GAME AND LOATHE_WITH_MANAGED)
  loathe_add_mod(seer_linked PROXY any MANAGED ANY_GAME SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/link.cpp
    OUTPUT_DIR ${CMAKE_BINARY_DIR}/out/linked)
  set_target_properties(seer_linked PROPERTIES EXCLUDE_FROM_ALL TRUE)
  find_program(SEER_NODE node)
  if(SEER_NODE AND seer_ws STREQUAL "function" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_test(NAME seer.unreal_build COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target seer_linked)
    set_tests_properties(seer.unreal_build PROPERTIES FIXTURES_SETUP seer_linked TIMEOUT 600)
    add_test(NAME seer.unreal COMMAND ${SEER_NODE} ${PROJECT_SOURCE_DIR}/tests/unreal/run.mjs
      $<TARGET_FILE:loathe_test_fake_unreal> $<TARGET_FILE:seer_linked>)
    set_tests_properties(seer.unreal PROPERTIES FIXTURES_REQUIRED seer_linked TIMEOUT 180)
    add_test(NAME seer.dashboard_race COMMAND ${CMAKE_COMMAND} -DRACE=ON
      "-DHOST=$<TARGET_FILE:loathe_test_fake_unity>" "-DDLL=$<TARGET_FILE:seer_linked>"
      "-DASSEMBLY=$<TARGET_FILE:loathe_test_fake_ga>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/smoke.cmake")
    set_tests_properties(seer.dashboard_race PROPERTIES FIXTURES_REQUIRED seer_linked)
  endif()
endif()

# main_thread::Mutex against a faked game thread of the C# bridges.
add_executable(seer_main_thread_test main_thread.cpp ${PROJECT_SOURCE_DIR}/runtime/src/core/main_thread.cpp)
target_include_directories(seer_main_thread_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/runtime/include)
target_compile_features(seer_main_thread_test PRIVATE cxx_std_20)
target_link_libraries(seer_main_thread_test PRIVATE nlohmann_json::nlohmann_json user32)
if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
  add_test(NAME seer.main_thread COMMAND seer_main_thread_test)
  set_tests_properties(seer.main_thread PROPERTIES TIMEOUT 60)
endif()

# The ImGui rows, drawn and clicked without a game.
add_executable(seer_menu_rows_test menu_rows.cpp)
target_include_directories(seer_menu_rows_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/overlay ${PROJECT_SOURCE_DIR}/runtime/include ${PROJECT_SOURCE_DIR}/runtime/src)
target_link_libraries(seer_menu_rows_test PRIVATE loathe_runtime loathe_imgui)
target_compile_features(seer_menu_rows_test PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(seer_menu_rows_test PRIVATE /utf-8)
endif()
add_test(NAME seer.menu_rows COMMAND seer_menu_rows_test "${CMAKE_CURRENT_SOURCE_DIR}/menu_rows.json")

# Draws a menu offscreen with DirectX 11 (WARP), checks a few pixels and can save a PNG.
add_executable(seer_look_test look.cpp)
target_include_directories(seer_look_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/overlay ${PROJECT_SOURCE_DIR}/runtime/include ${PROJECT_SOURCE_DIR}/runtime/src)
target_link_libraries(seer_look_test PRIVATE loathe_runtime loathe_imgui d3d11 d3dcompiler)
target_compile_features(seer_look_test PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(seer_look_test PRIVATE /utf-8)
endif()
if(NOT CMAKE_CROSSCOMPILING)
  add_test(NAME seer.look COMMAND seer_look_test --test "${CMAKE_CURRENT_SOURCE_DIR}/menu_rows.json")
  set_tests_properties(seer.look PROPERTIES RESOURCE_LOCK seer_menu)  # both use mod_menu_files
endif()

# Game records: what Seer remembers about a game between launches.
if(MSVC AND NOT CMAKE_CROSSCOMPILING)
  add_executable(seer_history_test history.cpp)
  target_link_libraries(seer_history_test PRIVATE loathe_runtime)
  target_include_directories(seer_history_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.history COMMAND seer_history_test)
  add_executable(seer_writers_test writers.cpp)
  target_link_libraries(seer_writers_test PRIVATE loathe_runtime)
  target_include_directories(seer_writers_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.writers COMMAND seer_writers_test)
  add_executable(seer_typelist_test typelist.cpp)
  target_link_libraries(seer_typelist_test PRIVATE loathe_runtime)
  target_include_directories(seer_typelist_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.typelist COMMAND seer_typelist_test)
  set_tests_properties(seer.typelist PROPERTIES RESOURCE_LOCK seer_menu)  # both write mod_features.json
  add_executable(seer_menu_managed_test menu_managed.cpp)
  target_link_libraries(seer_menu_managed_test PRIVATE loathe_runtime)
  target_include_directories(seer_menu_managed_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
  add_test(NAME seer.menu_managed COMMAND seer_menu_managed_test)
endif()

# No test may write game records to the real %AppData%\Seer. Keep this last.
get_property(_tests DIRECTORY PROPERTY TESTS)
if(_tests)
  set_property(TEST ${_tests} APPEND PROPERTY ENVIRONMENT "SEER_GAMES_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-games")
endif()

# The code view. With the C# reader in this build, the test exe carries it like the DLL does.
add_executable(seer_code_test code.cpp)
target_link_libraries(seer_code_test PRIVATE loathe_runtime)
target_include_directories(seer_code_test PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
if(TARGET loathe_helper)
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/code_test.rc CONTENT "${LOATHE_HELPER_RC}\n")
  target_sources(seer_code_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/code_test.rc)
  add_dependencies(seer_code_test loathe_helper)
  add_custom_command(TARGET seer_code_test POST_BUILD
    COMMAND ${DOTNET_EXE} build ${CMAKE_CURRENT_SOURCE_DIR}/code_fixture/Fixture.csproj -c Release -nologo -v q
            -p:OutDir=$<TARGET_FILE_DIR:seer_code_test>/
    VERBATIM)
endif()
if(NOT CMAKE_CROSSCOMPILING)
  add_test(NAME seer.code COMMAND seer_code_test)
  set_tests_properties(seer.code PROPERTIES TIMEOUT 300)
endif()

