// RenderGame.exe: a fake game that draws with DirectX 9, 11, 12 or OpenGL, to test
// the in-game overlay. Usage: RenderGame.exe dx9|dx11|dx12|gl <seconds> [recreate]
// With "recreate", halfway through it drops its swap chain (DirectX 9: its device) and
// makes a new one on the same window, as games do on settings changes. Exit code 2
// means that failed. The overlay is drawing again when seer.log says so a second time.
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#include <windows.h>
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
        if (FAILED(factory->CreateSwapChainForHwnd(queue, wnd, &d, nullptr, nullptr, &sc1))) return false;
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

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "dx11";
    bool gl = strcmp(mode, "gl") == 0, dx9 = strcmp(mode, "dx9") == 0, dx12 = strcmp(mode, "dx12") == 0;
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
    if (recreate) Sleep(1500);  // let the overlay watch DXGI before the first swap chain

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
        if (!d12.init(wnd)) {
            printf("no d3d12\n");
            return 1;
        }
    } else if (gl) {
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
    while (GetTickCount64() < end) {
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
        if (dx9) {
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
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->ClearRenderTargetView(rtv, c);
            sc->Present(1, 0);
        }
        Sleep(16);
    }
    return 0;
}
