// The menu in a window of its own that floats over the game, drawn with Seer's own Direct3D 11
// device. It is a layered window filled from an off screen texture, so it never makes a swap
// chain: nothing here can be hooked, and clicks pass through every pixel the menu leaves clear.
#include "window.hpp"
#include "rows.hpp"
#include "self/self.hpp"
#include "core/internal.hpp"
#include "loathe/log.hpp"

#include <d3d11.h>
#include <shellapi.h>

#include <atomic>
#include <thread>

#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_internal.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace loathe::overlay {
namespace {
std::atomic<bool> g_run{ false };
std::atomic<bool> g_failed{ false };  // no Direct3D device at all, not even WARP
std::thread* g_thread = nullptr;  // never destroyed, see features.cpp

template <class T> void release(T*& p)
{
    if (p) p->Release();
    p = nullptr;
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    // Alt+F4 while typing hides the menu, like the close button.
    if (msg == WM_CLOSE) {
        try {
            menu::act({ { "op", "close" } });
        } catch (...) {
        }
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (ImGui::GetCurrentContext()) {
        // The player went back to the game: the text box lets go of the keyboard.
        if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) ImGui::ClearActiveID();
        ImGui_ImplWin32_WndProcHandler(w, msg, wp, lp);
        // ImGui draws the cursor over the menu, since many games hide the Windows one.
        if (msg == WM_SETCURSOR && ImGui::GetIO().MouseDrawCursor) {
            SetCursor(nullptr);
            return TRUE;
        }
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(w, msg, wp, lp);
}

struct Window
{
    HWND wnd = nullptr, game = nullptr;
    HINSTANCE module = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Texture2D *target = nullptr, *staging = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr, previous = nullptr;
    uint32_t* pixels = nullptr;
    int width = 0, height = 0;
    RECT drawn{};  // what the last frame left on the bitmap
    bool shown = false, typing = false, resized = true;
    Frame frame;
    Rows rows;

    bool create_device()
    {
        // The DLL never imports d3d11. The note keeps our own load from naming the game's graphics.
        if (!GetModuleHandleW(L"d3d11.dll")) self::own_d3d11();
        HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
        auto create = d3d11 ? reinterpret_cast<decltype(&D3D11CreateDevice)>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
        if (!create) return false;
        for (auto type : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP })
            if (SUCCEEDED(create(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return true;
        return false;
    }

    void free_surface()
    {
        release(rtv);
        release(target);
        release(staging);
        if (previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        previous = bitmap = nullptr;
        pixels = nullptr;
        width = height = 0;
    }

    bool resize(int w, int h)
    {
        free_surface();
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w;
        d.Height = h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &target)) || FAILED(dev->CreateRenderTargetView(target, nullptr, &rtv))) return false;
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &staging))) return false;
        BITMAPINFO info{};
        info.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
        if (!dc) dc = CreateCompatibleDC(nullptr);
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
        if (!bitmap) return false;
        previous = static_cast<HBITMAP>(SelectObject(dc, bitmap));
        width = w;
        height = h;
        drawn = {};
        resized = true;
        return true;
    }

    bool start()
    {
        if (!create_device()) return false;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&proc), &module);
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = module;
        wc.lpszClassName = L"SeerMenuWindow";
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        rows.act = [](json a) {
            try {
                menu::act(a);
            } catch (...) {
            }
        };
        return ImGui_ImplDX11_Init(dev, ctx);
    }

    void close_window()
    {
        if (!wnd) return;
        ImGui_ImplWin32_Shutdown();
        if (IsWindow(wnd)) DestroyWindow(wnd);  // the game's window takes owned windows with it
        wnd = game = nullptr;
        shown = typing = false;
    }

    // Takes the DPI awareness of the game's window, so both use the same coordinates on every monitor.
    bool open(HWND owner)
    {
        if (wnd && owner == game && IsWindow(wnd)) return true;
        close_window();
        HMODULE user = GetModuleHandleW(L"user32.dll");
        auto of = reinterpret_cast<HANDLE(WINAPI*)(HWND)>(GetProcAddress(user, "GetWindowDpiAwarenessContext"));
        auto set = reinterpret_cast<HANDLE(WINAPI*)(HANDLE)>(GetProcAddress(user, "SetThreadDpiAwarenessContext"));
        if (of && set) set(of(owner));
        wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"SeerMenuWindow", L"Seer menu", WS_POPUP,
            0, 0, 1, 1, owner, nullptr, module, nullptr);
        if (!wnd) return false;
        game = owner;
        resized = true;
        return ImGui_ImplWin32_Init(wnd);
    }

    void hide()
    {
        if (!shown) return;
        if (typing && GetForegroundWindow() == wnd) SetForegroundWindow(game);
        ShowWindow(wnd, SW_HIDE);
        typing = shown = false;
        ImGui::ClearActiveID();
    }

    // One frame. False when there is nothing to show.
    bool tick()
    {
        HWND g = game_window();
        frame.refresh("desktop");
        HWND front = GetForegroundWindow();
        // Made as soon as there is something to show, and on screen while the game is in front.
        if (!g || !(frame.hint_shown() || frame.menu_shown() || frame.hud_shown()) || !open(g) || IsIconic(g) || (front != g && front != wnd)) {
            hide();
            return false;
        }
        POINT origin{};
        RECT client{};
        if (!GetClientRect(game, &client) || !ClientToScreen(game, &origin) || client.right < 1 || client.bottom < 1) return false;
        if ((client.right != width || client.bottom != height) && !resize(client.right, client.bottom)) {
            free_surface();
            return false;
        }
        // Without the menu, not even the status text takes a click.
        LONG_PTR ex = GetWindowLongPtrW(wnd, GWL_EXSTYLE);
        LONG_PTR next = frame.menu_shown() ? ex & ~WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT;
        if (ex != next) SetWindowLongPtrW(wnd, GWL_EXSTYLE, next);

        auto& io = ImGui::GetIO();
        if (rows.prepare(frame.menu, (float)height)) ImGui_ImplDX11_InvalidateDeviceObjects();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        // The window only has the keyboard while a box is typed in, so the menu's keys are read here.
        if (!typing) {
            static const std::pair<ImGuiKey, int> kKeys[] = { { ImGuiKey_UpArrow, VK_UP }, { ImGuiKey_DownArrow, VK_DOWN }, { ImGuiKey_LeftArrow, VK_LEFT },
                { ImGuiKey_RightArrow, VK_RIGHT }, { ImGuiKey_Enter, VK_RETURN }, { ImGuiKey_Space, VK_SPACE }, { ImGuiKey_Escape, VK_ESCAPE } };
            for (auto& [key, vk] : kKeys) io.AddKeyEvent(key, frame.menu_shown() && front == game && (GetAsyncKeyState(vk) & 0x8000));
        }
        io.MouseDrawCursor = frame.menu_shown() && io.WantCaptureMouse;
        ImGui::NewFrame();
        draw_hint(frame.hint);
        try {
            rows.hud(frame.menu, frame.menu_shown(), GetTickCount64());
        } catch (const std::exception& e) {
            log::debug("Menu", "{}", e.what());
        }
        if (frame.menu_shown()) {
            try {
                rows.window(frame.menu, GetTickCount64());
            } catch (const std::exception& e) {
                log::debug("Menu", "{}", e.what());
            }
        }
        ImGui::Render();
        present(origin);
        if (!shown) {
            ShowWindow(wnd, SW_SHOWNA);
            shown = true;
        }
        // The keyboard is ours only while a text or number box has it.
        if (io.WantTextInput != typing) {
            typing = io.WantTextInput;
            if (typing) {
                SetForegroundWindow(wnd);
                SetFocus(wnd);
            } else if (GetForegroundWindow() == wnd) {
                SetForegroundWindow(game);
            }
        }
        return true;
    }

    // Copies the part of the frame that has or had something on it to the window.
    void present(POINT origin)
    {
        const float clear[4]{};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, clear);
        ImDrawData* data = ImGui::GetDrawData();
        ImGui_ImplDX11_RenderDrawData(data);

        ImRect bounds(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (int i = 0; i < data->CmdListsCount; i++)
            for (const ImDrawVert& v : data->CmdLists[i]->VtxBuffer) bounds.Add(v.pos);
        RECT now{};
        if (bounds.Min.x <= bounds.Max.x) {
            RECT all{ 0, 0, width, height };
            RECT b{ (LONG)bounds.Min.x - 1, (LONG)bounds.Min.y - 1, (LONG)bounds.Max.x + 2, (LONG)bounds.Max.y + 2 };
            IntersectRect(&now, &b, &all);
        }
        RECT dirty{};
        UnionRect(&dirty, &now, &drawn);
        if (!IsRectEmpty(&dirty)) {
            D3D11_BOX box{ (UINT)dirty.left, (UINT)dirty.top, 0, (UINT)dirty.right, (UINT)dirty.bottom, 1 };
            ctx->CopySubresourceRegion(staging, 0, box.left, box.top, 0, target, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return;
            GdiFlush();
            for (LONG y = dirty.top; y < dirty.bottom; y++)
                memcpy(pixels + y * width + dirty.left, static_cast<const char*>(m.pData) + y * m.RowPitch + dirty.left * 4,
                       (dirty.right - dirty.left) * 4);
            ctx->Unmap(staging, 0);
        }
        drawn = now;

        SIZE size{ width, height };
        POINT zero{};
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UPDATELAYEREDWINDOWINFO info{ sizeof info };
        info.pptDst = &origin;
        info.psize = &size;
        info.hdcSrc = dc;
        info.pptSrc = &zero;
        info.pblend = &blend;
        info.dwFlags = ULW_ALPHA;
        info.prcDirty = resized ? nullptr : &dirty;
        if (UpdateLayeredWindowIndirect(wnd, &info)) resized = false;
    }

    void stop()
    {
        close_window();
        free_surface();
        if (dc) DeleteDC(dc);
        if (ImGui::GetCurrentContext()) {
            if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX11_Shutdown();
            ImGui::DestroyContext();
        }
        release(ctx);
        release(dev);
        if (module) UnregisterClassW(L"SeerMenuWindow", module);
    }
};

void run()
{
    ImGuiContext* context = nullptr;
    loathe_imgui_own = &context;
    Window w;
    if (!w.start()) {
        g_failed = true;
        log::warn("Menu", "Seer could not set up its menu window");
    } else
        while (g_run && !detail::shutting_down()) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (w.wnd && !IsWindow(w.wnd)) w.close_window();
            bool drew = w.tick();
            Sleep(drew && w.frame.menu_shown() ? 15 : 50);
        }
    // Ending with the process, the system takes the window and the device back by itself.
    if (!detail::shutting_down()) w.stop();
    loathe_imgui_own = nullptr;
}

BOOL CALLBACK find_game(HWND window, LPARAM data)
{
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    auto& candidate = *reinterpret_cast<HWND*>(data);
    RECT a{}, b{};
    GetClientRect(window, &a);
    if (candidate) GetClientRect(candidate, &b);
    // A minimized window has no client area, but is still the game's.
    if (IsIconic(window) && !candidate) candidate = window;
    if (a.right >= 200 && a.bottom >= 150 && (!candidate || IsIconic(candidate) || a.right * a.bottom > b.right * b.bottom)) candidate = window;
    return TRUE;
}
}

HWND game_window()
{
    HWND found = nullptr;
    EnumWindows(find_game, reinterpret_cast<LPARAM>(&found));
    return found;
}

void window(bool on)
{
    if (on == g_run) return;
    g_run = on;
    if (on) {
        g_thread = new std::thread(run);
    } else if (!detail::shutting_down()) {
        g_thread->join();
        delete g_thread;
        g_thread = nullptr;
    }
}

const char* window_blocked()
{
    if (g_failed) return "Seer could not draw its menu window.";
    // Exclusive fullscreen can only be seen while the game is in front, so the answer is
    // kept for when the player is looking at the dashboard instead.
    static std::atomic<bool> exclusive{ false };
    HWND game = game_window();
    if (game && GetForegroundWindow() == game) {
        QUERY_USER_NOTIFICATION_STATE state{};
        exclusive = SUCCEEDED(SHQueryUserNotificationState(&state)) && state == QUNS_RUNNING_D3D_FULL_SCREEN;
    }
    return exclusive ? "Switch the game to borderless or windowed to see the menu." : nullptr;
}
}
