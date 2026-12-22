# Unreal test

`FakeUE-Win64-Shipping.exe` is a small program whose memory looks like a packaged Unreal game. Its offsets come from the tables [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) generates from the engine's debug symbols, so the test does not repeat Seer's own numbers. Seer is loaded into it for Unreal 4.18, 4.20, 4.24, 4.27, 5.2, 5.3, 5.6, 5.7 and 5.8, and for builds with numbers in the name table, case-preserving names, and moved fields.

CTest runs it as `seer.unreal`. To run one case:

`node tests/unreal/run.mjs path/to/FakeUE-Win64-Shipping.exe path/to/out/linked/Release/version.dll 5.7`

It does not cover engine behavior such as garbage collection. Test a new engine version in a real game too.
