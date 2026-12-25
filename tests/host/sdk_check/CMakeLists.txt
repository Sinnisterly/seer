# Builds the SDK the seer.unreal_sdk test wrote, as a modder's project would, and runs it.
cmake_minimum_required(VERSION 3.24)
project(sdk_check LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
math(EXPR bits "${CMAKE_SIZEOF_VOID_P} * 8")
set(sdk "${SEER_SDK_ROOT}/${bits}/unreal")
# example.cpp is compiled too: two files including the SDK also proves it links.
add_executable(sdk_check check.cpp "${sdk}/example.cpp")
target_include_directories(sdk_check PRIVATE "${sdk}" "${SEER_SDK_ROOT}/${bits}")
if(MSVC)
  target_compile_options(sdk_check PRIVATE /W3 /permissive-)
endif()
