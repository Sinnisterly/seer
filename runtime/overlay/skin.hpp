// What the menu is painted with: the look's colors and layout, its font and pictures in ImGui's
// font atlas (so no graphics API needs code of its own), backgrounds and icons.
#pragma once
#include "self/look.hpp"
#include "self/pieces.hpp"
#include "loathe/log.hpp"
#include "icons.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

namespace loathe::overlay {

inline ImVec4 hex(const std::string& s, float a = 1.f)
{
    if (s.size() != 7 || s[0] != '#') return ImVec4(0.996f, 0.059f, 0.141f, a);
    unsigned v = strtoul(s.c_str() + 1, nullptr, 16);
    return ImVec4(((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, a);
}

// Black or white text on a color: whichever has more contrast by WCAG relative luminance.
inline ImVec4 on_color(ImVec4 c)
{
    auto linear = [](float v) { return v <= .03928f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f); };
    const float l = .2126f * linear(c.x) + .7152f * linear(c.y) + .0722f * linear(c.z);
    return (l + .05f) / .05f >= 1.05f / (l + .05f) ? ImVec4(0, 0, 0, 1) : ImVec4(1, 1, 1, 1);
}

// The menu's "look" with every key filled in.
struct Look
{
    json raw;  // as cleaned
    std::string pages, kind, texture, fit, image, logo;
    int columns = 1, angle = 180;
    bool details = false, split = false;
    float height = 0, spacing = 6, corners = 8, border = 1, row_opacity = .05f, opacity = .96f, strength = .1f, size = 17;
    ImVec4 text, dim, row, field, line, color, color2;

    void read(const json& in)
    {
        raw = self::clean_look(in, [](std::string) {});
        const json &l = raw.at("layout"), &c = raw.at("colors"), &b = raw.at("background");
        pages = l.at("pages").get<std::string>();
        columns = l.at("columns").get<int>();
        details = l.at("details").get<bool>();
        split = l.at("split").get<bool>();
        height = l.at("height").get<float>();
        spacing = l.at("spacing").get<float>();
        corners = raw.at("corners").get<float>();
        border = raw.at("border").get<float>();
        row_opacity = raw.at("row_opacity").get<float>() / 100;
        kind = b.at("kind").get<std::string>();
        texture = b.at("texture").get<std::string>();
        fit = b.at("fit").get<std::string>();
        image = kind == "image" ? b.at("image").get<std::string>() : std::string();
        angle = b.at("angle").get<int>();
        opacity = b.at("opacity").get<float>() / 100;
        strength = b.at("strength").get<float>() / 100;
        size = raw.at("font").at("size").get<float>();
        logo = raw.at("logo").get<std::string>();
        text = hex(c.at("text").get<std::string>());
        dim = hex(c.at("dim").get<std::string>());
        row = hex(c.at("row").get<std::string>());
        field = hex(c.at("field").get<std::string>());
        line = hex(c.at("line").get<std::string>());
        color = hex(b.at("color").get<std::string>());
        color2 = hex(b.at("color2").get<std::string>());
    }
};

struct Picture
{
    int w = 0, h = 0;            // as saved in the atlas
    int full_w = 0, full_h = 0;  // as the file says
    int rect = -1;
    ImVec2 uv0, uv1;
};

// PNG or JPEG bytes to RGBA, no larger than max on either side. Empty when it is not a picture.
inline std::vector<uint32_t> decode_picture(const std::string& bytes, int max, Picture& out)
{
    std::vector<uint32_t> pixels;
    if (bytes.empty()) return pixels;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* convert = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
        && SUCCEEDED(factory->CreateStream(&stream))
        && SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), (DWORD)bytes.size()))
        && SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder))
        && SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h && w <= 16384 && h <= 16384) {
        const double k = std::min(1.0, (double)max / std::max(w, h));
        const UINT sw = std::max(1u, (UINT)std::lround(w * k)), sh = std::max(1u, (UINT)std::lround(h * k));
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(frame, sw, sh, WICBitmapInterpolationModeFant))
            && SUCCEEDED(factory->CreateFormatConverter(&convert))
            && SUCCEEDED(convert->Initialize(scaler, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            pixels.resize((size_t)sw * sh);
            if (SUCCEEDED(convert->CopyPixels(nullptr, sw * 4, sw * sh * 4, reinterpret_cast<BYTE*>(pixels.data())))) {
                out.w = (int)sw;
                out.h = (int)sh;
                out.full_w = (int)w;
                out.full_h = (int)h;
            } else {
                pixels.clear();
            }
        }
    }
    for (IUnknown* u : { (IUnknown*)convert, (IUnknown*)scaler, (IUnknown*)frame, (IUnknown*)decoder, (IUnknown*)stream, (IUnknown*)factory })
        if (u) u->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    return pixels;
}

// The fonts and pictures in this context's atlas.
struct Atlas
{
    ImFont *body = nullptr, *title = nullptr, *small_font = nullptr;
    bool darken = false;  // for a target that brightens what is written to it (sRGB)

    const Picture* picture(const std::string& name) const
    {
        auto p = pictures_.find(name);
        return p != pictures_.end() && p->second.rect >= 0 ? &p->second : nullptr;
    }

    // Call between frames. True when a font texture the renderer already made is now stale.
    // wanted: file name and the largest side to keep.
    bool build(const Look& look, float s, const std::map<std::string, int>& wanted)
    {
        std::string key = look.raw.at("font").dump() + std::to_string((int)std::lround(look.size * s * 4)) + (darken ? "d" : "");
        for (auto& [name, max] : wanted) key += "|" + name + ":" + std::to_string(max);
        ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
        // shortcut: a file replaced under the same name shows after the look or size changes, or a restart.
        if (key == key_ && body && atlas.IsBuilt()) return false;
        const bool stale = atlas.TexID != ImTextureID{};
        key_ = key;

        std::map<std::string, std::vector<uint32_t>> pixels;
        pictures_.clear();
        for (auto& [name, max] : wanted) {
            std::vector<uint32_t> p;
            try {
                p = decode_picture(name.starts_with("mem:") ? self::icon_bytes(name) : self::file_bytes(name), max, pictures_[name]);
            } catch (const std::exception&) {
            }
            if (darken)
                for (auto& pixel : p)
                    for (int shift = 0; shift < 24; shift += 8) {
                        const float v = ((pixel >> shift) & 255) / 255.f;
                        pixel = (pixel & ~(255u << shift)) | ((uint32_t)std::lround(std::pow(v, 2.2f) * 255) << shift);
                    }
            if (p.empty()) log::warn("Menu", "Could not show the picture {}", name);
            else pixels[name] = std::move(p);
        }

        atlas.Clear();
        atlas.TexDesiredWidth = pixels.empty() ? 0 : 2048;
        load_fonts(look, s);
        for (auto& [name, p] : pixels) {
            Picture& pic = pictures_[name];
            pic.rect = atlas.AddCustomRectRegular(pic.w + 2, pic.h + 2);
        }
        unsigned char* tex = nullptr;
        int tw = 0, th = 0;
        atlas.GetTexDataAsRGBA32(&tex, &tw, &th);
        if (!tex) {
            log::warn("Menu", "Could not build the menu's font, using the built-in one");
            atlas.Clear();
            pictures_.clear();
            body = title = small_font = atlas.AddFontDefault();
            atlas.GetTexDataAsRGBA32(&tex, &tw, &th);
            return stale;
        }
        for (auto& [name, p] : pixels) {
            Picture& pic = pictures_[name];
            const ImFontAtlasCustomRect* r = atlas.GetCustomRectByIndex(pic.rect);
            // A one pixel copy of the edge all around, so smooth scaling does not pick up a neighbour.
            for (int y = 0; y < pic.h + 2; y++)
                for (int x = 0; x < pic.w + 2; x++)
                    reinterpret_cast<uint32_t*>(tex)[(size_t)(r->Y + y) * tw + r->X + x] =
                        p[(size_t)std::clamp(y - 1, 0, pic.h - 1) * pic.w + std::clamp(x - 1, 0, pic.w - 1)];
            pic.uv0 = ImVec2((r->X + 1.f) / tw, (r->Y + 1.f) / th);
            pic.uv1 = ImVec2((r->X + 1.f + pic.w) / tw, (r->Y + 1.f + pic.h) / th);
        }
        return stale;
    }

private:
    std::string key_, font_;
    std::map<std::string, Picture> pictures_;

    // ImGui's font reader trusts its input, so Windows gets to refuse a bad file first.
    static bool good_font(std::string& bytes)
    {
        if (bytes.size() < 12) return false;
        DWORD count = 0;
        HANDLE h = AddFontMemResourceEx(bytes.data(), (DWORD)bytes.size(), nullptr, &count);
        if (h) RemoveFontMemResourceEx(h);
        return h != nullptr;
    }

    static std::string font_bytes(const json& look)
    {
        try {
            self::FontSource src = self::font_source(look);
            if (src.bytes.empty() && !src.path.empty()) {
                std::ifstream in(std::filesystem::path(src.path), std::ios::binary);
                src.bytes.assign(std::istreambuf_iterator<char>(in), {});
            }
            return good_font(src.bytes) ? src.bytes : std::string();
        } catch (const std::exception&) {
            return {};
        }
    }

    void load_fonts(const Look& look, float s)
    {
        ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
        font_ = font_bytes(look.raw);
        if (font_.empty()) {
            log::warn("Menu", "Could not use the menu's font, using Segoe UI");
            font_ = font_bytes(json::object());
        }
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        auto add = [&](float ratio) {
            const float px = std::round(look.size * s * ratio);
            if (font_.empty()) {
                ImFontConfig d;
                d.SizePixels = px;
                return atlas.AddFontDefault(&d);
            }
            return atlas.AddFontFromMemoryTTF(font_.data(), (int)font_.size(), px, &cfg);
        };
        body = add(1);
        title = add(1.35f);
        small_font = add(.85f);
    }
};

// ---- Painting -------------------------------------------------------------------

inline std::vector<ImVec2> round_rect(const ImRect& r, float radius)
{
    radius = std::min({ radius, r.GetWidth() / 2, r.GetHeight() / 2 });
    std::vector<ImVec2> out;
    const float cx[] = { r.Max.x - radius, r.Max.x - radius, r.Min.x + radius, r.Min.x + radius };
    const float cy[] = { r.Min.y + radius, r.Max.y - radius, r.Max.y - radius, r.Min.y + radius };
    const int steps = radius < 1 ? 0 : 6;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i <= steps; i++) {
            const float a = IM_PI / 2 * (c - 1 + (steps ? (float)i / steps : 0));
            out.push_back(ImVec2(cx[c] + std::cos(a) * radius, cy[c] + std::sin(a) * radius));
        }
    return out;
}

// The part of a convex shape inside another. Both go clockwise on screen.
inline std::vector<ImVec2> clip_shape(std::vector<ImVec2> shape, const std::vector<ImVec2>& by)
{
    std::vector<ImVec2> next;
    for (size_t i = 0; i < by.size() && !shape.empty(); i++) {
        const ImVec2 a = by[i], b = by[(i + 1) % by.size()];
        const ImVec2 e(b.x - a.x, b.y - a.y);
        if (e.x * e.x + e.y * e.y < 1e-6f) continue;
        auto side = [&](const ImVec2& p) { return e.x * (p.y - a.y) - e.y * (p.x - a.x); };
        next.clear();
        for (size_t k = 0; k < shape.size(); k++) {
            const ImVec2 p = shape[k], q = shape[(k + 1) % shape.size()];
            const float dp = side(p), dq = side(q);
            if (dp >= 0) next.push_back(p);
            if ((dp >= 0) != (dq >= 0)) next.push_back(ImVec2(p.x + (q.x - p.x) * dp / (dp - dq), p.y + (q.y - p.y) * dp / (dp - dq)));
        }
        shape.swap(next);
    }
    return shape;
}

// One panel's background: color, gradient or image, then the texture. Only this fades with opacity.
inline void paint_background(ImDrawList* dl, const Look& look, const Atlas& atlas, const ImRect& r, float radius, float s, float fade)
{
    const float alpha = look.opacity * fade;
    if (alpha <= 0) return;
    auto solid = [](ImVec4 c, float a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, a)); };
    const ImU32 white = solid(ImVec4(1, 1, 1, 1), alpha);
    const std::vector<ImVec2> outline = round_rect(r, radius);
    const Picture* img = look.kind == "image" ? atlas.picture(look.image) : nullptr;
    const ImTextureID tex = ImGui::GetIO().Fonts->TexID;

    if (img && look.fit == "tile") {
        // shortcut: tiles under 24 pixels are drawn larger, to keep the triangle count small.
        const float k = std::max(s, 24.f / std::max(1, std::min(img->full_w, img->full_h)));
        const float tw = img->full_w * k, th = img->full_h * k;
        dl->PushTextureID(tex);
        for (float y = r.Min.y; y < r.Max.y; y += th)
            for (float x = r.Min.x; x < r.Max.x; x += tw) {
                const auto part = clip_shape({ { x, y }, { x + tw, y }, { x + tw, y + th }, { x, y + th } }, outline);
                if (part.size() < 3) continue;
                dl->PrimReserve((int)(part.size() - 2) * 3, (int)part.size());
                for (size_t i = 2; i < part.size(); i++)
                    for (size_t n : { (size_t)0, i - 1, i }) dl->PrimWriteIdx((ImDrawIdx)(dl->_VtxCurrentIdx + n));
                for (const ImVec2& p : part)
                    dl->PrimWriteVtx(p, ImVec2(ImLerp(img->uv0.x, img->uv1.x, (p.x - x) / tw), ImLerp(img->uv0.y, img->uv1.y, (p.y - y) / th)), white);
            }
        dl->PopTextureID();
    } else if (img) {
        ImVec2 a = img->uv0, b = img->uv1;
        if (look.fit == "fill") {
            const float want = r.GetWidth() / r.GetHeight(), have = (float)img->w / img->h;
            if (have > want) {
                const float cut = (b.x - a.x) * (1 - want / have) / 2;
                a.x += cut, b.x -= cut;
            } else {
                const float cut = (b.y - a.y) * (1 - have / want) / 2;
                a.y += cut, b.y -= cut;
            }
        }
        dl->AddImageRounded(tex, r.Min, r.Max, a, b, white, radius);
    } else {
        const int from = dl->VtxBuffer.Size;
        dl->AddRectFilled(r.Min, r.Max, solid(look.color, alpha), radius);
        if (look.kind == "gradient") {
            const float a = look.angle * IM_PI / 180, dx = std::sin(a), dy = -std::cos(a);
            const float half = (std::fabs(r.GetWidth() * dx) + std::fabs(r.GetHeight() * dy)) / 2;
            const ImVec2 c = r.GetCenter();
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, from, dl->VtxBuffer.Size, ImVec2(c.x - dx * half, c.y - dy * half),
                ImVec2(c.x + dx * half, c.y + dy * half), solid(look.color, 1), solid(look.color2, 1));
        }
    }

    const float strength = look.strength * .4f * alpha;
    if (look.texture == "none" || strength <= 0) return;
    const ImU32 ink = solid(look.text, strength);
    auto fill = [&](std::vector<ImVec2> shape) {
        shape = clip_shape(std::move(shape), outline);
        if (shape.size() > 2) dl->AddConvexPolyFilled(shape.data(), (int)shape.size(), ink);
    };
    if (look.texture == "stripes") {
        // As repeating-linear-gradient(120deg, ink 0 8px, transparent 8px 20px).
        const ImVec2 d(.8660254f, .5f), n(-.5f, .8660254f);
        const float length = r.GetWidth() * d.x + r.GetHeight() * d.y;
        const ImVec2 c = r.GetCenter(), start(c.x - d.x * length / 2, c.y - d.y * length / 2);
        const float reach = r.GetWidth() + r.GetHeight();
        auto at = [&](float along, float across) { return ImVec2(start.x + d.x * along + n.x * across, start.y + d.y * along + n.y * across); };
        for (float t = 0; t < length; t += 20 * s)
            fill({ at(t, -reach), at(t + 8 * s, -reach), at(t + 8 * s, reach), at(t, reach) });
    } else if (look.texture == "dots") {
        for (float y = r.Min.y + 8 * s; y < r.Max.y; y += 16 * s)
            for (float x = r.Min.x + 8 * s; x < r.Max.x; x += 16 * s) {
                std::vector<ImVec2> dot;
                for (int i = 0; i < 8; i++) dot.push_back(ImVec2(x + std::cos(i * IM_PI / 4) * 2 * s, y + std::sin(i * IM_PI / 4) * 2 * s));
                fill(std::move(dot));
            }
    } else {
        const float w = std::max(1.f, std::round(s)), step = std::round(22 * s);
        for (float x = r.Min.x; x < r.Max.x; x += step) fill({ { x, r.Min.y }, { x + w, r.Min.y }, { x + w, r.Max.y }, { x, r.Max.y } });
        for (float y = r.Min.y; y < r.Max.y; y += step) fill({ { r.Min.x, y }, { r.Max.x, y }, { r.Max.x, y + w }, { r.Min.x, y + w } });
    }
}

// A built-in icon, drawn as 2 wide strokes in a 24 by 24 box. False when there is no such name.
inline bool paint_icon(ImDrawList* dl, const std::string& name, ImVec2 at, float size, ImU32 color)
{
    for (const Icon& icon : kIcons) {
        if (name != icon.name) continue;
        const float k = size / 24, width = std::max(1.f, 2 * k);
        std::vector<ImVec2> path;
        auto flush = [&](bool closed) {
            if (path.size() > 1) dl->AddPolyline(path.data(), (int)path.size(), color, closed ? ImDrawFlags_Closed : 0, width);
            if (!closed && !path.empty()) {
                dl->AddCircleFilled(path.front(), width / 2, color);
                dl->AddCircleFilled(path.back(), width / 2, color);
            }
            path.clear();
        };
        const char* p = icon.path;
        auto number = [&] {
            char* end = nullptr;
            const float v = std::strtof(p, &end);
            p = end;
            return v;
        };
        while (*p) {
            const char c = *p++;
            if (c == 'M' || c == 'L') {
                if (c == 'M') flush(false);
                const float x = number(), y = number();
                path.push_back(ImVec2(at.x + x * k, at.y + y * k));
            } else if (c == 'Z') {
                flush(true);
            } else if (c == 'O') {
                flush(false);
                const float x = number(), y = number(), rad = number();
                const ImVec2 center(at.x + x * k, at.y + y * k);
                if (rad <= 1) dl->AddCircleFilled(center, std::max(1.f, width * .75f), color);
                else dl->AddCircle(center, rad * k, color, 0, width);
            }
        }
        flush(false);
        return true;
    }
    return false;
}

}
