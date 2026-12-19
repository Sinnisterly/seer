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
target_link_libraries(loathe_test_render PRIVATE version d3d9 d3d11 d3d12 dxgi opengl32 gdi32)
if(NOT MSVC)
  target_link_options(loathe_test_render PRIVATE -static -static-libgcc -static-libstdc++)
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
