// FakeUnity.exe: a windowed "game" that loads the fake GameAssembly.dll next to it
// and imports version.dll, to test Seer's IL2CPP engine. It pumps messages on its
// main thread like Unity does, and writes the player's state to status.txt.
// Usage: FakeUnity.exe <seconds>
#include <windows.h>

#include <cstdio>
#include <cstdlib>

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, m, w, l);
}

int main(int argc, char** argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 20;
    GetFileVersionInfoSizeW(L"kernel32.dll", nullptr);  // keeps the version.dll import
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FakeUnity";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowW(L"FakeUnity", L"Fake IL2CPP Game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    HMODULE ga = LoadLibraryW(L"GameAssembly.dll");
    if (!ga) return 2;
    auto setup = (void (*)())GetProcAddress(ga, "fake_setup");
    auto status = (void (*)(char*, int))GetProcAddress(ga, "fake_status");
    setup();
    DWORD end = GetTickCount() + seconds * 1000, next = 0;
    while (GetTickCount() < end) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) end = 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (GetTickCount() >= next) {
            char buf[512];
            status(buf, sizeof buf);
            if (FILE* f = fopen("status.txt", "w")) {
                fputs(buf, f);
                fclose(f);
            }
            next = GetTickCount() + 500;
        }
        Sleep(16);
    }
    DestroyWindow(wnd);
    return 0;
}
