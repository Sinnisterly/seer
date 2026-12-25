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
#include "core/unity_close.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/guard.hpp"
#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"
#include "tab_label.hpp"

#include <windows.h>
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include <d3d11.h>
#include <d3d12.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cmath>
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
EndSceneFn o_end_scene = nullptr;
Reset9Fn o_reset9 = nullptr;
SwapFn o_swap = nullptr;

enum Backend { NONE = 0, DX11 = 1, GL = 2, DX9 = 3, DX12 = 4, VULKAN = 5 };
std::atomic<int> g_backend{ NONE };
std::atomic<bool> g_broken{ false };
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

// What to draw, refreshed from the menu module a few times a second (not every frame).
struct Frame
{
    uint64_t rev = ~0ull;
    ULONGLONG hint_at = 0;
    json menu;
    json hint;
    bool visible = false;
    bool mine = false;  // this overlay is the active renderer
    std::string accent;
};
Frame g_frame;
// Slider values being dragged, or let go and not yet in the copy (sent is when).
struct Held { std::string id; float v; ULONGLONG sent; };
std::vector<Held> g_held;

ImVec4 hex(const std::string& s, float a = 1.f)
{
    if (s.size() != 7 || s[0] != '#') return ImVec4(0.996f, 0.059f, 0.141f, a);
    unsigned v = strtoul(s.c_str() + 1, nullptr, 16);
    return ImVec4(((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, a);
}

void style(const std::string& accent)
{
    // The menu can load before the first frame sets ImGui up. init_common applies it then.
    if (!ImGui::GetCurrentContext()) return;
    ImGui::StyleColorsDark();
    auto& s = ImGui::GetStyle();
    s.WindowRounding = 8;
    s.FrameRounding = 5;
    s.GrabRounding = 5;
    s.TabRounding = 5;
    s.WindowPadding = ImVec2(12, 12);
    s.ItemSpacing = ImVec2(8, 7);
    s.WindowBorderSize = 1;
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.067f, 0.078f, 0.094f, 0.96f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.08f);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 0.05f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(1, 1, 1, 0.09f);
    c[ImGuiCol_FrameBgActive] = ImVec4(1, 1, 1, 0.12f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.09f, 0.1f, 0.12f, 1);
    ImVec4 a = hex(accent);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = a;
    c[ImGuiCol_Button] = ImVec4(a.x, a.y, a.z, 0.25f);
    c[ImGuiCol_ButtonHovered] = ImVec4(a.x, a.y, a.z, 0.45f);
    c[ImGuiCol_ButtonActive] = ImVec4(a.x, a.y, a.z, 0.65f);
    c[ImGuiCol_Header] = c[ImGuiCol_Tab] = ImVec4(a.x, a.y, a.z, 0.2f);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = ImVec4(a.x, a.y, a.z, 0.4f);
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_TabSelected] = ImVec4(a.x, a.y, a.z, 0.55f);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_ResizeGripHovered] = ImVec4(a.x, a.y, a.z, 0.5f);
}

void refresh()
{
    ULONGLONG now = GetTickCount64();
    uint64_t rev = menu::revision();
    if (rev != g_frame.rev) {
        g_frame.rev = rev;
        g_frame.mine = menu::renderer() == "imgui";  // Unity or the mod's own menu may have taken over
        g_frame.menu = g_frame.mine && menu::layout().value("enabled", false) ? menu::resolved() : json();
        g_frame.visible = g_frame.mine && menu::visible();
        std::string accent = g_frame.menu.is_object() ? g_frame.menu.value("accent", "") : "";
        if (accent != g_frame.accent) {
            g_frame.accent = accent;
            style(accent);
        }
        g_frame.hint_at = 0;
    }
    if (now - g_frame.hint_at > 500) {
        g_frame.hint = g_frame.mine ? menu::hint() : json();
        g_frame.hint_at = now;
    }
}

bool anything_to_draw()
{
    return (g_frame.hint.is_object() && g_frame.hint.value("visible", false)) || (g_frame.visible && g_frame.menu.is_object());
}

void draw_hint()
{
    const json& h = g_frame.hint;
    if (!h.is_object() || !h.value("visible", false)) return;
    std::string text = h.value("text", "");
    std::string tip = "  (" + h.value("tip", "") + ")";
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* f = ImGui::GetFont();
    float size = ImGui::GetFontSize() * 0.9f;
    ImVec2 t1 = f->CalcTextSizeA(size, FLT_MAX, 0, text.c_str());
    ImVec2 t2 = f->CalcTextSizeA(size, FLT_MAX, 0, tip.c_str());
    ImVec2 p(10, 10);
    float dot = 8;
    dl->AddRectFilled(p, ImVec2(p.x + dot + 18 + t1.x + t2.x + 10, p.y + t1.y + 10), IM_COL32(10, 12, 15, 170), 6);
    ImVec4 c = hex(h.value("color", "#3FB950"));
    dl->AddCircleFilled(ImVec2(p.x + 10, p.y + 5 + t1.y / 2), dot / 2, ImGui::ColorConvertFloat4ToU32(c));
    dl->AddText(f, size, ImVec2(p.x + 20, p.y + 5), IM_COL32(235, 238, 242, 255), text.c_str());
    dl->AddText(f, size, ImVec2(p.x + 20 + t1.x, p.y + 5), IM_COL32(150, 156, 164, 255), tip.c_str());
}

void act(json a)
{
    try {
        menu::act(a);
    } catch (...) {
    }
}

void draw_item(const json& it)
{
    std::string type = it.value("type", ""), text = it.value("text", ""), id = it.value("id", "");
    if (type == "header") {
        // Accent text over a full-width line. ImGui's SeparatorText puts a short bar on the left
        // that reads like a switch next to the checkboxes.
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
        ImGui::Separator();
        return;
    }
    if (type == "text") { ImGui::TextWrapped("%s", text.c_str()); return; }
    if (type == "separator") { ImGui::Separator(); return; }
    ImGui::PushID(id.c_str());
    std::string label = text;
    std::string key = it.value("hotkey", "");
    if (!it.value("available", true)) {
        ImGui::BeginDisabled();
        bool off = false;
        ImGui::Checkbox(label.c_str(), &off);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Unavailable: %s", it.value("reason", "unknown").c_str());
    } else if (it.value("isAction", false) || it.value("style", "") == "button") {
        if (ImGui::Button(label.c_str())) act({ { "op", "trigger" }, { "id", id } });
    } else {
        bool on = it.value("enabled", false);
        if (ImGui::Checkbox(label.c_str(), &on)) act({ { "op", "enabled" }, { "id", id }, { "on", on } });
    }
    std::string tip = it.value("tip", "");
    if (!tip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip.c_str());
    if (!key.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("[%s]", key.c_str());
    }
    if (it.value("available", true) && it.value("hasValue", false) && it.value("style", "") != "toggle-only") {
        float v = (float)it.value("value", 0.0);
        auto find = [&] { return std::find_if(g_held.begin(), g_held.end(), [&](auto& h) { return h.id == id; }); };
        auto held = find();
        // The copy is a moment old: keep what was let go until it shows up there.
        if (held != g_held.end() && held->sent && (held->v == v || GetTickCount64() - held->sent > 5000)) {
            g_held.erase(held);
            held = g_held.end();
        }
        if (held != g_held.end()) v = held->v;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##v", &v, (float)it.value("min", 0.0), (float)it.value("max", 100.0), "%.2f")) {
            if (held == g_held.end()) g_held.push_back({ id, v, 0 });
            else *held = { id, v, 0 };
        }
        // Send once the user lets go, so a drag does not write the file every frame.
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            act({ { "op", "value" }, { "id", id }, { "value", v } });
            if (auto h = find(); h != g_held.end()) h->sent = GetTickCount64();
        }
    }
    ImGui::PopID();
}

void draw_menu()
{
    if (!g_frame.visible || !g_frame.menu.is_object()) return;
    const json& m = g_frame.menu;
    ImGui::SetNextWindowPos(ImVec2(40, 60), ImGuiCond_FirstUseEver);
    // Width is the one set in the Menu Builder. Height follows the content.
    float width = (float)std::clamp(m.value("width", 380), 260, 640);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, FLT_MAX));
    bool open = true;
    std::string title = m.value("title", "Mod menu") + "###loathe_menu";
    if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        const json& tabs = m["tabs"];
        if (tabs.size() > 1 && ImGui::BeginTabBar("tabs")) {
            for (size_t i = 0; i < tabs.size(); i++) {
                const json& t = tabs[i];
                if (ImGui::BeginTabItem(overlay::tab_label(t.value("name", "Tab"), i).c_str())) {
                    for (auto& it : t["items"]) draw_item(it);
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        } else if (tabs.size() == 1) {
            for (auto& it : tabs[0]["items"]) draw_item(it);
        } else {
            ImGui::TextUnformatted("Nothing here yet. Build the menu in the dashboard.");
        }
        ImGui::Spacing();
        ImGui::TextDisabled("%s hides this menu", m.value("hotkey", "Insert").c_str());
        if (m.contains("credit") && m["credit"].is_string()) ImGui::TextDisabled("%s", m["credit"].get<std::string>().c_str());
    }
    ImGui::End();
    if (!open) act({ { "op", "close" } });
}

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
    g_hwnd = hwnd;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // the window position is not worth a file in the game folder
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    // A clean system font when there is one. ImGui's built-in pixel font is the fallback.
    wchar_t win[MAX_PATH];
    UINT n = GetWindowsDirectoryW(win, MAX_PATH);
    for (const wchar_t* name : { L"segoeui.ttf", L"tahoma.ttf", L"arial.ttf" }) {
        std::wstring font = std::wstring(win, n) + L"\\Fonts\\" + name;
        if (!n || GetFileAttributesW(font.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        int len = WideCharToMultiByte(CP_UTF8, 0, font.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string u(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, font.c_str(), -1, u.data(), len, nullptr, nullptr);
        if (io.Fonts->AddFontFromFileTTF(u.c_str(), 17.f)) break;
    }
    style(g_frame.accent);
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

HWND window_of(IDXGISwapChain* sc)
{
    DXGI_SWAP_CHAIN_DESC d{};
    return SUCCEEDED(sc->GetDesc(&d)) ? d.OutputWindow : nullptr;
}

void begin_frame()
{
    auto& io = ImGui::GetIO();
    if (g_frame.visible) ClipCursor(nullptr);
    {
        std::lock_guard input(g_input_mutex);
        ImGui_ImplWin32_NewFrame();
        io.MouseDrawCursor = g_frame.visible;
        ImGui::NewFrame();
    }
    draw_hint();
    draw_menu();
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
    DXGI_SWAP_CHAIN_DESC d{};
    sc->GetDesc(&d);
    if (!g12.event || !attach_window(d.OutputWindow)) return false;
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

ID3D12CommandQueue* queue_for(IDXGISwapChain* sc);
void release_renderer();

void init_dxgi(IDXGISwapChain* sc)
{
    if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) && g_dev) {
        g_dev->GetImmediateContext(&g_ctx);
        DXGI_SWAP_CHAIN_DESC d{};
        sc->GetDesc(&d);
        if (!attach_window(d.OutputWindow) || !ImGui_ImplDX11_Init(g_dev, g_ctx)) {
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
    ID3D12CommandQueue* q = nullptr;
    ID3D12Device* d12 = nullptr;
    q = queue_for(sc);
    if (!q || FAILED(q->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&d12))) || !d12) {
        g_broken = true;
        log::warn("Overlay", "Could not obtain a DirectX 11 device or DirectX 12 command queue for this swap chain");
        return;
    }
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
    std::lock_guard lock(g_draw_mutex);
    int b = g_backend;
    if (g_broken || t_in_present || (b != NONE && b != DX11 && b != DX12)) return;
    t_in_present = true;
    auto g = guarded([&] {
        refresh();
        if (!g_inited) {
            if (!anything_to_draw() || taken(window_of(sc))) return;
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

void remember_queue(IUnknown* sc, IUnknown* dev)
{
    ID3D12CommandQueue* q = nullptr;
    if (!sc || !dev || FAILED(dev->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q))) || !q) return;
    std::lock_guard lock(g_queue_mutex);
    if (g_sc_queues.size() >= 16) {
        g_sc_queues.front().second->Release();
        g_sc_queues.erase(g_sc_queues.begin());
    }
    g_sc_queues.emplace_back(sc, q);  // keeps the AddRef from QueryInterface
}

ID3D12CommandQueue* queue_for(IDXGISwapChain* sc)
{
    ID3D12CommandQueue* q = nullptr;
    // Windows returns the queue from GetDevice. Wine does not, so the one seen at creation is used.
    if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&q))) && q) return q;
    std::lock_guard lock(g_queue_mutex);
    for (auto it = g_sc_queues.rbegin(); it != g_sc_queues.rend(); ++it)
        if (it->first == sc) {
            it->second->AddRef();
            return it->second;
        }
    return nullptr;
}

HRESULT STDMETHODCALLTYPE make_sc(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out)
{
    if (d) before_swap_chain(d->OutputWindow);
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
bool find_factory(void** make, void** make_hwnd)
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
        void *mk = nullptr, *mkh = nullptr;
        if (find_factory(&mk, &mkh) && hook_one("overlay.makeswapchain", mk, &make_sc, &o_make_sc)) {
            I.factory = true;
            hook_one("overlay.makeswapchain2", mkh, &make_sc_hwnd, &o_make_sc_hwnd);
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
    void *mk = nullptr, *mkh = nullptr;
    if (find_factory(&mk, &mkh) && hook_now("overlay.makeswapchain", mk, &make_sc, &o_make_sc)) {
        g_installed.factory = true;
        hook_now("overlay.makeswapchain2", mkh, &make_sc_hwnd, &o_make_sc_hwnd);
    }
}

void uninstall()
{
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

bool vulkan_failed() { return g_vk_failed; }

const self::OverlayApi kApi{ install, uninstall, active_api, early, vulkan_failed };

struct Register
{
    Register() { self::register_overlay(&kApi); }
} g_register;
}

}
