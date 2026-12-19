# Use it in your menu

loathe-boilerplate is meant to sit inside your own mod menu repos. Your menu becomes the proxy DLL, with the runtime, dashboard and offsets built in.

## Add the SDK

FetchContent:

```cmake
include(FetchContent)
FetchContent_Declare(loathe
  GIT_REPOSITORY https://github.com/Sinnisterly/loathe-boilerplate.git
  GIT_TAG v0.2.1)
FetchContent_MakeAvailable(loathe)
```

Or a submodule:

```sh
git submodule add https://github.com/Sinnisterly/loathe-boilerplate.git extern/loathe
```
```cmake
add_subdirectory(extern/loathe)
```

## Build your DLL

```cmake
loathe_add_mod(MyMenu
  PROXY     version                       # version, dinput8, winmm, dxgi or d3d9
  GAMES_DIR ${CMAKE_CURRENT_SOURCE_DIR}/games
  GAMES     my-game
  SOURCES   src/menu.cpp src/overlay.cpp
  # MANAGED        embed the C# bridge + Harmony (needs LOATHE_WITH_MANAGED=ON)
  # NO_DASHBOARD   leave the web dashboard out
)
```

The output is `version.dll` (or the proxy you picked). Your sources link against the runtime and can `#include <loathe/sdk.hpp>`.

Pick a proxy the game actually loads. `version` works for most games. Use `dxgi` or `d3d9` for games that load those but not `version.dll`.

## Options

| CMake option | Default | |
| --- | --- | --- |
| `LOATHE_HOOK_BACKEND` | `minhook` | `safetyhook` needs C++23 and x64 |
| `LOATHE_WITH_MANAGED` | `OFF` | Builds the C# bridge and fetches Harmony |
| `LOATHE_WITH_DASHBOARD` | `ON` | Needs Node 20+ the first time |

## Opening the dashboard from your menu

```cpp
if (ImGui::Button("Open dashboard")) loathe::dashboard::open();
```

Or from anything that can call a C export: `Loathe_OpenDashboard()`.

## Showing user-made features

See [menu-integration.md](menu-integration.md).
