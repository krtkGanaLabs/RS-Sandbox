#include "CairnStyle.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace redsquirrel::legacy {
namespace {

// ---------------------------------------------------------------------------
// Palettes
// ---------------------------------------------------------------------------
// Both themes are authored, not derived from one another. A naive invert of a
// dark theme gives you muddy mid-greys and an accent that no longer has enough
// contrast against white, which is why the light theme below has its own
// darker, less saturated accent and its own warm neutral ramp.
//
// The one rule shared by both: elevation reads as *lighter*. background <
// surface < surfaceRaised in luminance for dark, and the same ordering for
// light (paper -> off-white -> white). Keeping the direction consistent means a
// popup looks like a popup in either theme.

constexpr ImVec4 Rgb(float r, float g, float b, float a = 1.0f) {
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

Palette MakeDarkPalette() {
    Palette p;
    // Three clearly separated greys, not two-and-a-bit. The old surface and
    // surfaceRaised were 9 points apart, which reads as one colour under any
    // glare - so panels, inputs and popups all looked like the same plane and
    // nothing had edges. Widening the gaps is what makes the layout legible
    // before a single accent is spent.
    p.background    = Rgb(16, 18, 23);      // #101217 - the ground everything sits on
    p.surface       = Rgb(25, 29, 36);      // #191D24 - panels and inputs
    p.surfaceRaised = Rgb(38, 45, 56);      // #262D38 - popups, headers, active tabs
    p.border        = Rgb(54, 63, 77);      // #363F4D - visible, still quiet
    p.text          = Rgb(226, 232, 240);   // #E2E8F0 - off-white; pure white glares
    p.textMuted     = Rgb(141, 152, 170);   // #8D98AA
    p.accent        = Rgb(88, 166, 255);    // #58A6FF - brighter azure, carries at 20% alpha
    p.add           = Rgb(86, 190, 128);    // #56BE80 - green, clearly not the accent
    p.remove        = Rgb(240, 113, 113);   // #F07171 - rose
    p.warn          = Rgb(240, 180, 70);    // #F0B446 - amber
    return p;
}

// Deeper ground and a wider gap between the three surfaces. On an OLED or in a
// dim room the default's #101217 already reads as black, so the separation that
// makes panels visible has to come from the surfaces above it, not from the
// ground going darker still.
Palette MakeMidnightPalette() {
    Palette p;
    p.background    = Rgb(9, 11, 15);
    p.surface       = Rgb(21, 25, 33);
    p.surfaceRaised = Rgb(36, 43, 56);
    p.border        = Rgb(56, 66, 82);
    p.text          = Rgb(232, 238, 246);
    p.textMuted     = Rgb(136, 148, 168);
    p.accent        = Rgb(108, 178, 255);
    p.add           = Rgb(80, 196, 130);
    p.remove        = Rgb(246, 116, 116);
    p.warn          = Rgb(246, 186, 74);
    return p;
}

// Warm dark. Identical structure, copper accent, neutrals biased towards brown
// rather than blue - the point of a second dark theme is a different room and a
// different time of day, not a different layout.
Palette MakeEmberPalette() {
    Palette p;
    p.background    = Rgb(23, 20, 18);
    p.surface       = Rgb(33, 29, 26);
    p.surfaceRaised = Rgb(48, 42, 37);
    p.border        = Rgb(68, 59, 52);
    p.text          = Rgb(238, 230, 221);
    p.textMuted     = Rgb(168, 154, 140);
    p.accent        = Rgb(226, 143, 74);
    p.add           = Rgb(146, 184, 106);
    p.remove        = Rgb(232, 110, 92);
    p.warn          = Rgb(232, 180, 84);
    return p;
}

// Accessibility. Every pair here clears WCAG AA against the surface it sits on,
// and the theme deliberately does NOT rely on the low-alpha fills the others
// use for hover and selection - at 18% alpha a state is invisible to a lot of
// people, and a UI that only works if you can see a 6% tint is not finished.
Palette MakeContrastPalette() {
    Palette p;
    p.background    = Rgb(0, 0, 0);
    p.surface       = Rgb(18, 18, 20);
    p.surfaceRaised = Rgb(44, 45, 50);
    p.border        = Rgb(120, 126, 138);
    p.text          = Rgb(255, 255, 255);
    p.textMuted     = Rgb(190, 196, 208);
    p.accent        = Rgb(120, 190, 255);
    p.add           = Rgb(94, 224, 143);
    p.remove        = Rgb(255, 130, 130);
    p.warn          = Rgb(255, 200, 80);
    return p;
}

Palette MakeLightPalette() {
    Palette p;
    p.background    = Rgb(242, 241, 237);   // #F2F1ED - warm paper, not #FFF
    p.surface       = Rgb(251, 250, 247);   // #FBFAF7
    p.surfaceRaised = Rgb(255, 255, 255);   // #FFFFFF
    p.border        = Rgb(216, 213, 205);   // #D8D5CD
    p.text          = Rgb(35, 38, 43);       // #23262B - near-black with a cool cast
    p.textMuted     = Rgb(107, 114, 128);    // #6B7280
    p.accent        = Rgb(31, 111, 178);     // #1F6FB2 - darkened for contrast on paper
    p.add           = Rgb(47, 125, 79);      // #2F7D4F
    p.remove        = Rgb(178, 58, 58);      // #B23A3A
    p.warn          = Rgb(166, 116, 15);     // #A6740F
    return p;
}

// Defaults to the dark palette at static-init time. This is deliberate: it
// guarantees CcaPalette() returns sane values even if a host application draws
// the panel without ever calling ApplyCairnStyle().
Palette   g_palette = MakeDarkPalette();
Theme     g_theme   = Theme::Dark;
Fonts     g_fonts;

// Push*/PopFontIfPushed track whether a push actually happened, so a missing
// system font can never leave the font stack unbalanced.
std::vector<char> g_fontPushStack;

ImVec4 WithAlpha(const ImVec4& c, float a) { return ImVec4(c.x, c.y, c.z, a); }

// Mix towards `b` by t. Used for hover/active states so they are derived from
// the palette rather than being extra hand-picked colours.
ImVec4 Mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t,
                  a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t,
                  a.w + (b.w - a.w) * t);
}

bool FileExists(const std::string& path) {
    if (path.empty()) return false;
    FILE* f = nullptr;
#if defined(_MSC_VER)
    if (fopen_s(&f, path.c_str(), "rb") != 0) return false;
#else
    f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string FontsDir() {
    // Resolve from the environment rather than hard-coding C:\Windows, because
    // a non-trivial number of corporate images put Windows on another drive.
    const char* root = std::getenv("SystemRoot");
    if (!root || !*root) root = std::getenv("windir");
    std::string base = (root && *root) ? std::string(root) : std::string("C:\\Windows");
    if (!base.empty() && (base.back() == '\\' || base.back() == '/')) base.pop_back();
    return base + "\\Fonts\\";
}

// Try each candidate in order; return the first that loads. Returns nullptr if
// none of them exist, which callers treat as "use the built-in font".
ImFont* TryLoadFont(ImFontAtlas* atlas,
                    const std::vector<std::string>& candidates,
                    float pixelSize,
                    bool monospaced) {
    ImFontConfig cfg;
    // Oversampling is what makes 13-16px text look crisp instead of smeared.
    // Horizontal oversampling matters most for proportional text; for the mono
    // font we snap to the pixel grid horizontally instead, which keeps columns
    // of code aligned.
    cfg.OversampleH = monospaced ? 2 : 3;
    cfg.OversampleV = 1;
    cfg.PixelSnapH  = monospaced;
    cfg.RasterizerMultiply = 1.0f;

    const std::string dir = FontsDir();
    for (const std::string& name : candidates) {
        const std::string path = dir + name;
        if (!FileExists(path)) continue;
        ImFont* f = atlas->AddFontFromFileTTF(path.c_str(), pixelSize, &cfg,
                                              atlas->GetGlyphRangesDefault());
        if (f) return f;
    }
    return nullptr;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

const Palette& CcaPalette() { return g_palette; }
const Fonts&   CcaFonts()   { return g_fonts; }
Theme          CurrentTheme() { return g_theme; }

bool IsDarkTheme(Theme theme) { return theme != Theme::Light; }

const char* ThemeName(Theme theme) {
    switch (theme) {
        case Theme::Light:    return "Cairn Paper";
        case Theme::Midnight: return "Midnight";
        case Theme::Ember:    return "Ember";
        case Theme::Contrast: return "High contrast";
        case Theme::Dark:
        default:              return "Cairn Dark";
    }
}

ImU32 TintU32(const ImVec4& colour, float alpha) {
    return ImGui::GetColorU32(WithAlpha(colour, alpha));
}

void ApplyCairnStyle(ImGuiStyle& style, Theme theme) {
    g_theme   = theme;
    switch (theme) {
        case Theme::Light:    g_palette = MakeLightPalette();    break;
        case Theme::Midnight: g_palette = MakeMidnightPalette(); break;
        case Theme::Ember:    g_palette = MakeEmberPalette();    break;
        case Theme::Contrast: g_palette = MakeContrastPalette(); break;
        case Theme::Dark:
        default:              g_palette = MakeDarkPalette();     break;
    }
    const Palette& p = g_palette;

    // --- Form -------------------------------------------------------------
    // Rounding: enough to soften the debug-overlay hard corners, small enough
    // that dense rows still tile cleanly. 5px on frames, 6 on windows.
    // A radius SCALE rather than one number used everywhere. Nested corners have
    // to relax outward or the inner ones look pinched: a 7px control inside a
    // 10px panel reads correctly, two 5px corners inside each other do not.
    style.WindowRounding    = 10.0f;
    style.ChildRounding     = 8.0f;
    style.FrameRounding     = 7.0f;
    style.PopupRounding     = 12.0f;   // floating layers get the softest corner
    style.ScrollbarRounding = 12.0f;   // fully capsular
    style.GrabRounding      = 12.0f;
    style.TabRounding       = 8.0f;

    // Hairlines only. Regions are separated by whitespace and type hierarchy;
    // boxing everything is what produces the "grey box soup" look.
    style.WindowBorderSize = 0.0f;   // panels are separated by tone, not outline
    style.ChildBorderSize  = 0.0f;
    style.PopupBorderSize  = 1.0f;   // a popup floats, so it does need an edge
    style.FrameBorderSize  = 0.0f;   // an outlined input on a filled panel is the
                                     // single clearest tell of an untouched theme
    style.TabBorderSize    = 0.0f;

    // --- Spacing scale ----------------------------------------------------
    // Controls were 22px tall in a 12px-padded window: cramped widgets inside a
    // roomy panel, which is what reads as "unstyled". Padding goes up until a
    // button is a comfortable target, and vertical item spacing goes up with it
    // so rows breathe instead of stacking.
    style.WindowPadding    = ImVec2(Metrics::kSpaceMd, Metrics::kSpaceMd - 2.0f);
    style.FramePadding     = ImVec2(Metrics::kSpaceMd, Metrics::kSpaceSm - 1.0f);
    style.CellPadding      = ImVec2(Metrics::kSpaceSm, Metrics::kSpaceXs + 2.0f);
    style.ItemSpacing      = ImVec2(Metrics::kSpaceSm, Metrics::kSpaceSm);
    style.ItemInnerSpacing = ImVec2(Metrics::kSpaceSm, Metrics::kSpaceXs + 2.0f);
    style.IndentSpacing    = Metrics::kSpaceMd + 2.0f;
    style.ScrollbarSize    = 10.0f;   // thin: it is chrome, not content
    style.GrabMinSize      = 10.0f;
    style.SeparatorTextBorderSize = 1.0f;
    style.SeparatorTextPadding    = ImVec2(Metrics::kSpaceLg, Metrics::kSpaceXs);

    // Left-align window titles; centred titles read as a dialog box, and every
    // one of these panels is a persistent workspace, not a dialog.
    style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    style.ButtonTextAlign  = ImVec2(0.5f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_None;  // removes the collapse arrow clutter

    style.AntiAliasedLines       = true;
    style.AntiAliasedLinesUseTex = true;
    style.AntiAliasedFill        = true;

    // --- Colours ----------------------------------------------------------
    // Every entry below is derived from the nine palette roles. Nothing here is
    // a one-off literal.
    ImVec4* c = style.Colors;

    const bool dark = IsDarkTheme(theme);
    // "lift" mixes towards white in dark themes and towards black in light
    // themes, so hover/active states read as *closer to the viewer* in both.
    const ImVec4 lift = dark ? ImVec4(1, 1, 1, 1) : ImVec4(0, 0, 0, 1);

    c[ImGuiCol_Text]                  = p.text;
    c[ImGuiCol_TextDisabled]          = p.textMuted;
    // THE structural fix. WindowBg was the same colour as the dockspace ground,
    // so every panel was invisible: the whole app read as one flat sheet with
    // hairlines ruled across it. A panel has to sit *on* the ground, not be it.
    // Everything else in this file is decoration compared to this one line.
    c[ImGuiCol_WindowBg]              = p.surface;
    c[ImGuiCol_ChildBg]               = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg]               = p.surfaceRaised;
    // A border is a last resort, and when one is unavoidable it should be felt
    // rather than seen. At full strength these turned every popup into a boxed
    // dialog; at 40% they read as an edge catching light.
    c[ImGuiCol_Border]                = WithAlpha(p.border, 0.40f);
    c[ImGuiCol_BorderShadow]          = ImVec4(0, 0, 0, 0);

    // Inputs are recessed *into* the panel, so they go darker than it - the
    // opposite of buttons, which sit proud of it. Same colour for both is why
    // nothing looked clickable.
    // Recessed relative to the PANEL, in both directions. Panels are painted
    // with `surface`, so an input has to move away from surface towards the
    // ground - which is darker in a dark theme and also darker in a light one.
    // The old form mixed towards `surface`, which in a light theme landed on
    // the panel colour itself and made every input invisible.
    c[ImGuiCol_FrameBg]               = Mix(p.surface, p.background, dark ? 0.65f : 0.55f);
    c[ImGuiCol_FrameBgHovered]        = Mix(p.surface, lift, dark ? 0.10f : 0.06f);
    // The focused input lifts AND takes an accent cast, so "where does my typing
    // go" is answered from across the room rather than by hunting for a caret.
    c[ImGuiCol_FrameBgActive]         = Mix(Mix(p.surface, lift, 0.12f), p.accent, 0.16f);

    // The focused window says so in its title bar. Without this every panel in a
    // dockspace looks equally active and "where does my typing go" is a guess.
    c[ImGuiCol_TitleBg]               = p.background;
    c[ImGuiCol_TitleBgActive]         = Mix(p.surface, p.accent, dark ? 0.18f : 0.12f);
    c[ImGuiCol_TitleBgCollapsed]      = p.background;
    c[ImGuiCol_MenuBarBg]             = p.background;

    // Scrollbars: the ImGui defaults are a bright, permanently visible slab.
    // Here the track is invisible and the grab is a low-contrast neutral that
    // only firms up on hover.
    c[ImGuiCol_ScrollbarBg]           = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab]         = WithAlpha(p.textMuted, 0.28f);
    c[ImGuiCol_ScrollbarGrabHovered]  = WithAlpha(p.textMuted, 0.48f);
    c[ImGuiCol_ScrollbarGrabActive]   = WithAlpha(p.textMuted, 0.68f);

    // Accent appears here and essentially nowhere else.
    c[ImGuiCol_CheckMark]             = p.accent;
    c[ImGuiCol_SliderGrab]            = p.accent;
    c[ImGuiCol_SliderGrabActive]      = Mix(p.accent, lift, 0.15f);

    // Buttons are neutral surfaces, not accent-coloured. If every button were
    // blue, nothing would stand out - and a green "approve" button would then
    // compete with green diff rows for meaning.
    // Default buttons stay quiet and gain an accent tint only on hover, so the
    // eye is drawn to what it is about to press rather than to every button at
    // once. Semantic buttons (apply, discard) override these locally.
    c[ImGuiCol_Button]                = WithAlpha(p.surfaceRaised, dark ? 0.90f : 1.00f);
    c[ImGuiCol_ButtonHovered]         = Mix(p.surfaceRaised, p.accent, dark ? 0.28f : 0.18f);
    c[ImGuiCol_ButtonActive]          = Mix(p.surfaceRaised, p.accent, dark ? 0.44f : 0.30f);

    // Selection is a solid accent pill, not a translucent wash. A wash over an
    // arbitrary background is never quite the same colour twice and always looks
    // uncertain; a filled row states plainly that this is the selected thing.
    // Hover stays faint, because hover is a hint and selection is a fact.
    c[ImGuiCol_Header]                = WithAlpha(p.accent, dark ? 0.90f : 0.85f);
    c[ImGuiCol_HeaderHovered]         = WithAlpha(p.accent, dark ? 0.18f : 0.14f);
    c[ImGuiCol_HeaderActive]          = WithAlpha(p.accent, dark ? 1.00f : 0.95f);

    c[ImGuiCol_Separator]             = WithAlpha(p.border, dark ? 0.55f : 0.70f);
    c[ImGuiCol_SeparatorHovered]      = WithAlpha(p.accent, 0.60f);
    c[ImGuiCol_SeparatorActive]       = p.accent;

    c[ImGuiCol_ResizeGrip]            = WithAlpha(p.textMuted, 0.20f);
    c[ImGuiCol_ResizeGripHovered]     = WithAlpha(p.accent, 0.55f);
    c[ImGuiCol_ResizeGripActive]      = WithAlpha(p.accent, 0.80f);

    c[ImGuiCol_Tab]                    = ImVec4(0, 0, 0, 0);   // unselected tabs are just labels
    c[ImGuiCol_TabHovered]            = Mix(p.surfaceRaised, p.accent, 0.22f);
    // The tab colour enums were renamed in ImGui 1.91 (TabActive ->
    // TabSelected, TabUnfocused* -> TabDimmed*, plus the new overline). Both
    // spellings are handled so this file builds against either vintage of the
    // docking branch.
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19100
    c[ImGuiCol_TabSelected]           = p.surface;   // the selected tab IS the panel below it
    c[ImGuiCol_TabSelectedOverline]   = p.accent;   // the accent as a 1px underline
    c[ImGuiCol_TabDimmed]             = p.background;
    c[ImGuiCol_TabDimmedSelected]     = Mix(p.background, p.surface, 0.5f);
    c[ImGuiCol_TabDimmedSelectedOverline] = WithAlpha(p.accent, 0.35f);
#else
    c[ImGuiCol_TabActive]             = p.surface;
    c[ImGuiCol_TabUnfocused]          = p.background;
    c[ImGuiCol_TabUnfocusedActive]    = Mix(p.background, p.surface, 0.5f);
#endif

#ifdef IMGUI_HAS_DOCK
    c[ImGuiCol_DockingPreview]        = WithAlpha(p.accent, 0.45f);
    c[ImGuiCol_DockingEmptyBg]        = p.background;   // the ground, darker than any panel
#endif

    c[ImGuiCol_PlotLines]             = p.textMuted;
    c[ImGuiCol_PlotLinesHovered]      = p.accent;
    c[ImGuiCol_PlotHistogram]         = p.accent;
    c[ImGuiCol_PlotHistogramHovered]  = Mix(p.accent, lift, 0.20f);

    c[ImGuiCol_TableHeaderBg]         = p.surfaceRaised;
    c[ImGuiCol_TableBorderStrong]     = p.border;
    c[ImGuiCol_TableBorderLight]      = WithAlpha(p.border, 0.55f);
    c[ImGuiCol_TableRowBg]            = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt]         = WithAlpha(lift, dark ? 0.020f : 0.025f);

    c[ImGuiCol_TextSelectedBg]        = WithAlpha(p.accent, 0.35f);
    c[ImGuiCol_DragDropTarget]        = p.warn;
    // Renamed from ImGuiCol_NavHighlight in ImGui 1.91.4.
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19140
    c[ImGuiCol_NavCursor]             = p.accent;
#else
    c[ImGuiCol_NavHighlight]          = p.accent;
#endif
    c[ImGuiCol_NavWindowingHighlight] = WithAlpha(p.accent, 0.70f);
    c[ImGuiCol_NavWindowingDimBg]     = ImVec4(0, 0, 0, 0.45f);
    c[ImGuiCol_ModalWindowDimBg]      = ImVec4(0, 0, 0, dark ? 0.55f : 0.35f);
}

void ApplyViewportStyleFixup(ImGuiStyle& style) {
    style.WindowRounding = 0.0f;
    style.Colors[ImGuiCol_WindowBg].w = 1.0f;
}

void LoadCairnFonts(ImGuiIO& io) {
    ImFontAtlas* atlas = io.Fonts;

    // Order matters: the first font added becomes ImGui's default font, so the
    // proportional UI face goes in first.
    g_fonts.ui = TryLoadFont(atlas, {"segoeui.ttf", "SegoeUI.ttf", "tahoma.ttf", "arial.ttf"},
                             16.0f, /*monospaced=*/false);

    g_fonts.caption = TryLoadFont(atlas, {"segoeui.ttf", "SegoeUI.ttf", "tahoma.ttf", "arial.ttf"},
                                13.0f, /*monospaced=*/false);

    // Cascadia Mono ships with modern Windows / Windows Terminal; Consolas is
    // the guaranteed fallback on anything since Vista. Lucida Console is the
    // last resort on stripped-down images.
    g_fonts.mono = TryLoadFont(atlas,
                               {"CascadiaMono.ttf", "CascadiaCode.ttf",
                                "consola.ttf", "lucon.ttf", "cour.ttf"},
                               14.0f, /*monospaced=*/true);

    // If nothing at all loaded we still need a font, otherwise the atlas build
    // produces an empty texture and every string renders as nothing.
    if (atlas->Fonts.Size == 0) {
        atlas->AddFontDefault();
    }
}

void PushMono() {
    ImFont* f = g_fonts.mono;
    if (f) {
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19200
        // 1.92 removed the single-argument PushFont. Passing 0.0f would mean
        // "keep the CURRENT size", which would render the 13px and 14px faces at
        // whatever size happens to be active - all three fonts would come out the
        // same size. LegacySize is the size handed to AddFontFromFileTTF(), so
        // this reproduces the pre-1.92 behaviour exactly.
        ImGui::PushFont(f, f->LegacySize);
#else
        ImGui::PushFont(f);
#endif
        g_fontPushStack.push_back(1);
    } else {
        g_fontPushStack.push_back(0);
    }
}

void PushUi() {
    ImFont* f = g_fonts.ui;
    if (f) {
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19200
        ImGui::PushFont(f, f->LegacySize);
#else
        ImGui::PushFont(f);
#endif
        g_fontPushStack.push_back(1);
    } else {
        g_fontPushStack.push_back(0);
    }
}

void PushSmall() {
    ImFont* f = g_fonts.caption;
    if (f) {
#if defined(IMGUI_VERSION_NUM) && IMGUI_VERSION_NUM >= 19200
        ImGui::PushFont(f, f->LegacySize);
#else
        ImGui::PushFont(f);
#endif
        g_fontPushStack.push_back(1);
    } else {
        g_fontPushStack.push_back(0);
    }
}

void PopFontIfPushed() {
    if (g_fontPushStack.empty()) return;
    const char pushed = g_fontPushStack.back();
    g_fontPushStack.pop_back();
    if (pushed) ImGui::PopFont();
}

}  // namespace redsquirrel::legacy
