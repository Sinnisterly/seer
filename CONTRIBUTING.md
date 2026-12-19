# Contributing

## Setup

- CMake 3.24+, Ninja, MinGW-w64 (x64 and i686) or Visual Studio 2022
- Node 20+ for the dashboard
- Optional: `mcs` or `dotnet` for the C# bridge, Wine for the smoke test, Python 3 with `pefile`

## Build and check

```sh
cmake --preset win64-native && cmake --build build/win64-native
python3 tools/verify_pe.py build/win64-native/out/version.dll
cd dashboard && npm install && npm run typecheck
```

Smoke test under Wine (Linux):

```sh
cd build/win64-native/out
WINEDLLOVERRIDES=version=n,b wine ExampleGame.exe 5
```

`loathe.log` should show the targets resolving and the damage hook firing.

Dashboard work without a game:

```sh
cd dashboard
npm run dev                       # in-browser mock
npm run build && npm run mock     # Node mock server
```

## Style

- C++20 (C++23 with SafetyHook). Keep `DllMain` tiny: no loading, no threads waiting, no allocation-heavy work.
- Everything that touches game memory goes through `mem::` guarded calls.
- Every feature or target that fails turns itself off with a reason. Nothing else should stop working.
- Comments and user-facing text: plain American English, short, no em-dashes.
- Every dashboard control gets a tooltip.

## Adding a proxy DLL

Add `runtime/proxy/exports/<name>.txt` with one export per line (`tools/gen_exports.py` can make it from a real DLL), then build with `-DLOATHE_PROXY=<name>`.

## Pull requests

One change per PR. Say what you tested and on which game or example. By contributing you agree your code is licensed under GPL-3.0.
