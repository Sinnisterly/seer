# Use it in your menu

Seer is meant to sit inside your own mod menu repos. Your menu becomes the proxy DLL, with the runtime, dashboard and offsets built in.

Seer is [GPL-3.0](../LICENSE). If you share a menu built on it, offer its source under the GPL too and include [THIRD_PARTY_NOTICES](../THIRD_PARTY_NOTICES.md). Please also keep the Seer credit in tools you make with it (a request, not a license term, and appreciated).

## Add the SDK

FetchContent:

```cmake
include(FetchContent)
FetchContent_Declare(loathe
  GIT_REPOSITORY https://github.com/Sinnisterly/seer.git
  GIT_TAG main)   # or a commit. v0.4.0 itself does not build this way
FetchContent_MakeAvailable(loathe)
```

Or a submodule:

```sh
git submodule add https://github.com/Sinnisterly/Seer.git extern/loathe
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
  # NO_OVERLAY     leave the built-in ImGui overlay out (your menu has its own ImGui)
  # ANY_GAME       attach to any exe and detect the engine at runtime
)
```

The output is `version.dll` (or the proxy you picked). Your sources link against the runtime and can `#include <loathe/sdk.hpp>`.

The first build also installs the dashboard's packages, so Node and an internet connection are needed once. [tests/consumer](../tests/consumer) is this page as a working project.

Pick a proxy the game actually loads. `version` works for most games. Use `dxgi` or `d3d9` for games that load those but not `version.dll`.

## Sharing the DLL

Visual Studio builds use the shared C++ runtime by default, so a PC without the Visual C++ Redistributable cannot load your DLL. Before giving it to others, add this line to your `CMakeLists.txt` above `FetchContent_MakeAvailable` or `add_subdirectory`:

```cmake
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
```

It builds the runtime into the DLL. Any prebuilt library you link must use the same static runtime, or the link fails. MinGW builds from `loathe_add_mod` already need nothing extra.

## Options

| CMake option | Default | |
| --- | --- | --- |
| `LOATHE_HOOK_BACKEND` | `minhook` | `safetyhook` needs C++23 and x64 |
| `LOATHE_WITH_MANAGED` | `OFF` | Builds the C# bridge and fetches Harmony |
| `LOATHE_WITH_DASHBOARD` | `ON` | Needs Node 20.19 or 22.12+ to build |

## Opening the dashboard from your menu

```cpp
if (ImGui::Button("Open dashboard")) loathe::dashboard::open();
```

Or from anything that can call a C export: `Loathe_OpenDashboard()`.

## Showing user-made features

See [menu-integration.md](menu-integration.md).
