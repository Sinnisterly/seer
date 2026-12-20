#pragma once
#include "loathe/menu.hpp"
#include "loathe/util.hpp"
#include <windows.h>
#include <algorithm>
#include <format>
#include <vector>

namespace loathe::self {

// A compositor surface for windowed and borderless games. Owned by the menu
// thread. Owned popups follow the game in the desktop stacking order.
class DesktopMenu {
    struct Row {
        std::wstring text;
        json action;
        COLORREF color;
        bool operator==(const Row&) const = default;
    };
    HWND hint{}, panel{}, game{};
    HINSTANCE module{};
    ATOM atom{};
    std::wstring status;
    std::vector<Row> rows;
    int first{}, page{1};
    static constexpr int line = 26;
    static constexpr COLORREF accent = RGB(96, 222, 157), white = RGB(235, 240, 246);

    static LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) noexcept
    {
        auto* self = reinterpret_cast<DesktopMenu*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (!self) return DefWindowProcW(w, msg, wp, lp);
        try {
            switch (msg) {
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: self->paint(w); return 0;
            case WM_CLOSE: menu::act({{"op","close"}}); return 0;
            case WM_MOUSEWHEEL:
                self->scroll(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -3 : 3);
                return 0;
            case WM_LBUTTONUP: {
                int y = static_cast<short>(HIWORD(lp));
                if (w != self->panel || y < 0) return 0;
                int i = y / line;
                if (i == 0) menu::act({{"op","close"}});
                else if (i > self->page) self->scroll(LOWORD(lp) < self->width / 2 ? -self->page : self->page);
                else if (auto index = self->first + i; index < static_cast<int>(self->rows.size())) {
                    auto& a = self->rows[index].action;
                    if (a.is_object()) menu::act(a);
                }
                return 0;
            }
            }
        } catch (...) { return 0; }
        return DefWindowProcW(w, msg, wp, lp);
    }

    int width{};

    void scroll(int delta)
    {
        first = std::clamp(first + delta, 0, std::max(0, static_cast<int>(rows.size()) - page - 1));
        InvalidateRect(panel, nullptr, FALSE);
    }

    void paint(HWND w) noexcept
    {
        PAINTSTRUCT ps{};
        auto target = BeginPaint(w, &ps);
        RECT box{};
        GetClientRect(w, &box);
        auto dc = CreateCompatibleDC(target);
        auto buffer = CreateCompatibleBitmap(target, box.right, box.bottom);
        if (!dc || !buffer) {
            if (dc) DeleteDC(dc);
            if (buffer) DeleteObject(buffer);
            EndPaint(w, &ps);
            return;
        }
        auto previous = SelectObject(dc, buffer);
        auto old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetDCBrushColor(dc, RGB(18, 25, 34));
        FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        auto draw = [&](int i, const wchar_t* s, COLORREF color) {
            RECT r{9, i * line, box.right - 5, (i + 1) * line};
            SetTextColor(dc, color);
            DrawTextW(dc, s, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        };
        if (w == hint) draw(0, status.c_str(), accent);
        else if (!rows.empty()) {
            draw(0, rows.front().text.c_str(), accent);
            for (int i = 1; i <= page && first + i < static_cast<int>(rows.size()); ++i) {
                auto& row = rows[first + i];
                draw(i, row.text.c_str(), row.color);
            }
            if (static_cast<int>(rows.size()) > page + 1) {
                draw(page + 1, L"< Previous", accent);
                TextOutW(dc, width / 2, (page + 1) * line + 5, L"Next >", 6);
            }
        }
        SelectObject(dc, old);
        BitBlt(target, 0, 0, box.right, box.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, previous);
        DeleteObject(buffer);
        DeleteDC(dc);
        EndPaint(w, &ps);
    }

    void show(HWND& w, int x, int y, int cx, int cy, bool passive, bool dirty)
    {
        if (!atom) {
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&proc), &module);
            WNDCLASSW cls{};
            cls.hInstance = module;
            cls.lpfnWndProc = proc;
            cls.lpszClassName = L"SeerDesktopMenu";
            cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            atom = RegisterClassW(&cls);
            if (!atom) throw std::runtime_error("Cannot register desktop overlay");
        }
        if (!w) {
            DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | (passive ? WS_EX_TRANSPARENT : 0);
            w = CreateWindowExW(ex, MAKEINTATOM(atom), passive ? L"Seer status" : L"Seer menu",
                                WS_POPUP, x, y, cx, cy, game, nullptr, module, nullptr);
            if (!w) throw std::runtime_error("Cannot create desktop overlay");
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetLayeredWindowAttributes(w, 0, 239, LWA_ALPHA);
        }
        RECT old{};
        GetWindowRect(w, &old);
        bool hidden = !IsWindowVisible(w);
        bool resized = old.right - old.left != cx || old.bottom - old.top != cy;
        if (hidden || resized || old.left != x || old.top != y)
            SetWindowPos(w, nullptr, x, y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOZORDER | SWP_NOOWNERZORDER);
        if (!dirty && !hidden && !resized) return;
        InvalidateRect(w, nullptr, FALSE);
        UpdateWindow(w);
    }

    void build(const json& m)
    {
        rows.clear();
        auto add = [&](const std::string& text, json action = nullptr, COLORREF color = white) {
            rows.push_back({util::widen(text), std::move(action), color});
        };
        add("[Close]    " + m.value("title", "Seer"), nullptr, accent);
        for (auto& tab : m.at("tabs")) {
            add(tab.value("name", ""), nullptr, accent);
            for (auto& it : tab.at("items")) {
                auto text = it.value("text", ""), id = it.value("id", ""), type = it.value("type", "");
                if (type == "header" || type == "text" || type == "separator" || id.empty()) {
                    add(text, nullptr, type == "header" ? accent : white);
                    continue;
                }
                if (!it.value("available", true)) {
                    add(text + " (" + it.value("reason", "unavailable") + ")", nullptr, RGB(165,175,182));
                    continue;
                }
                auto style = it.value("style", "");
                bool on = it.value("enabled", false);
                if (it.value("isAction", false) || style == "button")
                    add("> " + text, {{"op","trigger"},{"id",id}});
                else add((on ? "[on] " : "[off] ") + text, {{"op","enabled"},{"id",id},{"on",!on}});
                if (it.value("hasValue", false) && style != "toggle-only") {
                    double v = it.value("value", 0.), step = it.value("step", 1.);
                    add(std::format("    [-] Decrease ({:.4g})", v), {{"op","value"},{"id",id},{"value",std::max(it.value("min",0.), v-step)}});
                    add("    [+] Increase", {{"op","value"},{"id",id},{"value",std::min(it.value("max",100.), v+step)}});
                }
            }
        }
        if (m.contains("credit")) add(m.value("credit", ""));
    }

public:
    ~DesktopMenu()
    {
        if (hint) DestroyWindow(hint);
        if (panel) DestroyWindow(panel);
        if (atom) UnregisterClassW(MAKEINTATOM(atom), module);
    }

    static BOOL CALLBACK find_game(HWND window, LPARAM data)
    {
        DWORD pid{};
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        auto& candidate = *reinterpret_cast<HWND*>(data);
        RECT a{}, b{};
        GetClientRect(window, &a);
        if (candidate) GetClientRect(candidate, &b);
        if (a.right >= 200 && a.bottom >= 150 && a.right * a.bottom > b.right * b.bottom) candidate = window;
        return TRUE;
    }

    void tick(bool enabled)
    {
        if (!enabled && !atom) return;
        if (enabled && (!game || !IsWindowVisible(game))) {
            HWND next{};
            EnumWindows(find_game, reinterpret_cast<LPARAM>(&next));
            if (next != game) {
                if (hint && IsWindow(hint)) DestroyWindow(hint);
                if (panel && IsWindow(panel)) DestroyWindow(panel);
                hint = panel = nullptr;
                game = next;
            }
        }
        DWORD pid{};
        GetWindowThreadProcessId(game, &pid);
        RECT r{};
        POINT p{};
        if (!enabled || pid != GetCurrentProcessId() || !IsWindowVisible(game) ||
            IsIconic(game) || !GetClientRect(game, &r) || r.right < 200 || r.bottom < 150 || !ClientToScreen(game, &p)) {
            if (hint && IsWindowVisible(hint)) ShowWindow(hint, SW_HIDE);
            if (panel && IsWindowVisible(panel)) ShowWindow(panel, SW_HIDE);
        } else {
            auto h = menu::hint();
            if (h.value("visible", false)) {
                auto before = status;
                status = util::widen(h.value("text", "") + "    " + h.value("tip", ""));
                HDC dc = GetDC(nullptr);
                auto old = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
                SIZE size{};
                GetTextExtentPoint32W(dc, status.c_str(), static_cast<int>(status.size()), &size);
                SelectObject(dc, old);
                ReleaseDC(nullptr, dc);
                show(hint, p.x + 8, p.y + 8, std::min(size.cx + 22, r.right - 16), line, true, status != before);
            } else if (hint && IsWindowVisible(hint)) ShowWindow(hint, SW_HIDE);
            if (menu::visible()) {
                auto m = menu::resolved();
                auto previous = std::move(rows);
                build(m);
                width = std::min<int>(r.right - 16, m.value("width", 380));
                int n = static_cast<int>(rows.size()) - 1;
                page = std::max(1, (static_cast<int>(r.bottom) - 56) / line - 2);
                first = std::min(first, std::max(0, n - page));
                show(panel, p.x + 8, p.y + 44, width, line * (n > page ? page + 2 : n + 1), false, rows != previous);
            } else {
                first = 0;
                if (panel && IsWindowVisible(panel)) ShowWindow(panel, SW_HIDE);
            }
        }
        MSG msg{};
        for (HWND w : {hint, panel})
            if (w) while (PeekMessageW(&msg, w, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
};
}
