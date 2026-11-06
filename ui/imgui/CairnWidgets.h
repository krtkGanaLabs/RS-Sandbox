// Buttons drawn by us rather than by ImGui.
//
// ImGui::Button paints a rectangle from three ImGuiCol_ entries and swaps
// between them instantly. That is fine for a debug overlay and wrong for a tool
// people use all day: every button carries the same weight, nothing animates, and
// expressing "this is the action, that one is a way out" means pushing three
// style colours at every call site - which is how the hierarchy drifts.
//
// So the tier is the argument. A call site says what a button MEANS and this
// file decides what that looks like, which means the meaning is greppable and
// the appearance is in one place.
//
//   Primary      filled accent. The action a panel exists for. One per panel.
//   Neutral      the default: a raised surface, accent only on hover.
//   Ghost        transparent until hovered. Secondary actions, toolbars, rails.
//   Positive     applies a change. Semantic, not decorative.
//   Destructive  discards or deletes. Semantic.
//
// Behaviour matches ImGui::Button exactly - same id rules, same return value,
// same interaction with BeginDisabled, SameLine and ItemSpacing - so these are a
// drop-in replacement and nothing else in the panel has to change.
#pragma once

#include "imgui.h"

namespace redsquirrel::legacy::ui {

enum class Tier {
    Neutral,
    Primary,
    Ghost,
    Positive,
    Destructive,
};

bool Button(const char* label, Tier tier = Tier::Neutral, const ImVec2& size = ImVec2(0, 0));
bool SmallButton(const char* label, Tier tier = Tier::Ghost);

}  // namespace redsquirrel::legacy::ui
