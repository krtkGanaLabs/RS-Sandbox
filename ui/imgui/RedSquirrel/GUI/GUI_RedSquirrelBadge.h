#pragma once

#include "RedSquirrelTheme.h"
#include "imgui.h"

namespace redsquirrel
{
	// The rail badge's state: what the dot in its cut-out says.
	enum class BadgeState { Idle, Working, Waiting, Failed, Offline };

	// The rail badge: the drawn picture (Assets/Images/RedSquirrelBadge.svg, compiled in as PNGs at 32, 64 and 128 px,
	// the size picked by the framebuffer scale) and the state dot drawn in its cut-out in the theme's colour; working
	// adds a thin arc turning round the dot. False when the picture could not be made into a texture (draw your own).
	bool DrawRailBadge(ImDrawList* drawList, ImVec2 topLeft, float size, BadgeState state, const RedSquirrelTheme& theme, double timeSeconds);
}
