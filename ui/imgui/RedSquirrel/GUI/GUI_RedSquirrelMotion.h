#pragma once

#include "RedSquirrelTheme.h"
#include "imgui.h"

// Motion that the shared widgets ask for, so every page gets it without being edited. It only ever changes what is
// drawn (a veil, a height, a radius): sizes, positions, ids and what can be clicked are final from the first frame.
// Off in the classic look, with reduce_motion = true, with motion = off and with motion_fast = 0: then every call
// returns its end value at once, and a frame is the same as without this file.
namespace redsquirrel::motion
{
	bool On(const RedSquirrelTheme& theme);

	// How far `key` has appeared: 0 on the first frame it is asked for, 1 after `seconds`, eased. It starts again when
	// the key was not asked for during a quarter of a second (the page was left and opened again). Staggered: keys that
	// start in the same frame start 30 ms apart, in the order they ask.
	float Appear(const RedSquirrelTheme& theme, ImGuiID key, float seconds, bool staggered = false);
}
