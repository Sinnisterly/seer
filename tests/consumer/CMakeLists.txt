# A mod menu project that pulls Seer in, as docs/use-in-your-menu.md describes.
# It must not need any setting the doc does not mention. SEER_DIR stands in for GIT_REPOSITORY.
cmake_minimum_required(VERSION 3.25)
project(MyMenu LANGUAGES CXX)

include(FetchContent)
FetchContent_Declare(loathe SOURCE_DIR ${SEER_DIR})
FetchContent_MakeAvailable(loathe)

loathe_add_mod(MyMenu
  PROXY     version
  GAMES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/games
  GAMES     my-game
  SOURCES   src/menu.cpp)
