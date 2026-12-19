// DotnetHost.exe: starts .NET the way Godot's exported C# games do, to test Seer's .NET bridge.
// It loads hostfxr.dll from its own folder, initializes the runtime with
// hostfxr_initialize_for_dotnet_command_line (self-contained), then calls DotnetGame.Program.Run through
// load_assembly_and_get_function_pointer. Usage: DotnetHost.exe [seconds]
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

// Load version.dll the same way a game does: through its import table.
extern "C" __declspec(dllimport) DWORD WINAPI GetFileVersionInfoSizeW(LPCWSTR, LPDWORD);

namespace {

typedef void* hostfxr_handle;
struct InitParams {
    size_t size;
    const wchar_t* host_path;
    const wchar_t* dotnet_root;
};
using InitFn = int(__cdecl*)(int, const wchar_t**, const InitParams*, hostfxr_handle*);
using DelegateFn = int(__cdecl*)(hostfxr_handle, int, void**);
using CloseFn = int(__cdecl*)(hostfxr_handle);
using LoadFn = int(__cdecl*)(const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t*, void*, void**);
using EntryFn = int(__cdecl*)(void*, int);

constexpr int kLoadAssemblyAndGetFunctionPointer = 5;

std::wstring here()
{
    wchar_t p[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s(p, n);
    return s.substr(0, s.find_last_of(L"\\/") + 1);
}

}

int main(int argc, char** argv)
{
    GetFileVersionInfoSizeW(L"kernel32.dll", nullptr);
    int seconds = argc > 1 ? std::atoi(argv[1]) : 20;
    std::wstring dir = here();

    HMODULE fxr = LoadLibraryW((dir + L"hostfxr.dll").c_str());
    if (!fxr) { std::printf("host: hostfxr.dll not found\n"); return 1; }
    auto init = (InitFn)GetProcAddress(fxr, "hostfxr_initialize_for_dotnet_command_line");
    auto get = (DelegateFn)GetProcAddress(fxr, "hostfxr_get_runtime_delegate");
    auto close = (CloseFn)GetProcAddress(fxr, "hostfxr_close");
    if (!init || !get || !close) { std::printf("host: hostfxr exports missing\n"); return 1; }

    std::wstring self = dir + L"DotnetHost.exe";
    InitParams params{ sizeof(InitParams), self.c_str(), dir.c_str() };
    hostfxr_handle h = nullptr;
    std::wstring app = dir + L"DotnetGame.dll";
    const wchar_t* args[] = { app.c_str() };
    int rc = init(1, args, &params, &h);
    if (rc < 0 || !h) { std::printf("host: runtime init failed 0x%08x\n", (unsigned)rc); return 1; }

    LoadFn load = nullptr;
    rc = get(h, kLoadAssemblyAndGetFunctionPointer, (void**)&load);
    close(h);
    if (rc < 0 || !load) { std::printf("host: no load delegate 0x%08x\n", (unsigned)rc); return 1; }

    EntryFn run = nullptr;
    rc = load((dir + L"DotnetGame.dll").c_str(), L"DotnetGame.Program, DotnetGame", L"Run", nullptr, nullptr, (void**)&run);
    if (rc < 0 || !run) { std::printf("host: Run not found 0x%08x\n", (unsigned)rc); return 1; }
    std::printf("host: .NET started, running the game for %d seconds\n", seconds);
    std::fflush(stdout);
    return run(nullptr, seconds);
}
