// Renders the REAL CairnPanel offscreen.
//
// The widget harness (shot.cpp) draws sample widgets - enough to judge a button,
// silent about whether a toolbar row still lines up. This one constructs an
// actual CairnPanel and calls Draw(), so a layout regression is visible here
// before anyone builds the client.
//
// The embedded core does not need a model for layout capture: RedSquirrelBridge reports
// setup errors while the panels continue to render their empty states.
// most of what a first-time user sees - so they are worth being able to look at.
#include "imgui.h"
#include "imgui_internal.h"
#include "CairnPanel.h"
#include "CairnStyle.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
int W = 1600, H = 980;
std::vector<unsigned char> g_pixels;

inline void Blend(int x, int y, float r, float g, float b, float a) {
    if (x < 0 || y < 0 || x >= W || y >= H || a <= 0.0f) return;
    unsigned char* px = &g_pixels[(static_cast<size_t>(y) * W + x) * 4];
    const float ia = 1.0f - a;
    px[0] = static_cast<unsigned char>(std::min(255.0f, r * 255.0f * a + px[0] * ia));
    px[1] = static_cast<unsigned char>(std::min(255.0f, g * 255.0f * a + px[1] * ia));
    px[2] = static_cast<unsigned char>(std::min(255.0f, b * 255.0f * a + px[2] * ia));
    px[3] = 255;
}

void Rasterize(ImDrawData* dd) {
    unsigned char* tex = nullptr;
    int tw = 0, th = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&tex, &tw, &th);

    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        for (const ImDrawCmd& cmd : cl->CmdBuffer) {
            if (cmd.UserCallback) continue;
            const ImVec4 clip = cmd.ClipRect;
            for (unsigned int i = 0; i < cmd.ElemCount; i += 3) {
                const ImDrawIdx* idx = cl->IdxBuffer.Data + cmd.IdxOffset + i;
                const ImDrawVert* v0 = cl->VtxBuffer.Data + cmd.VtxOffset + idx[0];
                const ImDrawVert* v1 = cl->VtxBuffer.Data + cmd.VtxOffset + idx[1];
                const ImDrawVert* v2 = cl->VtxBuffer.Data + cmd.VtxOffset + idx[2];

                const int minx = std::max((int)std::floor(std::min({v0->pos.x, v1->pos.x, v2->pos.x})), (int)clip.x);
                const int maxx = std::min((int)std::ceil (std::max({v0->pos.x, v1->pos.x, v2->pos.x})), (int)clip.z);
                const int miny = std::max((int)std::floor(std::min({v0->pos.y, v1->pos.y, v2->pos.y})), (int)clip.y);
                const int maxy = std::min((int)std::ceil (std::max({v0->pos.y, v1->pos.y, v2->pos.y})), (int)clip.w);
                const float area = (v1->pos.x - v0->pos.x) * (v2->pos.y - v0->pos.y) -
                                   (v2->pos.x - v0->pos.x) * (v1->pos.y - v0->pos.y);
                if (area == 0.0f) continue;

                for (int y = miny; y <= maxy; ++y) {
                    for (int x = minx; x <= maxx; ++x) {
                        const float px = x + 0.5f, py = y + 0.5f;
                        float w0 = ((v1->pos.x - px) * (v2->pos.y - py) - (v2->pos.x - px) * (v1->pos.y - py)) / area;
                        float w1 = ((v2->pos.x - px) * (v0->pos.y - py) - (v0->pos.x - px) * (v2->pos.y - py)) / area;
                        float w2 = 1.0f - w0 - w1;
                        if (w0 < -0.0001f || w1 < -0.0001f || w2 < -0.0001f) continue;

                        auto chan = [&](int shift, ImU32 c) { return ((c >> shift) & 0xFF) / 255.0f; };
                        const float r = w0*chan(0,v0->col) + w1*chan(0,v1->col) + w2*chan(0,v2->col);
                        const float g = w0*chan(8,v0->col) + w1*chan(8,v1->col) + w2*chan(8,v2->col);
                        const float b = w0*chan(16,v0->col)+ w1*chan(16,v1->col)+ w2*chan(16,v2->col);
                        float a       = w0*chan(24,v0->col)+ w1*chan(24,v1->col)+ w2*chan(24,v2->col);

                        // Text and icons come from the font atlas; solid fills use
                        // its white pixel, so sampling is unconditional.
                        const float u = w0*v0->uv.x + w1*v1->uv.x + w2*v2->uv.x;
                        const float v = w0*v0->uv.y + w1*v1->uv.y + w2*v2->uv.y;
                        const int sx = std::clamp((int)(u * tw), 0, tw - 1);
                        const int sy = std::clamp((int)(v * th), 0, th - 1);
                        a *= tex[(static_cast<size_t>(sy) * tw + sx) * 4 + 3] / 255.0f;
                        Blend(x, y, r, g, b, a);
                    }
                }
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string theme_arg = argc > 1 ? argv[1] : "dark";
    const std::string out = argc > 2 ? argv[2] : "panel.raw";
    redsquirrel::legacy::Theme theme = redsquirrel::legacy::Theme::Dark;
    if (theme_arg == "light")    theme = redsquirrel::legacy::Theme::Light;
    if (theme_arg == "midnight") theme = redsquirrel::legacy::Theme::Midnight;
    if (theme_arg == "ember")    theme = redsquirrel::legacy::Theme::Ember;
    if (theme_arg == "contrast") theme = redsquirrel::legacy::Theme::Contrast;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;           // always the shipped default layout
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.Fonts->AddFontDefault();
    unsigned char* t; int tw, th;
    io.Fonts->GetTexDataAsRGBA32(&t, &tw, &th);
    io.Fonts->SetTexID((ImTextureID)(intptr_t)1);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.DisplaySize = ImVec2((float)W, (float)H);

    redsquirrel::legacy::ApplyCairnStyle(ImGui::GetStyle(), theme);
    const redsquirrel::legacy::Palette& p = redsquirrel::legacy::CcaPalette();

    redsquirrel::legacy::CairnPanel panel;
    panel.SetTheme(theme);

    // Enough frames for the dock builder to run and the animations to settle.
    for (int frame = 0; frame < 24; ++frame) {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        panel.Draw();
        ImGui::Render();
    }

    g_pixels.assign((size_t)W*H*4, 0);
    for (int i = 0; i < W*H; ++i) {
        g_pixels[i*4+0] = (unsigned char)(p.background.x*255);
        g_pixels[i*4+1] = (unsigned char)(p.background.y*255);
        g_pixels[i*4+2] = (unsigned char)(p.background.z*255);
        g_pixels[i*4+3] = 255;
    }
    io.DeltaTime = 1.0f/60.0f;
    ImGui::NewFrame();
    panel.Draw();
    ImGui::Render();
    Rasterize(ImGui::GetDrawData());

    FILE* f = std::fopen(out.c_str(), "wb");
    std::fwrite(g_pixels.data(), 1, g_pixels.size(), f);
    std::fclose(f);
    std::printf("%s %dx%d\n", out.c_str(), W, H);
    return 0;
}
