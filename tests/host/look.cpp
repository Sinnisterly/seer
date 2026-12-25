// Draws a menu without a game, offscreen on DirectX 11's software renderer.
//   seer_look_test <menu.json> <out.png> [width height scale] [hover x y]
//   seer_look_test --test <menu.json>    checks a few pixels
// Pictures are read from mod_menu_files next to this program, as the menu reads them.
#include "rows.hpp"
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

Shot render(const json& m, int w, int h, float scale, ImVec2 mouse = ImVec2(-1000, -1000))
{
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
        // Enough frames for the menu to measure itself and finish fading in.
        for (int i = 0; i < 40; i++) {
            if (rows.prepare(m, (float)h)) ImGui_ImplDX11_InvalidateDeviceObjects();
            ImGui_ImplDX11_NewFrame();
            io.DeltaTime = 1.f / 30;
            io.AddMousePosEvent(mouse.x, mouse.y);
            ImGui::NewFrame();
            rows.window(m, 1000 + i * 33);
            ImGui::Render();
        }
        if (const ImGuiWindow* win = ImGui::FindWindowByName("###loathe_menu")) shot.menu = win->Rect();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, kClear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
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
