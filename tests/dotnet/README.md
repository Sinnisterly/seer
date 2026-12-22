# .NET test game

`DotnetGame` is a tiny .NET 8 program used to test Seer's .NET bridge in Wine.

Publish it self-contained for Windows (needs the .NET 8 SDK):

```
dotnet publish DotnetGame -c Release -r win-x64 --self-contained -o out
```

Then copy `DotnetHost.exe` (built with the other test programs) and `version.dll` into `out` and run either:

- `DotnetHost.exe 20`: starts .NET the way Godot's exported games do (`hostfxr_initialize_for_dotnet_command_line`, then calls `DotnetGame.Program.Run`).
- `DotnetGame.exe 20`: a normal .NET app start.

To check that the game's own thread can use the C API while features run, add an empty `frames.flag` and this `mod_features.json` to `out`, then run `DotnetHost.exe 20` or `DotnetGame.exe 20`. It exits with 1 if a call took a second or more.

```json
{"version":1,"features":[
  {"id":"health","name":"Health","kind":"freeze","value":90,"enabled":true,"target":{"engine":"dotnet","ns":"DotnetGame","class":"Player","instance":"static:DotnetGame::World.LocalPlayer","field":"Health"}},
  {"id":"speed","name":"Speed","kind":"freeze","value":9,"enabled":true,"target":{"engine":"dotnet","ns":"DotnetGame","class":"Player","instance":"static:DotnetGame::World.LocalPlayer","field":"Speed"}}]}
```
