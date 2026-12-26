// Draws a menu without a game, offscreen on DirectX 11's software renderer.
//   seer_look_test <menu.json> <out.png> [width height scale] [hover x y]
//   seer_look_test --test <menu.json>    checks a few pixels
// Pictures are read from mod_menu_files next to this program, as the menu reads them.
#include <functional>
#include <map>
#include <memory>
#include "rows.hpp"
#include "loathe/engine.hpp"
#include "loathe/paths.hpp"
#include "imgui_impl_dx11.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <filesystem>
#include <fstream>

using loathe::json;

// ImGui's backend is built to call this; the overlay has its own that loads the compiler late.
extern "C" HRESULT WINAPI loathe_D3DCompile(LPCVOID src, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines, ID3DInclude* inc,
                                            LPCSTR entry, LPCSTR target, UINT f1, UINT f2, ID3DBlob** code, ID3DBlob** errors)
{
    return D3DCompile(src, size, name, defines, inc, entry, target, f1, f2, code, errors);
}

namespace loathe::engines { void add(std::unique_ptr<Engine>); }

namespace {
int failures = 0;
#define CHECK(x) (static_cast<bool>(x) ? void() : void((std::printf("line %d: %s\n", __LINE__, #x), ++failures)))

const float kClear[4] = { 0.2f, 0.4f, 0.6f, 1.f };
constexpr uint32_t kClearPixel = 0xFF996633;  // the same, as RGBA bytes

struct Shot
{
    int w = 0, h = 0;
    std::vector<uint32_t> pixels;
    ImRect menu;
    uint32_t at(float x, float y) const { return pixels[(size_t)y * w + (size_t)x]; }
};

ID3D11Device* dev = nullptr;
ID3D11DeviceContext* ctx = nullptr;

// Drawn after the menu each frame, and where each named control ended up.
std::function<void(loathe::overlay::Rows&)> extra;
std::map<std::string, ImRect> spots_of;
std::vector<std::string> todo;  // what the next render clicks, one after another; "type:x" types

Shot render(const json& m, int w, int h, float scale, ImVec2 mouse = ImVec2(-1000, -1000))
{
    spots_of.clear();
    Shot shot;
    shot.w = w;
    shot.h = h;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2((float)w, (float)h);
    ImGui_ImplDX11_Init(dev, ctx);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *target = nullptr, *staging = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateTexture2D(&d, nullptr, &target);
    dev->CreateRenderTargetView(target, nullptr, &rtv);
    d.BindFlags = 0;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    dev->CreateTexture2D(&d, nullptr, &staging);
    {
        loathe::overlay::Rows rows;
        rows.act = [](json) {};
        rows.base_scale = scale;
        rows.probe = [](const std::string& name) { spots_of[name] = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
        // Enough frames for the menu to measure itself and finish fading in.
        const int steps = (int)todo.size() * 9;
        ImVec2 pointer = mouse;
        for (int i = 0; i < 45 + steps; i++) {
            if (rows.prepare(m, (float)h)) ImGui_ImplDX11_InvalidateDeviceObjects();
            ImGui_ImplDX11_NewFrame();
            io.DeltaTime = 1.f / 30;
            const int at = i - 10, step = at >= 0 && at < steps ? at % 9 : -1;
            pointer = mouse;
            if (step >= 0) {
                const std::string& what = todo[at / 9];
                const bool typed = what.starts_with("type:");
                if (typed && step == 0) io.AddInputCharactersUTF8(what.c_str() + 5);
                if (!typed) {
                    CHECK(spots_of.count(what) || step > 0);
                    if (spots_of.count(what)) pointer = ImVec2(spots_of[what].Min.x + 12, spots_of[what].GetCenter().y);
                    if (step == 2) io.AddMouseButtonEvent(0, true);
                    if (step == 4) io.AddMouseButtonEvent(0, false);
                }
                if (spots_of.count(what) && !typed) io.AddMousePosEvent(pointer.x, pointer.y);
            } else {
                io.AddMousePosEvent(mouse.x, mouse.y);
            }
            if (!todo.empty()) Sleep(5);  // pictures arrive on their own thread
            ImGui::NewFrame();
            rows.window(m, 1000 + i * 33);
            if (extra) extra(rows);
            ImGui::Render();
        }
        if (const ImGuiWindow* win = ImGui::FindWindowByName("###loathe_menu")) shot.menu = win->Rect();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, kClear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
    todo.clear();
    ctx->CopyResource(staging, target);
    D3D11_MAPPED_SUBRESOURCE map{};
    shot.pixels.resize((size_t)w * h);
    if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) {
        for (int y = 0; y < h; y++) memcpy(shot.pixels.data() + (size_t)y * w, static_cast<char*>(map.pData) + y * map.RowPitch, (size_t)w * 4);
        ctx->Unmap(staging, 0);
    }
    rtv->Release();
    target->Release();
    staging->Release();
    ImGui_ImplDX11_Shutdown();
    ImGui::DestroyContext();
    return shot;
}

bool save_png(const std::filesystem::path& path, const uint32_t* pixels, int w, int h)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    std::vector<uint32_t> bgra(pixels, pixels + (size_t)w * h);
    for (auto& p : bgra) p = 0xFF000000 | (p & 0x0000FF00) | ((p & 0xFF) << 16) | ((p >> 16) & 0xFF);
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
        && SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
        && SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
        && SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
        && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&format))
        && SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, reinterpret_cast<BYTE*>(bgra.data())))
        && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    for (IUnknown* u : { (IUnknown*)frame, (IUnknown*)encoder, (IUnknown*)stream, (IUnknown*)factory })
        if (u) u->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

int channel_gap(uint32_t a, uint32_t b)
{
    int most = 0;
    for (int i = 0; i < 24; i += 8) most = std::max(most, std::abs((int)((a >> i) & 255) - (int)((b >> i) & 255)));
    return most;
}

void test(json m)
{
    // A red picture, saved where the menu looks for them.
    const std::filesystem::path folder = loathe::paths::data_dir() / L"mod_menu_files";
    std::filesystem::create_directories(folder);
    const std::vector<uint32_t> red(64 * 64, 0xFF0000FF);
    CHECK(save_png(folder / L"look_test_red.png", red.data(), 64, 64));

    json& look = m["look"];
    m["width"] = 500;
    look["border"] = 0;
    look["corners"] = 12;
    look["background"] = { { "kind", "color" }, { "color", "#202020" }, { "opacity", 100 }, { "texture", "none" } };

    // The left padding, level with the header and near the bottom: nothing but background is there.
    auto top = [](const Shot& s) { return s.at(s.menu.Min.x + 5, s.menu.Min.y + 24); };
    auto low = [](const Shot& s) { return s.at(s.menu.Min.x + 5, s.menu.Max.y - 24); };
    auto outside_clear = [](const Shot& s) {
        for (int y = 0; y < s.h; y++)
            for (int x = 0; x < s.w; x++)
                if (!ImRect(s.menu.Min, ImVec2(s.menu.Max.x, s.menu.Max.y)).Contains(ImVec2(x + .5f, y + .5f)) && s.at((float)x, (float)y) != kClearPixel)
                    return false;
        return true;
    };

    Shot s = render(m, 1280, 720, 1);
    CHECK(s.menu.GetWidth() == 500 && s.menu.GetHeight() > 100);
    CHECK(top(s) == 0xFF202020 && low(s) == 0xFF202020);
    CHECK(s.at(s.menu.Min.x + 1, s.menu.Min.y + 1) == kClearPixel);  // rounded corner
    CHECK(outside_clear(s));

    look["background"]["opacity"] = 0;
    s = render(m, 1280, 720, 1);
    CHECK(top(s) == kClearPixel && low(s) == kClearPixel);
    look["background"]["opacity"] = 100;

    look["background"]["kind"] = "gradient";
    look["background"]["color"] = "#000000";
    look["background"]["color2"] = "#C0C0C0";
    look["background"]["angle"] = 180;
    s = render(m, 1280, 720, 1);
    CHECK(channel_gap(top(s), low(s)) > 100);
    CHECK(outside_clear(s));

    look["background"]["kind"] = "image";
    look["background"]["image"] = "look_test_red.png";
    for (const char* fit : { "stretch", "fill", "tile" }) {
        look["background"]["fit"] = fit;
        s = render(m, 1280, 720, 1);
        CHECK(top(s) == 0xFF0000FF && low(s) == 0xFF0000FF);
        CHECK(outside_clear(s));
    }

    // A picture that is missing leaves the background color.
    look["background"]["image"] = "nothing_here.png";
    look["background"]["color"] = "#202020";
    s = render(m, 1280, 720, 1);
    CHECK(top(s) == 0xFF202020);

    look["background"]["kind"] = "color";
    look["colors"]["text"] = "#FFFFFF";
    look["background"]["strength"] = 100;
    for (const char* texture : { "stripes", "dots", "grid" }) {
        look["background"]["texture"] = texture;
        s = render(m, 1280, 720, 1);
        int plain = 0, inked = 0;
        for (int y = (int)s.menu.Max.y - 60; y < (int)s.menu.Max.y - 14; y++) {
            const uint32_t p = s.at(s.menu.Min.x + 6, (float)y), q = s.at(s.menu.Min.x + 9, (float)y);
            for (uint32_t v : { p, q }) (v == 0xFF202020 ? plain : inked)++;
        }
        if (!(plain && inked)) std::printf("  texture %s: %d plain, %d inked\n", texture, plain, inked);
        CHECK(plain && inked);
        CHECK(outside_clear(s));
    }

    // Too big for the screen: it still fits.
    m["width"] = 1600;
    s = render(m, 800, 450, 2);
    CHECK(s.menu.Min.x >= 0 && s.menu.Min.y >= 0 && s.menu.Max.x <= 800 && s.menu.Max.y <= 450);
    std::filesystem::remove(folder / L"look_test_red.png");
}

// How many pixels in the box are about this color (RGBA bytes).
int inked(const Shot& s, ImRect r, uint32_t color)
{
    int n = 0;
    for (int y = std::max(0, (int)r.Min.y); y < std::min(s.h, (int)r.Max.y + 1); y++)
        for (int x = std::max(0, (int)r.Min.x); x < std::min(s.w, (int)r.Max.x + 1); x++)
            n += channel_gap(s.at((float)x, (float)y), color) < 24;
    return n;
}

void shot(const Shot& s, const char* name)
{
    char folder[MAX_PATH]{};
    if (GetEnvironmentVariableA("SEER_SHOTS", folder, MAX_PATH)) CHECK(save_png(std::filesystem::path(folder) / name, s.pixels.data(), s.w, s.h));
}

// The ready-made pieces: a star, a grid, an ESP box and the radar with a made up world.
// Hands the list its pictures.
struct PictureEngine : loathe::Engine
{
    std::string id() const override { return "look"; }
    std::string label() const override { return "Look"; }
    json tree(const json&) override { return {}; }
    json inspect(const json&) override { return {}; }
    json set(const json&) override { return {}; }
    json invoke(const json&) override { return {}; }
    json classes(const json&) override { return {}; }
    json class_info(const json&) override { return {}; }
    json picture(const json& a) override
    {
        static const char* const png[] = { "iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAYAAABzenr0AAAAZ0lEQVR42u3XwREAEAxEUdWl/wL0QgMMiUR22Mw4/3ciSuEYpoq00UmJhmO0YVfIafwI4RU3IbzjKkRUfBuRCoiOLxF/A27FpwgCCEgH8B6AAPA1hFhIIFYyiKUUYi2H+JjAfM2enQ6PjrTs/68wdwAAAABJRU5ErkJggg==",
            "iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAYAAABzenr0AAAAZ0lEQVR42u3XwREAEAxEUdUpTLHaoAGGRCI7bGac/zsRKXEUk0ttoxMSdcdIw6aQ0/gRwiquQljHRQiv+DYiFOAdXyL+BtyKTxEEEBAO4D0AAeBrCLGQQKxkEEspxFoO8TGB+Zo9Ox201Fs7zS8B+QAAAABJRU5ErkJggg==",
            "iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAYAAABzenr0AAAAZ0lEQVR42u3XwREAEAxEUTWpXU3aoAGGRCI7bGac/zsRKXEUU0tuoxMSdcdIw6aQ0/gRwiquQljHRQiv+DYiFOAdXyL+BtyKTxEEEBAO4D0AAeBrCLGQQKxkEEspxFoO8TGB+Zo9Ox2V0qJ7KDe+4AAAAABJRU5ErkJggg==" };
        return { { "png", png[a["value"].get<int>() % 3] } };
    }
};

void pieces(const json& base)
{
    auto row = [](const char* id, const char* text, bool favorite) {
        return json{ { "type", "feature" }, { "id", id }, { "text", text }, { "enabled", true }, { "available", true }, { "control", "none" },
                     { "favorite", favorite }, { "pinned", favorite }, { "hotkey", "" }, { "inputs", json::array() } };
    };
    auto button = [&](const char* id, const char* text) {
        json r = row(id, text, false);
        r["button"] = true;
        return r;
    };
    auto slider = [&](const char* id, const char* text) {
        json r = row(id, text, false);
        r.update({ { "control", "slider" }, { "value", 40 }, { "min", 0 }, { "max", 100 }, { "step", 1 } });
        return r;
    };
    json names = json::array({ "Potion", "Elixir of the mountain king and all of his many distant relatives, extra large bottle",
                               "Bomb", "Ancient Sword of the Northern Watch" });
    for (int i = 4; i < 5000; i++) names.push_back("Item number " + std::to_string(i));
    json rows = json::array();
    for (int i = 0; i < 5000; i++) rows.push_back({ { "name", names[i] }, { "value", i } });
    const json amount = json::array({ { { "index", 1 }, { "name", "Amount" }, { "kind", "number" }, { "value", 5 } } });
    const json grid = { { "type", "grid" }, { "key", "0/6" }, { "title", "" }, { "columns", 3 }, { "rows", rows }, { "source", { { "kind", "typed" } } },
                        { "feature", "give" }, { "inputs", amount } };
    const json spots = { { "type", "spots" }, { "available", true }, { "back", true }, { "spots", json::array({
        { { "index", 0 }, { "name", "Boss door" }, { "map", "Cave" } }, { { "index", 1 }, { "name", "Shop" }, { "map", "" } } }) } };
    const json groups = json::array({ { { "index", 0 }, { "color", "#ff0000" }, { "label", "Enemy" } } });
    const json radar = { { "type", "radar" }, { "id", "r" }, { "on", true }, { "available", true }, { "corner", "tr" }, { "size", 200 }, { "range", 50 }, { "groups", groups } };
    const json esp = { { "type", "esp" }, { "id", "e" }, { "on", true }, { "available", true }, { "range", 100 }, { "groups", groups },
                       { "show", { { "box", true }, { "name", true }, { "distance", true }, { "health", true }, { "line", true } } } };
    const json aim = { { "type", "aim" }, { "id", "m" }, { "on", false }, { "available", true }, { "range", 100 }, { "key", "Mouse4" }, { "groups", groups } };
    json m = base;
    m["accent"] = "#00ff00";
    m["width"] = 420;
    m["profiles"] = json::array({ "Boss fight", "Exploring" });
    json reset = { { "type", "reset" }, { "text", "Reset to defaults" } };
    m["tabs"] = json::array({ { { "name", "Main" }, { "items", json::array({ row("god", "God mode", true), row("jump", "Jump", false),
        slider("speed", "Speed"), button("heal", "Heal the whole party"), reset, spots, grid, esp, radar, aim }) } } });
    m["notices"] = json::array({ { { "text", "God mode on" }, { "kind", "good" } } });
    const json whole = loathe::overlay::with_own_pages(m);
    CHECK(whole["tabs"].size() == 3 && whole["tabs"][1]["name"] == "Favorites" && whole["tabs"][2]["name"] == "Profiles");
    const uint32_t green = 0xFF00FF00, red = 0xFF0000FF;

    // Text on the accent is black or white, whichever reads better.
    using loathe::overlay::hex;
    using loathe::overlay::on_color;
    CHECK(on_color(hex("#00ff00")).x == 0 && on_color(hex("#8b0000")).x == 1 && on_color(hex("#ffffff")).x == 0);

    // Everything folded, nothing but names and one control.
    Shot s = render(whole, 640, 900, 1);
    CHECK(spots_of.count("piece:spots") && spots_of.count("piece:grid:0/6") && !spots_of.count("tile:0") && !spots_of.count("spot:save"));
    CHECK(inked(s, spots_of["god:star"], green) == 0);
    shot(s, "menu-rest.png");
    // The star shows, lit, under the mouse.
    s = render(whole, 640, 900, 1, spots_of["god"].GetCenter());
    CHECK(inked(s, spots_of["god:star"], green) > 10);
    shot(s, "menu-hover.png");

    static loathe::world::Frame world_frame;
    world_frame.camera.ok = true;
    world_frame.camera.right[0] = world_frame.camera.up[1] = world_frame.camera.forward[2] = 1;
    world_frame.up[0] = world_frame.up[2] = 0;
    world_frame.up[1] = 1;
    world_frame.things = { { 1, 0, { 3, 0, 10 }, 2, 50, 100, "Skeleton" } };
    extra = [&](loathe::overlay::Rows& r) {
        r.hud(whole, true, 2000);
        loathe::overlay::WorldPaint p;
        p.dl = ImGui::GetBackgroundDrawList();
        p.font = ImGui::GetFont();
        p.back = IM_COL32(20, 20, 20, 255);
        p.line = IM_COL32(150, 160, 170, 255);
        p.text = IM_COL32(255, 255, 255, 255);
        p.accent = IM_COL32(0, 255, 0, 255);
        p.probe = r.probe;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        loathe::overlay::draw_esp(p, esp, world_frame, screen);
        loathe::overlay::draw_radar(p, radar, world_frame, screen);
    };
    todo = { "piece:spots", "piece:e", "piece:m" };
    s = render(whole, 1280, 900, 1);
    CHECK(spots_of.count("spot:save") && spots_of.count("spot:back") && spots_of.count("e:value") && spots_of.count("m:value"));
    CHECK(inked(s, ImRect(640, 0, 1280, 900), red) > 50);  // the ESP box, its line and the radar dot
    CHECK(spots_of.count("esp:1") && spots_of.count("radar:1"));
    // The box's color shows on all four sides, dark on both sides of it.
    {
        auto at = [&](int x, int y) { return s.pixels[(size_t)y * s.w + x]; };
        int top = 0;
        while (top < 899 && at(874, top) != red) ++top;
        int left = 640, right = 1279, bottom = 899;
        const int mid = top + 60;
        while (left < 1279 && at(left, mid) != red) ++left;
        while (right > 640 && at(right, mid) != red) --right;
        while (bottom > top && at(874 - 20, bottom) != red) --bottom;
        CHECK(right - left > 20 && bottom - top > 80 && at(left, mid) == red && at(right, mid) == red && at(874 - 20, bottom) == red);
        CHECK(at(left - 1, mid) != red && at(left + 1, mid) != red && at(left - 1, mid) == at(left + 1, mid));
    }
    shot(s, "menu-teleport-esp.png");
    extra = nullptr;

    todo = { "piece:grid:0/6", "tile:3" };
    s = render(whole, 640, 900, 1);
    int shown = 0;
    for (auto& [name, r] : spots_of) shown += name.starts_with("tile:");
    CHECK(shown > 0 && shown < 40 && spots_of.count("grid:run:0/6") && spots_of.count("grid:search:0/6"));  // only the ones in sight
    shot(s, "menu-items.png");

    loathe::engines::add(std::make_unique<PictureEngine>());
    json pictured = whole;
    pictured["tabs"][0]["items"][6]["source"] = { { "kind", "objects" }, { "engine", "look" } };
    todo = { "piece:grid:0/6", "tile:1" };
    s = render(pictured, 640, 900, 1);
    CHECK(spots_of.count("grid:run:0/6") && spots_of["tile:1"].Min.y == spots_of["tile:0"].Min.y);  // tiles
    shot(s, "menu-tiles.png");

    todo = { "search", "type:o" };
    s = render(whole, 640, 900, 1);
    CHECK(spots_of.count("tile:0") && spots_of.count("god"));
    shot(s, "menu-search.png");

    json own = whole;
    own["tabs"] = json::array({ whole["tabs"][2], whole["tabs"][1] });
    todo = { "piece:profiles" };
    s = render(own, 640, 600, 1, ImVec2(0, 0));
    CHECK(spots_of.count("profile:save") && spots_of.count("notifications"));
    shot(s, "menu-profiles.png");

    // The quick panel and a notice stay with the menu closed.
    json closed = whole;
    extra = [&](loathe::overlay::Rows& r) { r.hud(closed, false, 2000); };
    json nothing = closed;
    nothing["tabs"] = json::array({ { { "name", "Main" }, { "items", json::array() } } });
    s = render(nothing, 1280, 720, 1);  // the window itself is beside the point here
    CHECK(spots_of.count("quick:god") && spots_of.count("notice"));
    extra = nullptr;

    // Every layout at a small size.
    for (const char* pages : { "top", "bottom", "left", "right" })
        for (int columns : { 1, 2 }) {
            json tiny = whole;
            tiny["width"] = 640;
            tiny["look"]["layout"]["pages"] = pages;
            tiny["look"]["layout"]["columns"] = columns;
            tiny["look"]["layout"]["details"] = columns == 2 && std::string(pages) == "top";
            tiny["look"]["layout"]["split"] = columns == 2 && std::string(pages) == "top";
            s = render(tiny, 800, 450, 1);
            CHECK(s.menu.Max.x <= 800 && s.menu.Max.y <= 450 && spots_of.count("search"));
            if (std::string(pages) == "left" && columns == 2) {
                tiny["width"] = 760;
                shot(render(tiny, 1000, 760, 1), "menu-small-left-2col.png");
            }
        }

    json light = whole;
    light["look"]["colors"] = { { "text", "#1b1f24" }, { "dim", "#5d6570" }, { "row", "#000000" }, { "field", "#ffffff" }, { "line", "#c3c9d1" } };
    light["look"]["background"] = { { "kind", "color" }, { "color", "#f3f4f6" } };
    light["accent"] = "#1668d6";
    todo = { "piece:spots" };
    shot(render(light, 640, 900, 1), "menu-light.png");

    // A script's switch, button, toggle and slider are rows like the rest.
    json script = whole;
    json sw = row("script:s:a", "Auto loot", false), tg = row("script:s:c", "Loot gold too", false), sl = slider("script:s:d", "Loot distance");
    tg["enabled"] = false;
    sl["bare"] = true;
    script["tabs"] = json::array({ { { "name", "Script" }, { "items", json::array({ sw, button("script:s:b", "Loot everything now"), tg, sl }) } } });
    s = render(script, 640, 500, 1, ImVec2(0, 0));
    CHECK(!spots_of.count("script:s:a:star"));
    CHECK(spots_of.count("script:s:c") && !spots_of.count("script:s:d") && spots_of.count("script:s:d:value"));  // a slider has no switch
    shot(s, "menu-script.png");
}
}

int main(int argc, char** argv)
{
    loathe::paths::init(GetModuleHandleW(nullptr), "");  // saved pictures are next to this program
    const bool checking = argc > 2 && std::string(argv[1]) == "--test";
    if (argc < 3) {
        std::printf("usage: seer_look_test <menu.json> <out.png> [width height scale] [hover x y]\n");
        return 2;
    }
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
        std::printf("no software renderer\n");
        return 1;
    }
    const json m = json::parse(std::ifstream(argv[checking ? 2 : 1]));
    if (checking) {
        test(m);
        pieces(m);
        std::printf("%d failures\n", failures);
    } else {
        const int w = argc > 4 ? std::atoi(argv[3]) : 1920, h = argc > 4 ? std::atoi(argv[4]) : 1080;
        const float scale = argc > 5 ? (float)std::atof(argv[5]) : 0.f;
        const ImVec2 mouse = argc > 7 ? ImVec2((float)std::atof(argv[6]), (float)std::atof(argv[7])) : ImVec2(-1000, -1000);
        const Shot s = render(m, w, h, scale, mouse);
        if (!save_png(std::filesystem::path(argv[2]), s.pixels.data(), w, h)) {
            std::printf("could not write %s\n", argv[2]);
            ++failures;
        }
        std::printf("menu %.0f %.0f %.0f x %.0f\n", s.menu.Min.x, s.menu.Min.y, s.menu.GetWidth(), s.menu.GetHeight());
    }
    ctx->Release();
    dev->Release();
    return failures != 0;
}
