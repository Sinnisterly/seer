// FakeUnity.exe: a windowed "game" that loads the fake GameAssembly.dll next to it
// and imports version.dll, to test Seer's IL2CPP engine. It pumps messages on its
// main thread like Unity does, and writes the player's state to status.txt.
// Usage: FakeUnity.exe <seconds> [startup delay in ms for unattended tests]
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, m, w, l);
}

// Neighbors that are equal as doubles, for the 64-bit scan test.
static volatile long long g_wide[2] = { 0x0123456789ABCDEF, 0x0123456789ABCDF0 };

int main(int argc, char** argv)
{
    (void)g_wide[0];
    (void)g_wide[1];
    int seconds = argc > 1 ? atoi(argv[1]) : 20;
    GetFileVersionInfoSizeW(L"kernel32.dll", nullptr);  // keeps the version.dll import
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FakeUnity";
    RegisterClassW(&wc);
    // Exercise the normal window message path without drawing over the desktop.
    bool unattended = argc > 2;
    HWND wnd = CreateWindowExW(unattended ? WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE : 0,
                               L"FakeUnity", L"Fake IL2CPP Game", WS_OVERLAPPEDWINDOW | (unattended ? 0 : WS_VISIBLE),
                               0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    if (!wnd) return 3;
    if (unattended) {
        if (!SetLayeredWindowAttributes(wnd, 0, 0, LWA_ALPHA)) return 4;
        ShowWindow(wnd, SW_HIDE);
        ShowWindow(wnd, SW_SHOWNOACTIVATE);
    }
    HMODULE ga = LoadLibraryW(L"GameAssembly.dll");
    if (!ga) return 2;
    auto setup = (void (*)())GetProcAddress(ga, "fake_setup");
    auto status = (void (*)(char*, int))GetProcAddress(ga, "fake_status");
    if (unattended) {
        const ULONGLONG until = GetTickCount64() + strtoul(argv[2], nullptr, 10);
        while (GetTickCount64() < until) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
            Sleep(10);
        }
    }
    setup();
    // Only the integration harness requests a private pipe. Never print a
    // session link to an interactive console or redirected log file.
    const bool testing = argc == 4 && std::strcmp(argv[3], "--test-pipe") == 0 &&
                   GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_PIPE;
    bool pending = testing;
    auto url = reinterpret_cast<size_t (*)(char*, size_t)>(
        GetProcAddress(GetModuleHandleW(L"version.dll"), "Loathe_DashboardUrl"));
    DWORD end = GetTickCount() + seconds * 1000, next = 0;
    // With hotkey.flag present the game rebinds a feature, as an exported menu's player can.
    auto rebind = reinterpret_cast<int (*)(const char*, const char*)>(
        GetProcAddress(GetModuleHandleW(L"version.dll"), "Loathe_SetFeatureHotkey"));
    bool rebinding = rebind && GetFileAttributesW(L"hotkey.flag") != INVALID_FILE_ATTRIBUTES;
    // With poll.flag present the main thread uses the feature API like a mod's own menu would.
    const HMODULE seer = GetModuleHandleW(L"version.dll");
    auto count = reinterpret_cast<int (*)()>(GetProcAddress(seer, "Loathe_FeatureCount"));
    auto set = reinterpret_cast<int (*)(const char*, double)>(GetProcAddress(seer, "Loathe_SetFeatureValue"));
    const bool poll = testing && count && set && GetFileAttributesW(L"poll.flag") != INVALID_FILE_ATTRIBUTES;
    ULONGLONG nextPoll = 0, stall = 0;
    while (GetTickCount() < end) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) end = 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (pending && url) {
            char link[256]{};
            auto n = url(link, sizeof link);
            if (n && n < sizeof link) {
                puts(link);
                fflush(stdout);
                pending = false;
            }
        }
        if (poll && GetTickCount64() >= nextPoll) {
            const ULONGLONG before = GetTickCount64();
            count();
            set("polled", 64);
            const ULONGLONG took = GetTickCount64() - before;
            if (took > stall) stall = took;
            nextPoll = GetTickCount64() + 100;
        }
        if (rebinding && rebind("rebind", "F6")) rebinding = false;
        if (GetTickCount() >= next) {
            char buf[512];
            status(buf, sizeof buf);
            if (FILE* f = fopen("status.txt", "w")) {
                fprintf(f, "%s stall %llu ", buf, stall);
                fclose(f);
            }
            next = GetTickCount() + 500;
        }
        Sleep(16);
    }
    if (testing) {
        auto balanced = reinterpret_cast<int (*)()>(GetProcAddress(ga, "fake_balanced"));
        // Seer is still working, so a worker may be mid-call. Only one that never lets go is a leak.
        const DWORD until = GetTickCount() + 2000;
        while (balanced && !balanced() && GetTickCount() < until) Sleep(1);
        if (!balanced || !balanced()) return 9;
    }
    DestroyWindow(wnd);
    // With exit.flag present a value changes and the process ends at once.
    if (set && GetFileAttributesW(L"exit.flag") != INVALID_FILE_ATTRIBUTES) set("polled", 123);
    return 0;
}
