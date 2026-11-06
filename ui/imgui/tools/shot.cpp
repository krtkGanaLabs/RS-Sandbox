// Offscreen harness: renders our widgets with a software rasterizer so the UI
// can be looked at without a GPU, a window, or the backend running.
//
// ImGui draw data is just clipped, textured, vertex-coloured triangles, so a
// renderer is not much more than a barycentric fill. Being able to SEE a change
// is worth the hundred lines - every visual decision until now has been made
// blind and verified by asking someone else to build it.
#include "imgui.h"
#include "imgui_internal.h"
#include "CairnStyle.h"
#include "CairnWidgets.h"
#include "CairnMotion.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int W = 1180, H = 760;
std::vector<unsigned char> g_pixels;  // RGBA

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

void Frame(bool final_pass, const char* title, redsquirrel::legacy::Theme theme, ImVec2 mouse, bool down) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)W, (float)H);
    io.DeltaTime = 1.0f / 60.0f;
    io.MousePos = mouse;
    io.MouseDown[0] = down;
    ImGui::NewFrame();
    redsquirrel::legacy::motion::NewFrame();

    const redsquirrel::legacy::Palette& p = redsquirrel::legacy::CcaPalette();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##shot", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);

    ImGui::TextUnformatted(title);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    ImGui::TextUnformatted("Button tiers  -  resting, and hovered where the cursor sits");
    ImGui::Spacing();
    using redsquirrel::legacy::ui::Tier;
    redsquirrel::legacy::ui::Button("Send question", Tier::Primary);   ImGui::SameLine();
    redsquirrel::legacy::ui::Button("New chat", Tier::Ghost);          ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Full reindex", Tier::Neutral);    ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Apply change", Tier::Positive);   ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Discard", Tier::Destructive);

    ImGui::Spacing(); ImGui::Spacing();
    ImGui::BeginDisabled(true);
    redsquirrel::legacy::ui::Button("Send question##d", Tier::Primary);   ImGui::SameLine();
    redsquirrel::legacy::ui::Button("New chat##d", Tier::Ghost);          ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Full reindex##d", Tier::Neutral);    ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Apply change##d", Tier::Positive);   ImGui::SameLine();
    redsquirrel::legacy::ui::Button("Discard##d", Tier::Destructive);
    ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextDisabled("  disabled");

    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextUnformatted("Palette roles");
    ImGui::Spacing();
    struct Role { const char* name; ImVec4 c; };
    const Role roles[] = {
        {"background", p.background}, {"surface", p.surface},
        {"surfaceRaised", p.surfaceRaised}, {"border", p.border},
        {"text", p.text}, {"textMuted", p.textMuted},
        {"accent", p.accent}, {"add", p.add},
        {"remove", p.remove}, {"warn", p.warn},
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 base = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 10; ++i) {
        const float x = base.x + i * 112.0f;
        dl->AddRectFilled(ImVec2(x, base.y), ImVec2(x + 100, base.y + 46),
                          ImGui::GetColorU32(roles[i].c), 7.0f);
        dl->AddRect(ImVec2(x, base.y), ImVec2(x + 100, base.y + 46),
                    ImGui::GetColorU32(p.border), 7.0f);
        dl->AddText(ImVec2(x, base.y + 52), ImGui::GetColorU32(p.textMuted), roles[i].name);
    }
    ImGui::Dummy(ImVec2(0, 76));

    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextUnformatted("Chat cards  -  yours right, the assistant left");
    ImGui::Spacing();
    base = ImGui::GetCursorScreenPos();
    const float availw = ImGui::GetContentRegionAvail().x;
    auto card = [&](float y, bool user, const char* who, const char* body, ImVec4 col) {
        const float w = availw * 0.62f;
        const float x = user ? base.x + availw - w : base.x;
        dl->AddRectFilled(ImVec2(x, base.y + y), ImVec2(x + w, base.y + y + 54),
                          ImGui::GetColorU32(ImVec4(col.x, col.y, col.z, 0.10f)), 10.0f);
        const float sx = user ? x + w - 2.5f : x;
        dl->AddRectFilled(ImVec2(sx, base.y + y + 4), ImVec2(sx + 2.5f, base.y + y + 50),
                          ImGui::GetColorU32(col), 2.0f);
        dl->AddText(ImVec2(x + 10, base.y + y + 7), ImGui::GetColorU32(col), who);
        dl->AddText(ImVec2(x + 10, base.y + y + 26), ImGui::GetColorU32(p.text), body);
    };
    card(0,  true,  "You",       "Change Scheduler to log when a task completes", p.accent);
    card(64, false, "Assistant", "Scheduler::submit pushes onto queue_ and logs.", p.add);
    ImGui::Dummy(ImVec2(0, 132));

    ImGui::Spacing();
    ImGui::TextUnformatted("Inputs and progress");
    ImGui::Spacing();
    static char buf[64] = "ImGui::Begin";
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##f", "path prefix, e.g. src/net", buf, sizeof(buf));
    ImGui::SameLine();
    ImGui::ProgressBar(0.62f, ImVec2(320, 0), "58 / 96 files");

    ImGui::End();
    ImGui::Render();
    if (final_pass) Rasterize(ImGui::GetDrawData());
}

}  // namespace

int main(int argc, char** argv) {
    const std::string theme_arg = argc > 1 ? argv[1] : "dark";
    const std::string out = argc > 2 ? argv[2] : "shot.raw";
    redsquirrel::legacy::Theme theme = redsquirrel::legacy::Theme::Dark;
    const char* title = "Cairn Dark";
    if (theme_arg == "light")    { theme = redsquirrel::legacy::Theme::Light;    title = "Cairn Paper"; }
    if (theme_arg == "midnight") { theme = redsquirrel::legacy::Theme::Midnight; title = "Midnight"; }
    if (theme_arg == "ember")    { theme = redsquirrel::legacy::Theme::Ember;    title = "Ember"; }
    if (theme_arg == "contrast") { theme = redsquirrel::legacy::Theme::Contrast; title = "High contrast"; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* tex; int tw, th;
    io.Fonts->GetTexDataAsRGBA32(&tex, &tw, &th);
    io.Fonts->SetTexID((ImTextureID)(intptr_t)1);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

    redsquirrel::legacy::ApplyCairnStyle(ImGui::GetStyle(), theme);

    const redsquirrel::legacy::Palette& p = redsquirrel::legacy::CcaPalette();
    g_pixels.assign((size_t)W * H * 4, 0);
    for (int i = 0; i < W * H; ++i) {
        g_pixels[i*4+0] = (unsigned char)(p.background.x * 255);
        g_pixels[i*4+1] = (unsigned char)(p.background.y * 255);
        g_pixels[i*4+2] = (unsigned char)(p.background.z * 255);
        g_pixels[i*4+3] = 255;
    }

    // Several frames so the hover animation settles at its target before the
    // frame that gets rasterized - otherwise the shot catches a fade mid-flight.
    const ImVec2 hover(175.0f, 98.0f);   // over the ghost button, the interesting case
    for (int i = 0; i < 40; ++i) Frame(false, title, theme, hover, false);
    Frame(true, title, theme, hover, false);

    FILE* f = std::fopen(out.c_str(), "wb");
    std::fwrite(g_pixels.data(), 1, g_pixels.size(), f);
    std::fclose(f);
    std::printf("%s %dx%d\n", out.c_str(), W, H);
    ImGui::DestroyContext();
    return 0;
}
