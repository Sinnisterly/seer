# .NET test game

`DotnetGame` is a tiny .NET 8 program used to test Seer's .NET bridge in Wine.

Publish it self-contained for Windows (needs the .NET 8 SDK):

```
dotnet publish DotnetGame -c Release -r win-x64 --self-contained -o out
```

Then copy `DotnetHost.exe` (built with the other test programs) and `version.dll` into `out` and run either:

- `DotnetHost.exe 20`: starts .NET the way Godot's exported games do (`hostfxr_initialize_for_dotnet_command_line`, then calls `DotnetGame.Program.Run`).
- `DotnetGame.exe 20`: a normal .NET app start.
