// The runtime's own in-game overlay: the status text in the top left and the menu
// built in the dashboard. Draws with Dear ImGui over DirectX 11 or OpenGL.
//
// It hooks IDXGISwapChain::Present (found through a throwaway swap chain) and
// wglSwapBuffers. Whichever the game calls first wins. All graphics DLLs are loaded
// at runtime, so the proxy DLL never imports d3d11, dxgi, opengl32 or d3dcompiler.
//
// This file is its own object library. Mods that ship their own ImGui build with
// NO_OVERLAY and draw the menu themselves (see loathe/menu.hpp).
#include "self/self.hpp"
#include "loathe/guard.hpp"
#include "loathe/hook.hpp"
#include "loathe/log.hpp"
#include "loathe/menu.hpp"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_opengl3.h"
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
using ResizeFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using SwapFn = BOOL(WINAPI*)(HDC);

PresentFn o_present = nullptr;
ResizeFn o_resize = nullptr;
SwapFn o_swap = nullptr;

std::atomic<int> g_backend{ 0 };   // 0 none yet, 1 dx11, 2 opengl, -1 gave up
std::atomic<bool> g_broken{ false };
HWND g_hwnd = nullptr;
WNDPROC g_wndproc = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
bool g_inited = false;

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
std::vector<std::pair<std::string, double>> g_held;  // slider values being dragged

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
        auto held = std::find_if(g_held.begin(), g_held.end(), [&](auto& p) { return p.first == id; });
        if (held != g_held.end()) v = (float)held->second;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##v", &v, (float)it.value("min", 0.0), (float)it.value("max", 100.0), "%.2f")) {
            if (held == g_held.end()) g_held.push_back({ id, v });
            else held->second = v;
        }
        // Send once the user lets go, so a drag does not write the file every frame.
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            act({ { "op", "value" }, { "id", id }, { "value", v } });
            std::erase_if(g_held, [&](auto& p) { return p.first == id; });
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
            for (auto& t : tabs) {
                if (ImGui::BeginTabItem(t.value("name", "Tab").c_str())) {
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
    if (g_inited && g_frame.visible) {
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

void begin_frame()
{
    auto& io = ImGui::GetIO();
    io.MouseDrawCursor = g_frame.visible;
    if (g_frame.visible) ClipCursor(nullptr);
    ImGui::NewFrame();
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

HRESULT STDMETHODCALLTYPE present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    if (g_broken || g_backend == 2 || (flags & DXGI_PRESENT_TEST)) return o_present(sc, sync, flags);
    auto g = guarded([&] {
            refresh();
            if (!g_inited) {
                if (!anything_to_draw()) return;
                if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&g_dev))) || !g_dev) {
                    // A DirectX 12 game also presents through DXGI. Nothing this overlay can draw on.
                    g_broken = true;
                    log::warn("Overlay", "This game draws with DirectX 12, which the overlay does not support");
                    self::set_graphics("dx12", true);
                    return;
                }
                g_dev->GetImmediateContext(&g_ctx);
                DXGI_SWAP_CHAIN_DESC d{};
                sc->GetDesc(&d);
                if (!init_common(d.OutputWindow) || !ImGui_ImplWin32_Init(d.OutputWindow) || !ImGui_ImplDX11_Init(g_dev, g_ctx)) {
                    g_broken = true;
                    log::warn("Overlay", "Could not set up ImGui on DirectX 11");
                    return;
                }
                g_backend = 1;
                g_inited = true;
                self::set_graphics("dx11", true);
                log::info("Overlay", "Drawing on DirectX 11");
            }
            if (!anything_to_draw()) return;
            if (!g_rtv) make_rtv(sc);
            if (!g_rtv) return;
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            begin_frame();
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    });
    if (!g.ok) {
        g_broken = true;
        log::error("Overlay", "The overlay crashed ({}) and turned itself off. The game keeps running.", exception_name(g.code));
    }
    return o_present(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE resize(IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
{
    if (g_rtv) {
        g_rtv->Release();
        g_rtv = nullptr;
    }
    return o_resize(sc, count, w, h, fmt, flags);
}

BOOL WINAPI swap_buffers(HDC dc)
{
    if (g_broken || g_backend == 1) return o_swap(dc);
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
                g_backend = 2;
                g_inited = true;
                self::set_graphics("opengl", true);
                log::info("Overlay", "Drawing on OpenGL");
            }
            if (!anything_to_draw()) return;
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplWin32_NewFrame();
            begin_frame();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    });
    if (!g.ok) {
        g_broken = true;
        log::error("Overlay", "The overlay crashed ({}) and turned itself off. The game keeps running.", exception_name(g.code));
    }
    return o_swap(dc);
}

// Finds Present and ResizeBuffers through a throwaway device on a hidden window.
bool find_dxgi(void** present_fn, void** resize_fn, std::string* why)
{
    HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    if (!d3d11) return false;
    auto create = reinterpret_cast<decltype(&D3D11CreateDeviceAndSwapChain)>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!create) return false;
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"SeerOverlayProbe";
    RegisterClassExW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!w) return false;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = w;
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
    bool ok = SUCCEEDED(hr) && sc;
    if (ok) {
        void** vt = *reinterpret_cast<void***>(sc);
        *present_fn = vt[8];
        *resize_fn = vt[13];
    } else if (why) {
        *why = "could not make a test DirectX 11 device";
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(w);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

bool install(std::string* why)
{
    static std::mutex m;
    std::lock_guard lock(m);
    static bool done = false;
    if (done) return true;
    bool any = false;
    void *p = nullptr, *r = nullptr;
    if (find_dxgi(&p, &r, why)) {
        if (hooks::create("overlay.present", reinterpret_cast<uintptr_t>(p), &present, &o_present) &&
            hooks::create("overlay.resize", reinterpret_cast<uintptr_t>(r), &resize, &o_resize)) {
            hooks::enable("overlay.present");
            hooks::enable("overlay.resize");
            any = true;
        }
    }
    if (HMODULE gl = GetModuleHandleW(L"opengl32.dll")) {
        if (auto f = GetProcAddress(gl, "wglSwapBuffers"))
            if (hooks::create("overlay.swapbuffers", reinterpret_cast<uintptr_t>(f), &swap_buffers, &o_swap)) {
                hooks::enable("overlay.swapbuffers");
                any = true;
            }
    }
    if (!any) {
        if (why && why->empty()) *why = "waiting for the game to start DirectX 11 or OpenGL";
        return false;
    }
    done = true;
    log::info("Overlay", "Overlay hooks are in, it shows up on the next frame");
    return true;
}

void uninstall()
{
    hooks::enable("overlay.present", false);
    hooks::enable("overlay.resize", false);
    hooks::enable("overlay.swapbuffers", false);
    Sleep(100);  // let a frame that is already inside a hook finish
    if (g_hwnd && g_wndproc) SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_wndproc));
}

const char* active_api()
{
    int b = g_backend;
    return b == 1 ? "DirectX 11" : b == 2 ? "OpenGL" : "";
}

const self::OverlayApi kApi{ install, uninstall, active_api };

struct Register
{
    Register() { self::register_overlay(&kApi); }
} g_register;
}

}
