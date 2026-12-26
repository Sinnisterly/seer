// The runtime's own in-game overlay: the status text in the top left and the menu
// built in the dashboard. Draws with Dear ImGui over DirectX 9, 11, 12, Vulkan or OpenGL.
//
// It hooks IDXGISwapChain::Present (found through a throwaway swap chain, and through
// the game's own swap chains as DXGI makes them), IDirect3DDevice9::EndScene and
// wglSwapBuffers, and for Vulkan vkQueuePresentKHR (see vulkan.hpp). Whichever the game calls first wins. Hooks go in as each graphics
// DLL shows up. All graphics DLLs are loaded at runtime, so the proxy DLL never imports
// d3d9, d3d11, d3d12, dxgi, vulkan-1, opengl32 or d3dcompiler.
//
// This file is its own object library. Mods that ship their own ImGui build with
// NO_OVERLAY and draw the menu themselves (see loathe/menu.hpp).
//
// When nothing can be drawn inside the game, window.cpp shows the same menu over it.
#include "core/unity_close.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/guard.hpp"
#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "cursor_hold.hpp"
#include "rows.hpp"
#include "window.hpp"

#include <windows.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d12.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_vulkan.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// The patched DX11 backend calls this instead of D3DCompile.
extern "C" HRESULT WINAPI loathe_D3DCompile(LPCVOID src, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines, ID3DInclude* inc,
                                            LPCSTR entry, LPCSTR target, UINT f1, UINT f2, ID3DBlob** code, ID3DBlob** errors)
{
    using Fn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    static Fn fn = [] {
        for (auto* n : { L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll" })
            if (HMODULE h = LoadLibraryW(n))
                if (auto f = reinterpret_cast<Fn>(GetProcAddress(h, "D3DCompile"))) return f;
        return Fn(nullptr);
    }();
    if (!fn) return E_NOTIMPL;
    return fn(src, size, name, defines, inc, entry, target, f1, f2, code, errors);
}

namespace loathe::overlay {

namespace {
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);
using EndSceneFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using Reset9Fn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using SwapFn = BOOL(WINAPI*)(HDC);

PresentFn o_present = nullptr;
Present1Fn o_present1 = nullptr;
ResizeFn o_resize = nullptr;
Resize1Fn o_resize1 = nullptr;
// A second set for swap chains whose code differs from the probe's (DX12 swap chains
// under Wine and Proton, for example). Filled when DXGI makes such a swap chain.
PresentFn o_present12 = nullptr;
Present1Fn o_present1_12 = nullptr;
ResizeFn o_resize12 = nullptr;
Resize1Fn o_resize1_12 = nullptr;
using MakeScFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using MakeScHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
                                                 IDXGIOutput*, IDXGISwapChain1**);
MakeScFn o_make_sc = nullptr;
MakeScHwndFn o_make_sc_hwnd = nullptr;
using MakeScCompFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
MakeScCompFn o_make_sc_comp = nullptr;
using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
ExecuteFn o_execute = nullptr;
EndSceneFn o_end_scene = nullptr;
Reset9Fn o_reset9 = nullptr;
SwapFn o_swap = nullptr;

enum Backend { NONE = 0, DX11 = 1, GL = 2, DX9 = 3, DX12 = 4, VULKAN = 5 };
std::atomic<int> g_backend{ NONE };
std::atomic<bool> g_broken{ false };
std::atomic<bool> g_frames{ false };  // the game has shown a frame through a hooked call

// Test switch, read once: SEER_TEST_IMGUI_FAIL=1 makes ImGui fail to start inside the game and
// =crash makes it crash in its first frame, so the menu window has to take over.
int test_fail()
{
    static const int mode = [] {
        wchar_t text[8]{};
        DWORD n = GetEnvironmentVariableW(L"SEER_TEST_IMGUI_FAIL", text, 8);
        return !n ? 0 : !wcscmp(text, L"crash") ? 2 : 1;
    }();
    return mode;
}
HWND g_hwnd = nullptr;
WNDPROC g_wndproc = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
IDirect3DDevice9* g_dev9 = nullptr;
bool g_inited = false;
// Drawing and letting go of a swap chain can come from different game threads.
std::recursive_mutex g_draw_mutex;
// ImGui's input, written by the window procedure and read by the frame. Never held
// while drawing, which can send messages to the window thread.
std::recursive_timed_mutex g_input_mutex;

Frame g_frame;
Rows g_rows;

void refresh() { g_frame.refresh("imgui"); }

bool anything_to_draw() { return g_frame.hint_shown() || g_frame.menu_shown() || g_frame.hud_shown(); }

LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if ((msg == WM_CLOSE || msg == WM_DESTROY) && h == g_hwnd && GetModuleHandleW(L"GameAssembly.dll")) {
        wchar_t name[64]{};
        if (GetClassNameW(h, name, 64) && !wcscmp(name, L"UnityWndClass")) {
            if (msg == WM_CLOSE) detail::unity_close_requested();
            else detail::unity_window_destroyed();
        }
    }
    if (g_inited && !g_broken && g_frame.visible) {
        // Timed, so a crash that left the lock held can never hang the window.
        if (std::unique_lock input(g_input_mutex, std::chrono::milliseconds(100)); input)
            ImGui_ImplWin32_WndProcHandler(h, msg, w, l);
        auto& io = ImGui::GetIO();
        bool mouse = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_INPUT;
        bool keys = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_CHAR;
        // While the menu is open the game does not get the mouse, and keys only when ImGui does not want them.
        if (mouse || (keys && io.WantCaptureKeyboard)) return msg == WM_INPUT ? DefWindowProcW(h, msg, w, l) : 0;
        if (msg == WM_SETCURSOR && io.WantCaptureMouse) return TRUE;
    }
    return CallWindowProcW(g_wndproc, h, msg, w, l);
}

bool init_common(HWND hwnd)
{
    if (test_fail() == 1) return false;
    g_hwnd = hwnd;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // the window position is not worth a file in the game folder
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    g_rows.act = [](json a) {
        try {
            menu::act(a);
        } catch (...) {
        }
    };
    g_wndproc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(wndproc)));
    return g_wndproc != nullptr;
}

// ImGui and the window hook outlive swap chains and devices. They are only made again
// for a new window, after the old one is gone.
bool attach_window(HWND hwnd)
{
    if (g_wndproc && hwnd == g_hwnd) return true;
    if (g_wndproc) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_wndproc = nullptr;
    }
    return init_common(hwnd) && ImGui_ImplWin32_Init(hwnd);
}

// True while another window still has the overlay.
bool taken(HWND w) { return g_wndproc && w != g_hwnd && IsWindow(g_hwnd); }

// A composition swap chain names no window: it shows in the game's own.
HWND window_or_game(HWND w) { return w ? w : g_wndproc && IsWindow(g_hwnd) ? g_hwnd : game_window(); }

HWND window_of(IDXGISwapChain* sc)
{
    DXGI_SWAP_CHAIN_DESC d{};
    return SUCCEEDED(sc->GetDesc(&d)) ? window_or_game(d.OutputWindow) : nullptr;
}

// The menu's font and pictures follow its look. Called before each renderer's own new frame:
// true when the font texture it made is stale and has to go.
bool stale_fonts()
{
    RECT client{};
    GetClientRect(g_hwnd, &client);
    return g_rows.prepare(g_frame.menu, (float)(client.bottom - client.top));
}

void begin_frame()
{
    auto& io = ImGui::GetIO();
    {
        std::lock_guard input(g_input_mutex);
        ImGui_ImplWin32_NewFrame();
        io.MouseDrawCursor = g_frame.visible;
        ImGui::NewFrame();
    }
    draw_hint(g_frame.hint);
    g_rows.hud(g_frame.menu, g_frame.menu_shown(), GetTickCount64());
    if (g_frame.menu_shown()) g_rows.window(g_frame.menu, GetTickCount64());
    if (test_fail() == 2) *static_cast<volatile int*>(nullptr) = 1;
    ImGui::Render();
}

void make_rtv(IDXGISwapChain* sc)
{
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back) {
        g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
        back->Release();
    }
}

void crashed(const GuardResult& g)
{
    g_broken = true;
    log::error("Overlay", "The overlay crashed ({}) and turned itself off. The game keeps running.", exception_name(g.code));
}

// ---- DirectX 12 -----------------------------------------------------------------
// The overlay records its own small command list each frame and runs it on the queue
// the game presents with. A DX12 swap chain's GetDevice returns that queue.

struct Dx12
{
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;     // the queue the game presents with
    IDXGISwapChain* sc = nullptr;
    IDXGISwapChain3* sc3 = nullptr;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    ID3D12DescriptorHeap* srv_heap = nullptr;
    UINT rtv_step = 0;
    std::vector<ID3D12Resource*> back;
    std::vector<ID3D12CommandAllocator*> alloc;
    std::vector<UINT64> done_at;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    UINT64 value = 0;
    HANDLE event = nullptr;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool imgui = false;
} g12;

void wait_gpu12(DWORD ms)
{
    if (!g12.queue || !g12.fence) return;
    g12.queue->Signal(g12.fence, ++g12.value);
    if (g12.fence->GetCompletedValue() < g12.value && SUCCEEDED(g12.fence->SetEventOnCompletion(g12.value, g12.event)))
        WaitForSingleObject(g12.event, ms);
}

void release_buffers12()
{
    for (auto* b : g12.back)
        if (b) b->Release();
    g12.back.clear();
}

// Back buffers, their render target views and one command allocator per buffer.
bool make_buffers12()
{
    DXGI_SWAP_CHAIN_DESC d{};
    if (FAILED(g12.sc->GetDesc(&d)) || d.BufferCount == 0 || d.BufferCount > 16) return false;
    UINT n = d.BufferCount;
    if (!g12.rtv_heap || g12.alloc.size() < n) {
        if (g12.rtv_heap) g12.rtv_heap->Release();
        g12.rtv_heap = nullptr;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 16;
        if (FAILED(g12.dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g12.rtv_heap)))) return false;
        g12.rtv_step = g12.dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        while (g12.alloc.size() < n) {
            ID3D12CommandAllocator* a = nullptr;
            if (FAILED(g12.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&a)))) return false;
            g12.alloc.push_back(a);
            g12.done_at.push_back(0);
        }
    }
    for (UINT i = 0; i < n; i++) {
        ID3D12Resource* b = nullptr;
        if (FAILED(g12.sc->GetBuffer(i, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&b))) || !b) {
            release_buffers12();
            return false;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE h = g12.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)i * g12.rtv_step;
        g12.dev->CreateRenderTargetView(b, nullptr, h);
        g12.back.push_back(b);
    }
    // A new format after a resize needs the ImGui backend made again.
    if (g12.imgui && d.BufferDesc.Format != g12.format) {
        ImGui_ImplDX12_Shutdown();
        g12.imgui = false;
    }
    if (!g12.imgui) {
        ImGui_ImplDX12_InitInfo info;
        info.Device = g12.dev;
        info.CommandQueue = g12.queue;
        info.NumFramesInFlight = (int)n;
        info.RTVFormat = d.BufferDesc.Format;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.SrvDescriptorHeap = g12.srv_heap;
        info.LegacySingleSrvCpuDescriptor = g12.srv_heap->GetCPUDescriptorHandleForHeapStart();
        info.LegacySingleSrvGpuDescriptor = g12.srv_heap->GetGPUDescriptorHandleForHeapStart();
        if (!ImGui_ImplDX12_Init(&info)) return false;
        g12.format = d.BufferDesc.Format;
        g12.imgui = true;
    }
    return true;
}

bool init_dx12(IDXGISwapChain* sc, ID3D12Device* dev)
{
    g12.dev = dev;
    g12.sc = sc;
    if (FAILED(sc->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&g12.sc3))) || !g12.sc3) return false;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = 1;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&g12.srv_heap)))) return false;
    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&g12.fence)))) return false;
    g12.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWND w = window_of(sc);
    if (!g12.event || !w || !attach_window(w)) return false;
    if (!make_buffers12()) return false;
    ID3D12CommandAllocator* a = g12.alloc[0];
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, a, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&g12.list)))) return false;
    g12.list->Close();
    return true;
}

void barrier12(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    g12.list->ResourceBarrier(1, &b);
}

void draw_dx12(IDXGISwapChain* sc)
{
    if (sc != g12.sc) return;  // another swap chain (a launcher or second window)
    if (g12.back.empty() && !make_buffers12()) return;
    UINT i = g12.sc3->GetCurrentBackBufferIndex();
    if (i >= g12.back.size() || i >= g12.alloc.size()) return;
    // The allocator for this buffer may still be in use by the GPU from a few frames ago.
    if (g12.fence->GetCompletedValue() < g12.done_at[i]) {
        if (FAILED(g12.fence->SetEventOnCompletion(g12.done_at[i], g12.event)) || WaitForSingleObject(g12.event, 200) != WAIT_OBJECT_0) return;
    }
    if (FAILED(g12.alloc[i]->Reset()) || FAILED(g12.list->Reset(g12.alloc[i], nullptr))) return;
    if (stale_fonts()) {
        wait_gpu12(5000);  // earlier frames still read the old texture
        ImGui_ImplDX12_InvalidateDeviceObjects();
    }
    ImGui_ImplDX12_NewFrame();
    begin_frame();
    barrier12(g12.back[i], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE h = g12.rtv_heap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += (SIZE_T)i * g12.rtv_step;
    g12.list->OMSetRenderTargets(1, &h, FALSE, nullptr);
    g12.list->SetDescriptorHeaps(1, &g12.srv_heap);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g12.list);
    barrier12(g12.back[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (FAILED(g12.list->Close())) return;
    ID3D12CommandList* lists[] = { g12.list };
    g12.queue->ExecuteCommandLists(1, lists);
    g12.queue->Signal(g12.fence, ++g12.value);
    g12.done_at[i] = g12.value;
}

// ---- DirectX 11 and 12: the shared Present hook ----------------------------------

thread_local bool t_in_present = false;  // Present1 and Present can call each other inside DXGI

ID3D12CommandQueue* find_queue(IDXGISwapChain* sc, ID3D12Device* dev, std::string& how);
void release_renderer();

void init_dxgi(IDXGISwapChain* sc)
{
    // Windows runs DirectX 10 on DirectX 11 and hands out a DirectX 11 device for its swap chain,
    // but nothing drawn with that device shows. The menu window covers these games.
    if (ID3D10Device* ten = nullptr; SUCCEEDED(sc->GetDevice(__uuidof(ID3D10Device), reinterpret_cast<void**>(&ten))) && ten) {
        ten->Release();
        g_broken = true;
        log::warn("Overlay", "Seer does not draw inside DirectX 10 games");
        return;
    }
    if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) && g_dev) {
        g_dev->GetImmediateContext(&g_ctx);
        HWND w = window_of(sc);
        if (!w || !attach_window(w) || !ImGui_ImplDX11_Init(g_dev, g_ctx)) {
            g_broken = true;
            log::warn("Overlay", "Could not set up ImGui on DirectX 11");
            return;
        }
        g_backend = DX11;
        g_inited = true;
        self::set_graphics("dx11", true);
        log::info("Overlay", "Drawing on DirectX 11");
        return;
    }
    // A back buffer always says which device it is on, whatever the swap chain says.
    ID3D12Device* d12 = nullptr;
    if (ID3D12Resource* back = nullptr; SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&back))) && back) {
        back->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&d12));
        back->Release();
    }
    if (!d12) {
        g_broken = true;
        log::warn("Overlay", "This swap chain is neither DirectX 11 nor DirectX 12");
        return;
    }
    std::string how;
    ID3D12CommandQueue* q = find_queue(sc, d12, how);
    if (!q) {
        d12->Release();
        if (how.empty()) return;  // still watching the game's queues
        g_broken = true;
        log::warn("Overlay", "Could not obtain a DirectX 12 command queue: {}", how);
        return;
    }
    log::info("Overlay", "DirectX 12 command queue {}", how);
    g12.queue = q;
    if (!init_dx12(sc, d12)) {
        g_backend = DX12;
        release_renderer();  // held back buffers would make the game's next resize fail
        g_broken = true;
        log::warn("Overlay", "Could not set up ImGui on DirectX 12");
        return;
    }
    g_backend = DX12;
    g_inited = true;
    self::set_graphics("dx12", true);
    log::info("Overlay", "Drawing on DirectX 12");
}

// Lets go of everything belonging to the swap chain or device; the next frame sets it
// up again. Called with g_draw_mutex held.
template <class T> void drop(T*& p)
{
    if (p) p->Release();
    p = nullptr;
}

void release_renderer()
{
    if (g_backend == DX11) {
        ImGui_ImplDX11_Shutdown();
        drop(g_rtv);
        drop(g_ctx);
        drop(g_dev);
    } else if (g_backend == DX12) {
        wait_gpu12(1000);
        if (g12.imgui) ImGui_ImplDX12_Shutdown();
        release_buffers12();
        for (auto*& a : g12.alloc) drop(a);
        drop(g12.list);
        drop(g12.fence);
        drop(g12.rtv_heap);
        drop(g12.srv_heap);
        drop(g12.sc3);
        drop(g12.queue);
        drop(g12.dev);
        if (g12.event) CloseHandle(g12.event);
        g12 = {};
    } else if (g_backend == DX9) {
        ImGui_ImplDX9_Shutdown();
        g_dev9 = nullptr;
    } else {
        return;
    }
    g_inited = false;
    g_backend = NONE;
}

// Windows refuses a new swap chain on a window while anything of the old one is held.
void before_swap_chain(HWND w)
{
    std::lock_guard lock(g_draw_mutex);
    if (g_broken || (g_backend != DX11 && g_backend != DX12) || taken(w)) return;
    auto g = guarded([&] { release_renderer(); });
    if (!g.ok) crashed(g);
}

#ifdef _MSC_VER
#define CALLER _ReturnAddress()
#else
#define CALLER __builtin_return_address(0)
#endif

HMODULE module_at(void* code)
{
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(code), &m);
    return m;
}

void on_present(IDXGISwapChain* sc, void* caller)
{
    // Vulkan drivers can show their frames through a DXGI swap chain of their own. That is a
    // Vulkan game, and the Vulkan hooks draw in it.
    if (g_backend == NONE && GetModuleHandleW(L"vulkan-1.dll"))
        if (HMODULE m = module_at(caller); m && GetProcAddress(m, "vk_icdGetInstanceProcAddr")) {
            self::set_graphics("vulkan", true);
            return;
        }
    g_frames = true;
    std::lock_guard lock(g_draw_mutex);
    int b = g_backend;
    if (g_broken || t_in_present || (b != NONE && b != DX11 && b != DX12)) return;
    t_in_present = true;
    auto g = guarded([&] {
        refresh();
        if (!g_inited) {
            // No window yet: a composition swap chain can come before the game shows one.
            if (const HWND w = window_of(sc); !anything_to_draw() || !w || taken(w)) return;
            init_dxgi(sc);
            if (!g_inited) return;
        }
        // A second window's swap chain must not be handed this one's views.
        if (!anything_to_draw() || window_of(sc) != g_hwnd) return;
        if (g_backend == DX12) {
            draw_dx12(sc);
            return;
        }
        if (!g_rtv) make_rtv(sc);
        if (!g_rtv) return;
        if (stale_fonts()) ImGui_ImplDX11_InvalidateDeviceObjects();
        ImGui_ImplDX11_NewFrame();
        begin_frame();
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    });
    t_in_present = false;
    if (!g.ok) crashed(g);
}

HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc, CALLER);
    return o_present(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p)
{
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc, CALLER);
    return o_present1(sc, sync, flags, p);
}

HRESULT STDMETHODCALLTYPE present12(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc, CALLER);
    return o_present12(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE present1_12(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p)
{
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc, CALLER);
    return o_present1_12(sc, sync, flags, p);
}

// Back buffers must be let go of before the game can resize them.
void before_resize(IDXGISwapChain* sc)
{
    std::lock_guard lock(g_draw_mutex);
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    if (g_backend == DX12 && sc == g12.sc) {
        auto g = guarded([&] {
            wait_gpu12(1000);
            release_buffers12();
        });
        if (!g.ok) crashed(g);
    }
}

HRESULT STDMETHODCALLTYPE resize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
{
    before_resize(sc);
    return o_resize(sc, count, w, h, fmt, flags);
}

HRESULT STDMETHODCALLTYPE resize1(IDXGISwapChain3* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags, const UINT* mask, IUnknown* const* queues)
{
    before_resize(sc);
    return o_resize1(sc, count, w, h, fmt, flags, mask, queues);
}

HRESULT STDMETHODCALLTYPE resize12(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
{
    before_resize(sc);
    return o_resize12(sc, count, w, h, fmt, flags);
}

HRESULT STDMETHODCALLTYPE resize1_12(IDXGISwapChain3* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags, const UINT* mask, IUnknown* const* queues)
{
    before_resize(sc);
    return o_resize1_12(sc, count, w, h, fmt, flags, mask, queues);
}

// Hooks a swap chain's own functions when they are not the ones hooked already.
std::mutex g_install_mutex;
struct HookedFns
{
    void *present = nullptr, *present1 = nullptr, *resize = nullptr, *resize1 = nullptr;
    void *present_b = nullptr, *present1_b = nullptr, *resize_b = nullptr, *resize1_b = nullptr;
} g_fns;

template <class Fn> bool hook_now(const char* name, void* target, Fn detour, Fn* orig)
{
    if (!target || !hooks::create(name, reinterpret_cast<uintptr_t>(target), detour, orig)) return false;
    hooks::enable(name);
    return true;
}

// Two sets of hooks: the first swap chain code seen, and a second when another swap
// chain uses different code (a DX12 swap chain under Wine and Proton, for example).
template <class Fn> void hook_slot(void* fn, void*& a, void*& b, const char* na, const char* nb, Fn da, Fn* oa, Fn db, Fn* ob)
{
    if (!fn || fn == a || fn == b) return;
    if (!a) {
        if (hook_now(na, fn, da, oa)) a = fn;
    } else if (!b) {
        if (hook_now(nb, fn, db, ob)) b = fn;
    }
}

void adopt_locked(IUnknown* obj)
{
    if (!obj) return;
    IDXGISwapChain* sc = nullptr;
    if (FAILED(obj->QueryInterface(__uuidof(IDXGISwapChain), reinterpret_cast<void**>(&sc))) || !sc) return;
    void** vt = *reinterpret_cast<void***>(sc);
    auto& F = g_fns;
    hook_slot(vt[8], F.present, F.present_b, "overlay.present", "overlay.present_b", &present, &o_present, &present12, &o_present12);
    hook_slot(vt[13], F.resize, F.resize_b, "overlay.resize", "overlay.resize_b", &resize, &o_resize, &resize12, &o_resize12);
    IDXGISwapChain3* sc3 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&sc3))) && sc3) {
        void** v3 = *reinterpret_cast<void***>(sc3);
        hook_slot(v3[22], F.present1, F.present1_b, "overlay.present1", "overlay.present1_b", &present1, &o_present1, &present1_12, &o_present1_12);
        hook_slot(v3[39], F.resize1, F.resize1_b, "overlay.resize1", "overlay.resize1_b", &resize1, &o_resize1, &resize1_12, &o_resize1_12);
        sc3->Release();
    }
    sc->Release();
}

void adopt(IUnknown* obj)
{
    std::lock_guard lock(g_install_mutex);
    adopt_locked(obj);
}

// For a DX12 swap chain, the "device" passed in is the command queue it presents with.
std::mutex g_queue_mutex;
std::vector<std::pair<IUnknown*, ID3D12CommandQueue*>> g_sc_queues;

// One object can be handed out as different pointers. Its IUnknown is always the same.
IUnknown* identity(IUnknown* obj)
{
    IUnknown* u = nullptr;
    if (obj && SUCCEEDED(obj->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&u))) && u) u->Release();
    return u;
}

void remember_queue(IUnknown* sc, IUnknown* dev)
{
    ID3D12CommandQueue* q = nullptr;
    if (!sc || !dev || FAILED(dev->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q))) || !q) return;
    std::lock_guard lock(g_queue_mutex);
    if (g_sc_queues.size() >= 16) {
        g_sc_queues.front().second->Release();
        g_sc_queues.erase(g_sc_queues.begin());
    }
    g_sc_queues.emplace_back(identity(sc), q);  // keeps the AddRef from QueryInterface
}

// The last resort: direct queues seen running the game's work, newest last. Each keeps a reference.
struct SeenQueue
{
    ID3D12CommandQueue* q;
    IUnknown* dev;
    DWORD thread;
};
std::vector<SeenQueue> g_seen;  // under g_queue_mutex
std::atomic<bool> g_watch_queues{ false };
int g_queue_tries = 0;

void STDMETHODCALLTYPE execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists)
{
    if (g_watch_queues && q->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        ID3D12Device* dev = nullptr;
        if (SUCCEEDED(q->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) && dev) {
            std::lock_guard lock(g_queue_mutex);
            auto it = std::find_if(g_seen.begin(), g_seen.end(), [&](const SeenQueue& s) { return s.q == q; });
            SeenQueue now{ q, identity(dev), GetCurrentThreadId() };
            if (it != g_seen.end()) g_seen.erase(it);
            else if (g_seen.size() < 8) q->AddRef();
            else {
                g_seen.front().q->Release();
                g_seen.erase(g_seen.begin());
                q->AddRef();
            }
            g_seen.push_back(now);
            dev->Release();
        }
    }
    o_execute(q, n, lists);
}

bool watch_queues(ID3D12Device* dev)
{
    std::lock_guard lock(g_install_mutex);
    if (!o_execute) {
        D3D12_COMMAND_QUEUE_DESC d{};
        d.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ID3D12CommandQueue* q = nullptr;
        if (FAILED(dev->CreateCommandQueue(&d, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q))) || !q) return false;
        void* target = (*reinterpret_cast<void***>(q))[10];  // ExecuteCommandLists
        hook_now("overlay.execute", target, &execute, &o_execute);
        q->Release();
    }
    g_watch_queues = o_execute != nullptr;
    return g_watch_queues;
}

// The queue the swap chain presents with, and how it was found. With no queue, how says why,
// or stays empty while the game's queues are still being watched.
// Test switch: SEER_TEST_DX12_QUEUE=seen acts as if the swap chain says nothing about its queue.
ID3D12CommandQueue* find_queue(IDXGISwapChain* sc, ID3D12Device* dev, std::string& how)
{
    static const bool test_seen = GetEnvironmentVariableW(L"SEER_TEST_DX12_QUEUE", nullptr, 0) != 0;
    ID3D12CommandQueue* q = nullptr;
    // Windows returns the queue from GetDevice. Wine does not, so the one seen at creation is used.
    HRESULT hr = E_FAIL;
    if (!test_seen) {
        hr = sc->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q));
        if (SUCCEEDED(hr) && q) {
            how = "came from the swap chain";
            return q;
        }
    }
    IUnknown* me = identity(sc);
    IUnknown* device = identity(dev);
    bool know_one = false;
    {
        std::lock_guard lock(g_queue_mutex);
        for (auto it = g_sc_queues.rbegin(); !test_seen && it != g_sc_queues.rend(); ++it)
            if (it->first == me) {
                how = "was seen when the swap chain was made";
                it->second->AddRef();
                return it->second;
            }
        // A queue on the presenting thread, or the only direct queue this device has been seen to use.
        const SeenQueue* found = nullptr;
        int on_device = 0;
        for (auto& s : g_seen)
            if (s.dev == device) {
                on_device++;
                if (s.thread == GetCurrentThreadId()) found = &s;
            }
        if (!found && on_device == 1 && g_queue_tries >= 30)
            for (auto& s : g_seen)
                if (s.dev == device) found = &s;
        know_one = on_device > 0;
        if (found) {
            how = "is the game's direct queue on the same device";
            g_watch_queues = false;
            g_queue_tries = 0;
            found->q->AddRef();
            return found->q;
        }
    }
    // Nothing yet: watch for a while, since the game runs its work between frames.
    if (g_queue_tries++ < 120 && watch_queues(dev)) return nullptr;
    g_watch_queues = false;
    how = std::format("the swap chain did not give it (0x{:08X}), none was seen when it was made, and {}", static_cast<unsigned>(hr),
                      know_one ? "several direct queues use its device, none on the presenting thread" : "no direct queue on its device was seen working");
    return nullptr;
}

HRESULT STDMETHODCALLTYPE make_sc(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out)
{
    if (d) before_swap_chain(window_or_game(d->OutputWindow));
    HRESULT hr = o_make_sc(f, dev, d, out);
    if (SUCCEEDED(hr) && out && !g_broken) guarded([&] {
            adopt(*out);
            remember_queue(*out, dev);
        });
    return hr;
}

HRESULT STDMETHODCALLTYPE make_sc_hwnd(IDXGIFactory2* f, IUnknown* dev, HWND w, const DXGI_SWAP_CHAIN_DESC1* d, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs,
                                       IDXGIOutput* o, IDXGISwapChain1** out)
{
    before_swap_chain(w);
    HRESULT hr = o_make_sc_hwnd(f, dev, w, d, fs, o, out);
    if (SUCCEEDED(hr) && out && !g_broken) guarded([&] {
            adopt(*out);
            remember_queue(*out, dev);
        });
    return hr;
}

// For DirectComposition, which Godot uses.
HRESULT STDMETHODCALLTYPE make_sc_comp(IDXGIFactory2* f, IUnknown* dev, const DXGI_SWAP_CHAIN_DESC1* d, IDXGIOutput* o, IDXGISwapChain1** out)
{
    before_swap_chain(window_or_game(nullptr));
    HRESULT hr = o_make_sc_comp(f, dev, d, o, out);
    if (SUCCEEDED(hr) && out && !g_broken) guarded([&] {
            adopt(*out);
            remember_queue(*out, dev);
        });
    return hr;
}

// ---- DirectX 9 ---------------------------------------------------------------------


HWND window9(IDirect3DDevice9* d)
{
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (SUCCEEDED(d->GetCreationParameters(&cp)) && cp.hFocusWindow) return cp.hFocusWindow;
    IDirect3DSwapChain9* sc = nullptr;
    HWND w = nullptr;
    if (SUCCEEDED(d->GetSwapChain(0, &sc)) && sc) {
        D3DPRESENT_PARAMETERS pp{};
        if (SUCCEEDED(sc->GetPresentParameters(&pp))) w = pp.hDeviceWindow;
        sc->Release();
    }
    return w;
}

// EndScene also runs for shadow maps and other off-screen passes. Draw only when the
// game is drawing to the back buffer.
bool on_back_buffer(IDirect3DDevice9* d)
{
    IDirect3DSurface9 *rt = nullptr, *bb = nullptr;
    d->GetRenderTarget(0, &rt);
    d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    bool same = rt && rt == bb;
    if (rt) rt->Release();
    if (bb) bb->Release();
    return same;
}

HRESULT STDMETHODCALLTYPE end_scene(IDirect3DDevice9* d)
{
    g_frames = true;
    int b = g_backend;
    if (g_broken || (b != NONE && b != DX9)) return o_end_scene(d);
    std::lock_guard lock(g_draw_mutex);
    auto g = guarded([&] {
        refresh();
        // The game made a new device for the same window: move over to it.
        if (g_backend == DX9 && d != g_dev9 && !taken(window9(d)) && on_back_buffer(d)) release_renderer();
        if (!g_inited) {
            if (!anything_to_draw()) return;
            HWND w = window9(d);
            if (taken(w)) return;
            if (!w || !attach_window(w) || !ImGui_ImplDX9_Init(d)) {
                g_broken = true;
                log::warn("Overlay", "Could not set up ImGui on DirectX 9");
                return;
            }
            g_dev9 = d;
            g_backend = DX9;
            g_inited = true;
            self::set_graphics("dx9", true);
            log::info("Overlay", "Drawing on DirectX 9");
        }
        if (d != g_dev9 || !anything_to_draw() || !on_back_buffer(d)) return;
        if (stale_fonts()) ImGui_ImplDX9_InvalidateDeviceObjects();
        ImGui_ImplDX9_NewFrame();
        begin_frame();
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
    });
    if (!g.ok) crashed(g);
    return o_end_scene(d);
}

HRESULT STDMETHODCALLTYPE reset9(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp)
{
    // DirectX 9 drops video memory on reset. ImGui makes its textures again on the next frame.
    std::lock_guard lock(g_draw_mutex);
    if (g_backend == DX9 && d == g_dev9) {
        auto g = guarded([&] { ImGui_ImplDX9_InvalidateDeviceObjects(); });
        if (!g.ok) crashed(g);
    }
    return o_reset9(d, pp);
}

// ---- OpenGL ------------------------------------------------------------------------

// True when the caller is a Direct3D DLL. Wine and Proton can run DirectX 9 and 11 on
// OpenGL, and the overlay should draw through the API the game itself uses.
bool from_direct3d(void* ret)
{
    HMODULE m = module_at(ret);
    if (!m) return false;
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    std::wstring name(path, n);
    name = name.substr(name.find_last_of(L"\\/") + 1);
    for (auto& c : name) c = (wchar_t)towlower(c);
    return name.rfind(L"wined3d", 0) == 0 || name.rfind(L"d3d", 0) == 0 || name.rfind(L"dxgi", 0) == 0;
}

BOOL WINAPI swap_buffers(HDC dc)
{
    int b = g_backend;
    if (g_broken || (b != NONE && b != GL)) return o_swap(dc);
    if (b == NONE && from_direct3d(CALLER)) return o_swap(dc);
    g_frames = true;
    auto g = guarded([&] {
            refresh();
            if (!g_inited) {
                if (!anything_to_draw()) return;
                HWND w = WindowFromDC(dc);
                if (!w || !init_common(w) || !ImGui_ImplWin32_InitForOpenGL(w) || !ImGui_ImplOpenGL3_Init()) {
                    g_broken = true;
                    log::warn("Overlay", "Could not set up ImGui on OpenGL");
                    return;
                }
                g_backend = GL;
                g_inited = true;
                self::set_graphics("opengl", true);
                log::info("Overlay", "Drawing on OpenGL");
            }
            if (!anything_to_draw()) return;
            if (stale_fonts()) ImGui_ImplOpenGL3_DestroyFontsTexture();
            ImGui_ImplOpenGL3_NewFrame();
            begin_frame();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    });
    if (!g.ok) crashed(g);
    return o_swap(dc);
}

// ---- Vulkan ------------------------------------------------------------------------

#include "vulkan.hpp"

// ---- Finding the functions to hook ------------------------------------------------------
// Each graphics API is found through a throwaway device on a hidden window. The game's
// own objects use the same code, so hooking these addresses catches the game's calls.

struct ProbeWindow
{
    HWND w = nullptr;
    WNDCLASSEXW wc{ sizeof(WNDCLASSEXW) };
    ProbeWindow()
    {
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"SeerOverlayProbe";
        RegisterClassExW(&wc);
        w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    }
    ~ProbeWindow()
    {
        if (w) DestroyWindow(w);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
    }
};

// Last resort, for a swap chain the game made before Seer was watching: a throwaway
// DX11 swap chain. Making a device while the game draws can stall some drivers, so this
// only runs when no swap chain has been seen for a while.
void probe_dxgi()
{
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    if (!d3d11) d3d11 = LoadLibraryW(L"d3d11.dll");
    if (!d3d11) return;
    auto create = reinterpret_cast<decltype(&D3D11CreateDeviceAndSwapChain)>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!create) return;
    ProbeWindow pw;
    if (!pw.w) return;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = pw.w;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = E_FAIL;
    for (auto type : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP }) {
        hr = create(nullptr, type, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) break;
    }
    if (SUCCEEDED(hr) && sc) adopt(sc);  // the factory hook may have adopted it already
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
}

// DXGI's swap chain makers, from a factory alone (no device, so nothing to wait on).
bool find_factory(void** make, void** make_hwnd, void** make_comp)
{
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (!dxgi) return false;
    using FactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto factory_fn = reinterpret_cast<FactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    IDXGIFactory2* f = nullptr;
    if (!factory_fn || FAILED(factory_fn(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f))) || !f) return false;
    void** vt = *reinterpret_cast<void***>(f);
    *make = vt[10];       // CreateSwapChain
    *make_hwnd = vt[15];  // CreateSwapChainForHwnd
    *make_comp = vt[24];  // CreateSwapChainForComposition
    f->Release();
    return true;
}

bool find_d3d9(void** end_scene_fn, void** reset_fn)
{
    HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
    if (!d3d9) return false;
    using CreateFn = IDirect3D9*(WINAPI*)(UINT);
    auto create = reinterpret_cast<CreateFn>(GetProcAddress(d3d9, "Direct3DCreate9"));
    if (!create) return false;
    IDirect3D9* d3d = create(D3D_SDK_VERSION);
    if (!d3d) return false;
    ProbeWindow pw;
    bool ok = false;
    if (pw.w) {
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_UNKNOWN;
        pp.hDeviceWindow = pw.w;
        IDirect3DDevice9* dev = nullptr;
        for (auto type : { D3DDEVTYPE_NULLREF, D3DDEVTYPE_HAL }) {
            if (SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, type, pw.w, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp, &dev)) && dev)
                break;
            dev = nullptr;
        }
        if (dev) {
            void** vt = *reinterpret_cast<void***>(dev);
            *reset_fn = vt[16];
            *end_scene_fn = vt[42];
            ok = true;
            dev->Release();
        }
    }
    d3d->Release();
    return ok;
}

// Hooks each graphics API once its DLL is loaded. Called again every few seconds by
// the menu, so a game that starts DirectX late still gets the overlay.
ULONGLONG g_early_at = 0;
bool g_probed = false;
bool g_vk_probed = false;

struct Installed
{
    bool factory = false, dx9 = false, gl = false, vulkan = false;
    bool any() const { return factory || g_fns.present || dx9 || gl || vulkan; }
} g_installed;

// Hooks are made first and turned on together at the end of install(): a live Present
// hook sets up ImGui on the game's thread, and that can wait on a probe device being made.
std::vector<const char*> g_pending;

template <class Fn> bool hook_one(const char* name, void* target, Fn detour, Fn* orig)
{
    if (!target || !hooks::create(name, reinterpret_cast<uintptr_t>(target), detour, orig)) return false;
    g_pending.push_back(name);
    return true;
}

template <int N> bool hook_vulkan(const VkAddresses& a)
{
    using H = VkHooks<N>;
    if (!hook_now(kVkNames[N][3], a.create, &H::create, &H::o_create) || !hook_now(kVkNames[N][4], a.destroy, &H::destroy, &H::o_destroy)
        || !hook_now(kVkNames[N][5], a.device, &H::device, &H::o_device) || !hook_now(kVkNames[N][0], a.present, &H::present, &H::o_present))
        return false;
    hook_now(kVkNames[N][1], a.acquire, &H::acquire, &H::o_acquire);
    hook_now(kVkNames[N][2], a.acquire2, &H::acquire2, &H::o_acquire2);
    return true;
}

// Hooks one driver's functions, unless they are already.
void vk_adopt(const VkAddresses& a)
{
    std::lock_guard lock(g_install_mutex);
    static std::vector<void*> done;
    if (!a.present || done.size() >= std::size(kVkNames) || std::find(done.begin(), done.end(), a.present) != done.end()) return;
    bool ok = done.empty() ? hook_vulkan<0>(a) : done.size() == 1 ? hook_vulkan<1>(a) : hook_vulkan<2>(a);
    done.push_back(a.present);
    if (ok) g_installed.vulkan = true;
}

// Before the game makes its Vulkan device, when Seer is in time.
bool g_vk_watching = false;
void vk_watch()
{
    std::lock_guard lock(g_install_mutex);
    if (g_vk_watching || !vk_load()) return;
    g_vk_made = GetTickCount64();
    g_vk_watching = hook_now("overlay.vkinstance", reinterpret_cast<void*>(vk.CreateInstance), &vk_make_instance, &o_vk_instance)
        && hook_now("overlay.vkmake", reinterpret_cast<void*>(vk.CreateDevice), &vk_make, &o_vk_make);
}

bool install(std::string* why)
{
    std::unique_lock lock(g_install_mutex);
    bool before = g_installed.any();
    auto& I = g_installed;
    // Swap chains are normally caught as DXGI makes them (see early()). The probe is for
    // a game that made its swap chain before Seer was watching.
    if (!g_fns.present && (GetModuleHandleW(L"d3d11.dll") || GetModuleHandleW(L"d3d12.dll")) && GetTickCount64() - g_early_at > 8000 && !g_probed) {
        g_probed = true;
        // Device creation can reenter adopt() via the DXGI factory callback.
        lock.unlock();
        probe_dxgi();
        lock.lock();
        if (!g_fns.present) {
            log::warn("Overlay", "No DirectX frame callback found after probing.");
            if (why) *why = "could not find the DirectX present call";
        }
    }
    if (!I.factory && GetModuleHandleW(L"dxgi.dll")) {
        void *mk = nullptr, *mkh = nullptr, *mkc = nullptr;
        if (find_factory(&mk, &mkh, &mkc) && hook_one("overlay.makeswapchain", mk, &make_sc, &o_make_sc)) {
            I.factory = true;
            hook_one("overlay.makeswapchain2", mkh, &make_sc_hwnd, &o_make_sc_hwnd);
            hook_one("overlay.makeswapchain3", mkc, &make_sc_comp, &o_make_sc_comp);
        }
    }
    if (!I.dx9 && GetModuleHandleW(L"d3d9.dll")) {
        void *es = nullptr, *rs = nullptr;
        if (find_d3d9(&es, &rs) && hook_one("overlay.endscene", es, &end_scene, &o_end_scene) && hook_one("overlay.reset9", rs, &reset9, &o_reset9))
            I.dx9 = true;
    }
    if (!I.gl)
        if (HMODULE gl = GetModuleHandleW(L"opengl32.dll"))
            if (auto f = GetProcAddress(gl, "wglSwapBuffers"); f && hook_one("overlay.swapbuffers", reinterpret_cast<void*>(f), &swap_buffers, &o_swap))
                I.gl = true;
    if (g_backend == NONE && !g_vk_probed && !I.vulkan && GetModuleHandleW(L"vulkan-1.dll") && self::graphics() == "vulkan") {
        lock.unlock();
        vk_watch();
        // Seer came too late to see the game make its device. Wait until the game is done with that.
        if (std::lock_guard making(g_vk_making); !g_installed.vulkan && GetTickCount64() - g_vk_made > 1500) {
            g_vk_probed = t_vk_probe = true;
            std::vector<VkAddresses> at;
            auto g = guarded([&] { at = vk_probe(); });
            if (!g.ok) log::warn("Overlay", "The Vulkan driver or one of its overlays crashed ({}) while Seer looked at it", exception_name(g.code));
            t_vk_probe = false;
            for (auto& a : at) vk_adopt(a);
            if (!g_installed.vulkan) g_vk_failed = true;
        }
        lock.lock();
    }
    // The game shows frames but never made a new swap chain, so the overlay can not draw.
    if (!g_vk_failed && g_vk_asked && GetTickCount64() - g_vk_asked > 10000) {
        g_vk_failed = true;
        log::info("Overlay", "This game keeps the Vulkan swap chain it made before Seer was ready, so the menu uses a desktop window instead");
    }
    for (const char* n : g_pending) hooks::enable(n);
    g_pending.clear();
    if (!I.any()) {
        if (why && why->empty()) *why = "waiting for the game to start DirectX 9, 11, 12, Vulkan or OpenGL";
        return false;
    }
    if (!before) log::info("Overlay", "Overlay hooks are in, it shows up on the next frame");
    return true;
}

// Runs once at start up, before the game makes its swap chain. A factory has no device,
// so making one cannot wait on the game's rendering.
void early()
{
    // The game loads Vulkan a moment before it makes its device.
    std::thread([] {
        for (int i = 0; i < 6000 && !g_vk_watching && !GetModuleHandleW(L"vulkan-1.dll"); i++) Sleep(5);
        vk_watch();
    }).detach();
    std::lock_guard lock(g_install_mutex);
    g_early_at = GetTickCount64();
    if (g_installed.factory) return;
    // Only when the game has DXGI already. Loading it from this thread can deadlock on the
    // loader lock while the game loads its own DLLs (seen under Wine and Proton). install()
    // hooks it later when the game loads it, and the probe covers a swap chain made before that.
    if (!GetModuleHandleW(L"dxgi.dll")) return;
    void *mk = nullptr, *mkh = nullptr, *mkc = nullptr;
    if (find_factory(&mk, &mkh, &mkc) && hook_now("overlay.makeswapchain", mk, &make_sc, &o_make_sc)) {
        g_installed.factory = true;
        hook_now("overlay.makeswapchain2", mkh, &make_sc_hwnd, &o_make_sc_hwnd);
        hook_now("overlay.makeswapchain3", mkc, &make_sc_comp, &o_make_sc_comp);
    }
}

void uninstall()
{
    cursor::hold(false);
    g_watch_queues = false;
    for (const char* n : cursor::kHooks) hooks::enable(n, false);
    for (const char* n : { "overlay.makeswapchain3", "overlay.execute" }) hooks::enable(n, false);
    for (const char* n : { "overlay.present", "overlay.present1", "overlay.resize", "overlay.resize1", "overlay.present_b", "overlay.present1_b",
                           "overlay.resize_b", "overlay.resize1_b", "overlay.makeswapchain", "overlay.makeswapchain2", "overlay.endscene",
                           "overlay.reset9", "overlay.swapbuffers" })
        hooks::enable(n, false);
    if (g_installed.vulkan)
        for (auto& set : kVkNames)
            for (const char* n : set) hooks::enable(n, false);
    if (g_vk_watching)
        for (const char* n : { "overlay.vkinstance", "overlay.vkmake" }) hooks::enable(n, false);
    Sleep(100);  // let a frame that is already inside a hook finish
    if (g_hwnd && g_wndproc) SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_wndproc));
}

const char* active_api()
{
    int b = g_backend;
    return b == DX11 ? "DirectX 11" : b == GL ? "OpenGL" : b == DX9 ? "DirectX 9" : b == DX12 ? "DirectX 12" : b == VULKAN ? "Vulkan" : "";
}

self::OverlayState state(std::string* why)
{
    using enum self::OverlayState;
    auto say = [&](const char* text) {
        if (why) *why = text;
        return failed;
    };
    if (g_broken) return say("ImGui failed in the game, see seer.log");
    int b = g_backend;
    if (g_vk_failed && (b == VULKAN || (b == NONE && self::graphics() == "vulkan"))) return say("Seer cannot draw in this Vulkan game");
    if (g_frames) return drawing;
    // The 15 seconds count only while the game window is showing.
    static std::mutex mutex;
    static ULONGLONG last = 0, waited = 0;
    std::lock_guard lock(mutex);
    ULONGLONG now = GetTickCount64();
    HWND game = game_window();
    if (game && !IsIconic(game)) {
        if (last) waited += std::min<ULONGLONG>(now - last, 3000);
        last = now;
    } else {
        last = 0;
    }
    return waited >= 15000 ? say("the game has not drawn a frame Seer can use") : waiting;
}

const self::OverlayApi kApi{ install, uninstall, active_api, early, state, window, window_blocked, cursor::hold };

struct Register
{
    Register() { self::register_overlay(&kApi); }
} g_register;
}

}
