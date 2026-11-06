// Small animation layer for an immediate-mode UI.
//
// ImGui redraws everything every frame and keeps no per-widget state, so there
// is nowhere for "this button is 40% through its hover fade" to live. This file
// is that place: a keyed store of scalar values that ease towards a target, one
// step per frame, driven by real delta time.
//
// The rules it follows, because motion in a tool is easy to get wrong:
//
//   * Motion explains, it does not decorate. Every animation here answers a
//     question the user would otherwise have to work out: did that arrive, did
//     that change, is something still running.
//   * Nothing blocks. Every value is readable on the first frame; an animation
//     only affects how it LOOKS getting there, never whether the frame draws.
//   * Short. 120-220ms. Long enough to be seen, short enough that a user
//     repeating an action never waits for the animation to finish.
//   * Interruptible. Targets can change mid-flight; the value continues from
//     where it is rather than snapping back to the start.
#pragma once

#include "imgui.h"

namespace redsquirrel::legacy::motion {

// Call once per frame, before any panel draws.
void NewFrame();

// Ease `id`'s stored value towards `target`. `speed` is roughly "fraction of
// the remaining distance per 60fps frame", so 0.20 is a soft ~200ms settle and
// 0.45 is a quick ~90ms one. Frame-rate independent.
float Approach(ImGuiID id, float target, float speed = 0.22f);

// Same, for colours. Eases each channel; alpha included.
ImVec4 ApproachColor(ImGuiID id, const ImVec4& target, float speed = 0.22f);

// A one-shot 1 -> 0 ramp, restarted whenever `token` changes. Use it to draw
// attention to something that just arrived: multiply an accent alpha by it.
// Returns 0 when nothing has happened, so the caller can skip drawing entirely.
float Pulse(ImGuiID id, unsigned long long token, float seconds = 1.4f);

// Ease-out cubic. Decelerating: fast at the start, gentle at the end, which is
// what reads as "settling into place" rather than "sliding to a stop".
inline float EaseOut(float t) {
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

// True while `id` is still visibly moving. Lets a caller skip work - or avoid
// asserting that a layout has settled - while a transition is running.
bool InFlight(ImGuiID id, float epsilon = 0.004f);

}  // namespace redsquirrel::legacy::motion
