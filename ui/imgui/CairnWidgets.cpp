#include "CairnWidgets.h"

#include "CairnMotion.h"
#include "CairnStyle.h"

#include "imgui_internal.h"

namespace redsquirrel::legacy::ui {
namespace {

struct Look {
    ImVec4 fill;       // resting
    ImVec4 hover;      // fully hovered
    ImVec4 active;     // held
    ImVec4 text;
    bool   outline;    // draw a hairline at rest (ghost buttons have no fill)
};

ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

Look LookFor(Tier tier) {
    const Palette& p = CcaPalette();
    const bool dark = IsDarkTheme(CurrentTheme());
    // Text that sits ON the accent has to contrast with the accent, not with the
    // panel. In a light theme that is white; in a dark theme the accent is bright
    // enough that near-black reads better than white does.
    const ImVec4 on_accent = dark ? ImVec4(0.06f, 0.08f, 0.11f, 1.0f)
                                  : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    switch (tier) {
        case Tier::Primary:
            return {ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.92f),
                    ImVec4(p.accent.x, p.accent.y, p.accent.z, 1.00f),
                    ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.78f),
                    on_accent, false};
        case Tier::Ghost:
            return {ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.00f),
                    ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.20f),
                    ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.32f),
                    p.text, false};
        case Tier::Positive:
            return {ImVec4(p.add.x, p.add.y, p.add.z, 0.20f),
                    ImVec4(p.add.x, p.add.y, p.add.z, 0.34f),
                    ImVec4(p.add.x, p.add.y, p.add.z, 0.48f),
                    p.text, true};
        case Tier::Destructive:
            return {ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.16f),
                    ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.30f),
                    ImVec4(p.remove.x, p.remove.y, p.remove.z, 0.44f),
                    p.text, true};
        case Tier::Neutral:
        default:
            return {p.surfaceRaised,
                    Mix(p.surfaceRaised, p.accent, 0.28f),
                    Mix(p.surfaceRaised, p.accent, 0.44f),
                    p.text, false};
    }
}

// `compact`, not `small`: <windows.h> defines `small` as a typedef for char in
// rpcndr.h, so a parameter with that name compiles under g++ and fails under
// MSVC the moment this file is reached from a translation unit that includes it.
// This codebase has already lost a build to exactly that macro once - Fonts::small
// had to become Fonts::caption for the same reason.
bool Draw(const char* label, Tier tier, ImVec2 size, bool compact) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;

    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 pad = compact ? ImVec2(style.FramePadding.x, 1.0f) : style.FramePadding;
    const ImVec2 text_size = ImGui::CalcTextSize(label, nullptr, true);
    if (size.x <= 0.0f) size.x = text_size.x + pad.x * 2.0f;
    if (size.y <= 0.0f) size.y = text_size.y + pad.y * 2.0f;

    const ImGuiID id = window->GetID(label);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));

    ImGui::ItemSize(size, pad.y > 0.0f ? style.FramePadding.y : 0.0f);
    if (!ImGui::ItemAdd(bb, id)) return false;

    bool hovered = false, held = false;
    const bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);

    // Interruptible: moving the pointer away mid-fade continues from where the
    // colour is rather than snapping, which is what makes a row of buttons feel
    // like one surface instead of several independent lights.
    const float hover_t = motion::Approach(id ^ 0x9E37u, hovered ? 1.0f : 0.0f, 0.34f);
    // Press is faster than release on purpose. A button should feel like it
    // answers immediately and relaxes afterwards.
    const float press_t = motion::Approach(id ^ 0x85EBu, held ? 1.0f : 0.0f,
                                           held ? 0.75f : 0.30f);

    const Look look = LookFor(tier);
    ImVec4 fill = Mix(look.fill, look.hover, hover_t);
    fill = Mix(fill, look.active, press_t);

    // Everything drawn here multiplies by style.Alpha so BeginDisabled() dims a
    // custom button exactly as it dims a built-in one.
    const float alpha = style.Alpha;
    fill.w *= alpha;

    // A 1px inset while held. Not a scale - scaling text makes it shimmer - just
    // enough edge movement to read as a press.
    const float inset = press_t;
    const ImVec2 lo(bb.Min.x + inset, bb.Min.y + inset);
    const ImVec2 hi(bb.Max.x - inset, bb.Max.y - inset);
    const float rounding = style.FrameRounding;

    ImDrawList* dl = window->DrawList;
    if (fill.w > 0.001f) dl->AddRectFilled(lo, hi, ImGui::GetColorU32(fill), rounding);

    // A ghost button still has to look like a button. With no fill and no edge
    // it is indistinguishable from a label until the pointer happens to cross
    // it, which makes the primary action findable and every secondary one a
    // guess. A hairline at rest costs almost no visual weight and restores the
    // affordance; it then strengthens towards the accent on hover.
    {
        const Palette& pal = CcaPalette();
        ImVec4 edge;
        float weight;
        if (look.outline) {
            edge = look.hover;
            weight = 0.55f;
        } else if (tier == Tier::Ghost || tier == Tier::Neutral) {
            edge = Mix(pal.border, look.hover, hover_t);
            weight = (tier == Tier::Ghost ? 0.42f : 0.30f) + 0.45f * hover_t;
        } else {
            edge = look.hover;
            weight = 0.0f;
        }
        if (weight > 0.001f) {
            edge.w = weight * alpha;
            dl->AddRect(lo, hi, ImGui::GetColorU32(edge), rounding, 0, 1.0f);
        }
    }

    // Keyboard focus gets a real ring. Gamepad and tab navigation are otherwise
    // invisible on custom-drawn widgets, which silently breaks keyboard use.
    if (ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible) {
        const Palette& p = CcaPalette();
        dl->AddRect(ImVec2(lo.x - 2.0f, lo.y - 2.0f), ImVec2(hi.x + 2.0f, hi.y + 2.0f),
                    ImGui::GetColorU32(ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.85f * alpha)),
                    rounding + 2.0f, 0, 1.5f);
    }

    ImVec4 text_col = look.text;
    text_col.w *= alpha;
    ImGui::PushStyleColor(ImGuiCol_Text, text_col);
    ImGui::RenderTextClipped(lo, hi, label, nullptr, &text_size,
                             style.ButtonTextAlign, &bb);
    ImGui::PopStyleColor();
    return pressed;
}

}  // namespace

bool Button(const char* label, Tier tier, const ImVec2& size) {
    return Draw(label, tier, size, /*compact=*/false);
}

bool SmallButton(const char* label, Tier tier) {
    return Draw(label, tier, ImVec2(0, 0), /*compact=*/true);
}

}  // namespace redsquirrel::legacy::ui
