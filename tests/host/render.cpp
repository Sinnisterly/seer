// RenderGame.exe: a fake game that draws with DirectX 9, 11, 12 or OpenGL, to test
// the in-game overlay. Usage: RenderGame.exe dx9|dx11|dx12|dx12comp|gl <seconds> [recreate]
// With "recreate", halfway through it drops its swap chain (DirectX 9: its device) and
// makes a new one on the same window, as games do on settings changes. Exit code 2
// means that failed. The overlay is drawing again when seer.log says so a second time.
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3d9.h>
#include <dxgi1_4.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(h, m, w, l);
}

struct Dx12
{
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    IDXGIFactory2* factory = nullptr;
    IDXGISwapChain3* sc = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    ID3D12Resource* back[2] = {};
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 value = 0;
    HANDLE event = nullptr;
    UINT step = 0;

    bool composition = false;  // a swap chain for DirectComposition, which names no window

    bool init(HWND wnd)
    {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev))) return false;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue))) return false;
        IDXGIFactory2* f = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void**)&f))) return false;
        factory = f;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 2;
        dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&heap);
        step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        if (!make_chain(wnd)) return false;
        dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&alloc);
        dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&list);
        list->Close();
        dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&fence);
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return sc && list && fence;
    }

    bool make_chain(HWND wnd)
    {
        for (auto*& b : back)
            if (b) { b->Release(); b = nullptr; }
        if (sc) { sc->Release(); sc = nullptr; }
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.BufferCount = 2;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.SampleDesc.Count = 1;
        IDXGISwapChain1* sc1 = nullptr;
        if (composition) {
            RECT area{};
            GetClientRect(wnd, &area);
            d.Width = area.right;
            d.Height = area.bottom;
            if (FAILED(factory->CreateSwapChainForComposition(queue, &d, nullptr, &sc1))) return false;
        } else if (FAILED(factory->CreateSwapChainForHwnd(queue, wnd, &d, nullptr, nullptr, &sc1))) return false;
        sc1->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&sc);
        sc1->Release();
        for (UINT i = 0; i < 2; i++) {
            sc->GetBuffer(i, __uuidof(ID3D12Resource), (void**)&back[i]);
            D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += i * step;
            dev->CreateRenderTargetView(back[i], nullptr, h);
        }
        return sc != nullptr;
    }

    void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
    {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = r;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = from;
        b.Transition.StateAfter = to;
        list->ResourceBarrier(1, &b);
    }

    void frame()
    {
        UINT i = sc->GetCurrentBackBufferIndex();
        alloc->Reset();
        list->Reset(alloc, nullptr);
        barrier(back[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += i * step;
        float c[4] = { 0.12f, 0.2f, 0.32f, 1 };
        list->ClearRenderTargetView(h, c, 0, nullptr);
        barrier(back[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list->Close();
        ID3D12CommandList* lists[] = { list };
        queue->ExecuteCommandLists(1, lists);
        sc->Present(1, 0);
        queue->Signal(fence, ++value);
        if (fence->GetCompletedValue() < value) {
            fence->SetEventOnCompletion(value, event);
            WaitForSingleObject(event, 1000);
        }
    }
};

// One DirectX 10 frame. True when something was drawn over the clear colour in the top left.
static bool frame10(ID3D10Device* dev, IDXGISwapChain* sc, const float (&colour)[4])
{
    ID3D10Texture2D *back = nullptr, *copy = nullptr;
    ID3D10RenderTargetView* rtv = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&back)))) return false;
    dev->CreateRenderTargetView(back, nullptr, &rtv);
    dev->ClearRenderTargetView(rtv, colour);
    sc->Present(1, 0);
    D3D10_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    d.Usage = D3D10_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    bool drew = false;
    D3D10_MAPPED_TEXTURE2D m{};
    if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &copy))) {
        dev->CopyResource(copy, back);
        if (SUCCEEDED(copy->Map(0, D3D10_MAP_READ, 0, &m))) {
            // The status text's box starts at 10,10. The far corner keeps the clear colour.
            auto at = [&](UINT x, UINT y) { return *reinterpret_cast<const UINT*>(static_cast<const char*>(m.pData) + y * m.RowPitch + x * 4); };
            drew = at(14, 14) != at(d.Width - 4, d.Height - 4);
            copy->Unmap(0);
        }
        copy->Release();
    }
    rtv->Release();
    back->Release();
    return drew;
}

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "dx11";
    bool gl = strcmp(mode, "gl") == 0, dx9 = strcmp(mode, "dx9") == 0, dx12 = strncmp(mode, "dx12", 4) == 0;
    bool dx10 = strcmp(mode, "dx10") == 0;
    // gdi never touches a graphics DLL. late does the same, then starts DirectX 11 after 30 seconds: a busy computer counts the 15 seconds slowly.
    bool late = strcmp(mode, "late") == 0, gdi = late || strcmp(mode, "gdi") == 0;
    int seconds = argc > 2 ? atoi(argv[2]) : 20;
    bool recreate = argc > 3 && strcmp(argv[3], "recreate") == 0;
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
    IDirect3DDevice9* d9 = nullptr;
    Dx12 d12;
    ID3D10Device* dev10 = nullptr;
    bool drew = false;
    if (recreate) Sleep(1500);  // let the overlay watch DXGI before the first swap chain

    auto start11 = [&] {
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
        return 0;
    };
    // A flip model chain, which Windows refuses while the old one on the window is still held.
    auto recreate11 = [&] {
        IDXGIFactory2* f = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), (void**)&f))) return false;
        if (rtv) { rtv->Release(); rtv = nullptr; }
        if (sc) { sc->Release(); sc = nullptr; }
        ctx->ClearState();
        ctx->Flush();
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 2;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = wnd;
        d.SampleDesc.Count = 1;
        d.Windowed = TRUE;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        const HRESULT hr = f->CreateSwapChain(dev, &d, &sc);
        f->Release();
        if (FAILED(hr)) { printf("swap chain not recreated: 0x%08lX\n", hr); return false; }
        ID3D11Texture2D* back = nullptr;
        sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
        dev->CreateRenderTargetView(back, nullptr, &rtv);
        back->Release();
        return true;
    };
    IDirect3D9* d3d = nullptr;
    D3DPRESENT_PARAMETERS pp{};
    if (dx9) {
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_UNKNOWN;
        pp.hDeviceWindow = wnd;
        if (!d3d || FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &d9))) {
            printf("no d3d9\n");
            return 1;
        }
    } else if (dx12) {
        d12.composition = strcmp(mode, "dx12comp") == 0;
        if (!d12.init(wnd)) {
            printf("no d3d12\n");
            return 1;
        }
    } else if (gl) {
        PIXELFORMATDESCRIPTOR pfd{ sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
        SetPixelFormat(dc, ChoosePixelFormat(dc, &pfd), &pfd);
        wglMakeCurrent(dc, wglCreateContext(dc));
    } else if (dx10) {
        DXGI_SWAP_CHAIN_DESC d{};
        d.BufferCount = 1;
        d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = wnd;
        d.SampleDesc.Count = 1;
        d.SwapEffect = DXGI_SWAP_EFFECT_SEQUENTIAL;  // the back buffer can still be read after Present
        d.Windowed = TRUE;
        if (FAILED(D3D10CreateDeviceAndSwapChain(nullptr, D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_SDK_VERSION, &d, &sc, &dev10))) {
            printf("no d3d10\n");
            return 1;
        }
    } else if (!gdi) {
        if (int failed = start11()) return failed;
        if (recreate && !recreate11()) return 2;  // start on a flip model chain
    }
    using GlClear = void(WINAPI*)(unsigned);
    using GlColor = void(WINAPI*)(float, float, float, float);
    HMODULE ogl = GetModuleHandleW(L"opengl32.dll");
    auto clear = ogl ? (GlClear)GetProcAddress(ogl, "glClear") : nullptr;
    auto color = ogl ? (GlColor)GetProcAddress(ogl, "glClearColor") : nullptr;
    ULONGLONG end = GetTickCount64() + seconds * 1000ull;
    ULONGLONG change = recreate ? GetTickCount64() + seconds * 500ull : ~0ull;
    MSG msg;
    ULONGLONG wake = late ? GetTickCount64() + 30000 : ~0ull;
    while (GetTickCount64() < end) {
        if (GetTickCount64() >= wake) {
            wake = ~0ull;
            if (int failed = start11()) return failed;
            gdi = false;
        }
        if (GetTickCount64() >= change) {
            change = ~0ull;
            if (dx12) {
                if (!d12.make_chain(wnd)) { printf("swap chain not recreated\n"); return 2; }
            } else if (dx9) {
                d9->Release();
                if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &d9))) return 2;
            } else if (!gl && !recreate11()) return 2;
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (gdi) {
            RECT area{};
            GetClientRect(wnd, &area);
            FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)));
        } else if (dx9) {
            d9->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(31, 51, 82), 1.0f, 0);
            d9->BeginScene();
            d9->EndScene();
            d9->Present(nullptr, nullptr, nullptr, nullptr);
        } else if (dx12) {
            d12.frame();
        } else if (gl) {
            color(0.12f, 0.2f, 0.32f, 1);
            clear(0x4000);
            SwapBuffers(dc);
        } else {
            float c[4] = { 0.12f, 0.2f, 0.32f, 1 };
            if (ctx) {  // dx10 has none: it clears its own way, and looks for Seer's status text
                ctx->OMSetRenderTargets(1, &rtv, nullptr);
                ctx->ClearRenderTargetView(rtv, c);
                sc->Present(1, 0);
            } else {
                drew |= frame10(dev10, sc, c);
            }
        }
        Sleep(16);
    }
    // For the fallback test: is Seer's menu window there, over this game?
    HWND menu = nullptr;
    while ((menu = FindWindowExW(nullptr, menu, L"SeerMenuWindow", nullptr)) && GetWindow(menu, GW_OWNER) != wnd) {}
    printf("menu window %d\n", menu ? 1 : 0);
    if (dx10) printf("drew %d\n", drew ? 1 : 0);
    return 0;
}
