# ExampleGame.exe: a fake game that imports version.dll, for smoke tests.
add_executable(loathe_test_host host.cpp)
set_target_properties(loathe_test_host PROPERTIES OUTPUT_NAME ExampleGame RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
target_link_libraries(loathe_test_host PRIVATE version)
if(NOT MSVC)
  target_link_options(loathe_test_host PRIVATE -static -static-libgcc -static-libstdc++)
endif()
