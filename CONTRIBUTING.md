# Contributing

## Setup

- CMake 3.25+, and either Ninja with MinGW-w64 (x64 and i686) or Visual Studio 2022 or later
- Node 20.19 or 22.12+ for the dashboard
- Optional: `mcs` or `dotnet` for the C# bridge, Wine for the smoke test, Python 3 with `pefile`

## Build and check

### Visual Studio

This builds and tests everything a release ships. Run it in PowerShell from the repository root. `verify_pe.py` needs Python 3 with `pefile`.

```powershell
npm ci --prefix dashboard
npm test --prefix dashboard
npm run typecheck --prefix dashboard
dotnet run --project tests/managed

$env:CL = "/MP"   # compile on all cores

# 64-bit tests, with the example game so seer.native runs too
cmake --preset win64-universal-msvc -B build/test-win64 -DLOATHE_GAMES=example-native
cmake --build build/test-win64 --config Release
ctest --test-dir build/test-win64 -C Release --output-on-failure

# the 64-bit DLL to ship, without the example game
cmake --preset win64-universal-msvc
cmake --build --preset win64-universal-msvc

# 32-bit build and tests
cmake --preset win32-universal-msvc
cmake --build --preset win32-universal-msvc
ctest --test-dir build/win32-universal-msvc -C Release --output-on-failure

py -3 -m pip install pefile==2024.8.26
py -3 tools/verify_pe.py build/win64-universal-msvc/out/Release/version.dll
py -3 tools/verify_pe.py build/win32-universal-msvc/out/Release/version.dll
```

On a 12-thread PC, each of the two CTest runs takes about 7 minutes. `seer.dashboard_restart` is about 5 of them, mostly waiting out idle timeouts, and `seer.consumer` builds a whole second project. Without `$env:CL = "/MP"`, the builds and that test take two to three times as long.

The presets link the C++ runtime into the DLL. A build configured without a preset does not.

### MinGW

The MinGW builds are untested for this beta.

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

`seer.log` should show the targets resolving and the damage hook firing.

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
- A dashboard control gets a tooltip unless its label or the text next to it already says what it does.

## Adding a proxy DLL

Add `runtime/proxy/exports/<name>.txt` with one export per line (`tools/gen_exports.py` can make it from a real DLL), then build with `-DLOATHE_PROXY=<name>`.

## Pull requests

One change per PR. Say what you tested and on which game or example. By contributing you agree your code is licensed under GPL-3.0.

## Releases

Releases are built by [.github/workflows/release.yml](.github/workflows/release.yml). The first tag must wait until the repository is public. MinGW builds are untested for this beta.

1. Date the version's section in `CHANGELOG.md`.
2. Set the version: `project(Seer VERSION ...)` and the suffix in `LOATHE_SDK_VERSION` in `CMakeLists.txt`, and `version` in `dashboard/package.json` and its lock file.
3. Merge to `main`, wait for the build to pass, then tag that commit `v<version>` and push the tag.
4. Check the draft release: two zips and `SHA256SUMS.txt`. Run `gh attestation verify` on a zip and on its DLL, and try the DLL in a game.
5. Publish the draft.

## Regression tests

From the repository root, run the dashboard tests with Node and the bridge tests with the .NET 8 SDK or later.

```sh
npm ci --prefix dashboard
npm test --prefix dashboard
dotnet run --project tests/managed
```

The commands for the Windows CTest suite are under [Visual Studio](#visual-studio). Each host runs in a separate folder under the build tree. The native test expects only the intentionally missing Hud.Draw target to fail. The Unity fixture delays initialization and checks that Seer waits for the runtime before reporting readiness.

The Unity fixture cannot establish compatibility with a specific game. During a real-game investigation, record the build, startup stage and faulting thread. Remove dashboard URLs and session keys before sharing logs.

### Metadata and dashboard checks

The metadata suite runs in Release mode. It checks both record layouts, a version 39 table with 31 sections, and failures involving bad sizes, overlap, truncation, and unsupported versions. These are synthetic format tests. A passing test does not establish support for every Unity release.

With a universal Windows build, dashboard enabled, and Node with a built-in WebSocket client, CTest also runs `seer.dashboard_restart`. It starts the fake Unity host twice in an isolated folder and verifies class enumeration, feature and hint persistence, rejected edits, and byte-for-byte export of versions 29 and 39. A rejected export must leave the previous file intact and exclude it from the new result.

For a new Unity build, run the standard dump into a fresh folder. Compare the reported section count, output size and SHA-256 with the installed metadata. Check that the game still responds after the dump. Record game and engine versions separately. A missing method RVA alone does not establish an export failure.
