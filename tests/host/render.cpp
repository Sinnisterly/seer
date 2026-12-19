// RenderGame.exe: a fake game that draws with DirectX 11 or OpenGL, to test the
// in-game overlay. Usage: RenderGame.exe dx11|gl <seconds>
#include <windows.h>
#include <d3d11.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, m, w, l);
}

int main(int argc, char** argv)
{
    bool gl = argc > 1 && strcmp(argv[1], "gl") == 0;
    int seconds = argc > 2 ? atoi(argv[2]) : 20;
    DWORD h = 0;
    GetFileVersionInfoSizeW(L"kernel32.dll", &h);  // loads version.dll like a real game
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RenderGame";
    wc.style = CS_OWNDC;
    RegisterClassW(&wc);
    HWND wnd = CreateWindowW(wc.lpszClassName, L"Render Game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 1024, 640, nullptr, nullptr, wc.hInstance, nullptr);

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    HDC dc = GetDC(wnd);
    if (gl) {
        PIXELFORMATDESCRIPTOR pfd{ sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
        SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
        wglMakeCurrent(dc, wglCreateContext(dc));
    } else {
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 1;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = wnd;
        d.SampleDesc.Count = 1;
        d.Windowed = TRUE;
        if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx))) {
            printf("no d3d11\n");
            return 1;
        }
        ID3D11Texture2D* back = nullptr;
        sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
        dev->CreateRenderTargetView(back, nullptr, &rtv);
        back->Release();
    }
    using GlClear = void(WINAPI*)(unsigned);
    using GlColor = void(WINAPI*)(float, float, float, float);
    HMODULE ogl = GetModuleHandleW(L"opengl32.dll");
    auto clear = ogl ? (GlClear)GetProcAddress(ogl, "glClear") : nullptr;
    auto color = ogl ? (GlColor)GetProcAddress(ogl, "glClearColor") : nullptr;
    ULONGLONG end = GetTickCount64() + seconds * 1000ull;
    MSG msg;
    while (GetTickCount64() < end) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (gl) {
            color(0.12f, 0.2f, 0.32f, 1);
            clear(0x4000);
            SwapBuffers(dc);
        } else {
            float c[4] = { 0.12f, 0.2f, 0.32f, 1 };
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, c);
            sc->Present(1, 0);
        }
        Sleep(16);
    }
    return 0;
}
