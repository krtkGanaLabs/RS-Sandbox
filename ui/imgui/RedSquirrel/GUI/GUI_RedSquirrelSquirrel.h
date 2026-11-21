#pragma once

#include "imgui.h"
#include "RedSquirrelSquirrelMotion.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The crisp look's squirrel: the mark itself, in one colour, drawn from its curves every frame (no picture), so the
	// app icon, the rail badge, the heads beside steps and the large figure are one drawing. The motion comes from
	// RedSquirrelSquirrelMotion.h; this only draws. The figure fills the square [topLeft, topLeft + size].
	// sinceState: the seconds since the state began (the hop of Done, the settling of the held poses); a large number
	// when it is not known shows the state as arrived. With reduced motion the figure holds each state's pose.
	void DrawSquirrel(ImDrawList* drawList, ImVec2 topLeft, float size, squirrel::State state, const RedSquirrelTheme& theme, double timeSeconds,
		float sinceState);
}
