// CairnStyle.h - theme, palette and fonts for the CAIRN panel.
//
// This module owns every visual decision. CairnPanel never sets a colour inline;
// it reads named ImGuiCol_ entries or the palette returned by CcaPalette().
// That separation is what makes the theme swappable and what lets the panel be
// dropped into a host application that has its own style: the host can simply
// not call ApplyCairnStyle() and the panel still draws correctly, just in the
// host's colours.
#pragma once

#include "imgui.h"

namespace redsquirrel::legacy {

enum class Theme {
    Dark,       // Cairn Dark  - the default: cool blue-grey, azure accent
    Light,      // Cairn Paper - warm paper white for bright rooms
    Midnight,   // deeper ground, higher separation; for a dim room or OLED
    Ember,      // warm dark, copper accent; the same structure, different mood
    Contrast,   // near-black ground, maximum separation, no low-alpha fills
};

inline constexpr int kThemeCount = 5;

// Display names, in enum order. Used by the View > Theme menu; kept here so a
// new theme is one enum entry, one palette function and one string, never a
// switch statement scattered across the panel code.
const char* ThemeName(Theme theme);

// Whether a theme's ground is darker than its text. Everything that derives a
// hover or active state needs this, and asking "is it Dark?" stopped being the
// same question the moment there was more than one dark theme.
bool IsDarkTheme(Theme theme);

// A small, deliberately named palette. Every ImGuiCol_ is derived from these
// nine roles, which is what keeps the UI coherent: if a colour is not one of
// these roles, it does not belong on screen.
//
// Neutrals carry a slight hue bias (cool blue-grey in dark, warm paper-grey in
// light) rather than being pure #808080 grey - pure grey reads as unconsidered
// and makes the accent look like it was pasted on.
struct Palette {
    ImVec4 background;      // window / dockspace ground
    ImVec4 surface;         // panels, child regions, input fields
    ImVec4 surfaceRaised;   // headers, hovered rows, popups, active tabs
    ImVec4 border;          // 1px hairlines and separators
    ImVec4 text;            // primary body text
    ImVec4 textMuted;       // captions, metadata, disabled text
    ImVec4 accent;          // ONE accent: selection, focus, active tab. Sparingly.
    ImVec4 add;             // semantic: diff additions, healthy status
    ImVec4 remove;          // semantic: diff removals, errors
    ImVec4 warn;            // semantic: degraded / in-progress / needs attention
};

// Font handles owned by this module. Any of them may be null if the system font
// file was missing; every accessor below tolerates null by falling back to
// whatever ImGui considers the current font, so a machine without Cascadia Mono
// degrades in appearance and never crashes.
struct Fonts {
    ImFont* ui    = nullptr;  // Segoe UI ~16px - chrome, buttons, chat prose
    ImFont* caption = nullptr;  // Segoe UI ~13px - labels, captions, metadata
    ImFont* mono  = nullptr;  // Cascadia Mono / Consolas ~14px - code and data
};

// Derive the full ImGuiStyle from `theme`. Safe to call every frame (it is
// cheap and idempotent), but normally called once at startup and again when the
// user flips the theme toggle. Also stores the palette so Palette() is valid
// afterwards.
void ApplyCairnStyle(ImGuiStyle& style, Theme theme);

// Multi-viewport hosts need square, fully opaque windows: a rounded translucent
// window looks fine docked but reads as a floating tooltip once it becomes a
// real OS window. This is a property of the HOST, not of the theme, which is why
// it is a separate call - and it must be re-applied after every ApplyCairnStyle(),
// because that function owns WindowRounding and WindowBg.
void ApplyViewportStyleFixup(ImGuiStyle& style);

// Load fonts from the Windows system font directory. Call once, after the ImGui
// context exists and BEFORE the backend builds the font atlas (i.e. before the
// first NewFrame, or follow with a backend font-texture rebuild).
//
// Missing files are skipped, not fatal: LoadCairnFonts() always leaves io.Fonts
// with at least the built-in Proggy font, and leaves the corresponding Fonts
// member null so callers know to fall back.
void LoadCairnFonts(ImGuiIO& io);

// Accessors. Both return valid data even if ApplyCairnStyle/LoadCairnFonts were
// never called - the palette defaults to the dark theme's values at static-init
// time, so no panel can reference an uninitialised colour.
const Palette& CcaPalette();
const Fonts&   CcaFonts();
Theme          CurrentTheme();

// Convenience push/pop that tolerate a null font pointer. Using these instead of
// ImGui::PushFont() directly means a missing system font never causes an
// unbalanced push/pop pair.
void PushMono();
void PushUi();
void PushSmall();
void PopFontIfPushed();  // pops only if the matching Push* actually pushed

// Spacing scale. Hard-coded pixel values scattered through panel code are how a
// layout drifts; everything spatial in CairnPanel comes from these.
struct Metrics {
    static constexpr float kSpaceXs = 4.0f;
    static constexpr float kSpaceSm = 8.0f;
    static constexpr float kSpaceMd = 12.0f;
    static constexpr float kSpaceLg = 18.0f;
    static constexpr float kSpaceXl = 28.0f;
    static constexpr float kRounding = 5.0f;   // modest: not zero, not bubble
    static constexpr float kRowHeight = 22.0f;
};

// Blend helper used for low-alpha row fills (diff backgrounds, hovered rows).
// Exposed because the diff viewer needs the exact same tint logic the theme
// uses, and duplicating it there would let the two drift apart.
ImU32 TintU32(const ImVec4& colour, float alpha);

}  // namespace redsquirrel::legacy
