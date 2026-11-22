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

	// True while the person types or scrolls (keys went into a text field within the last half second, the wheel
	// turned within the last third of a second, or the mouse drags): nothing starts to move then, and hover colours
	// switch at once. Ask it once a frame or more; it notes the keys and the wheel itself.
	bool Quiet();

	// How much of a veil there is at its start, 0 to 1 (motion_strength): the arrivals are a hint, not a curtain.
	float Strength(const RedSquirrelTheme& theme);

	// How far `key` has appeared: 0 on the first frame it is asked for, 1 after `seconds`, eased. It starts again when
	// the key was not asked for during a quarter of a second (the page was left and opened again). Staggered: keys that
	// start in the same frame start 30 ms apart, in the order they ask.
	float Appear(const RedSquirrelTheme& theme, ImGuiID key, float seconds, bool staggered = false);

	// Section cards say when they are open, so a veil drawn inside one can take the card's colour instead of the ground's.
	void EnterCard();
	void LeaveCard();
	bool InCard();

	// The content under a row of tabs arrives when another tab is chosen: a veil from `top` down to the end of the
	// current window's visible part, on the foreground list, gone after motion_slow. `key` names the tab row and
	// `chosen` the tab in front.
	void TabArrives(const RedSquirrelTheme& theme, ImGuiID key, int chosen, float top);

	// Both once a frame, after every window was drawn.
	// The page arrives after a change of place: a veil in the ground colour over pageMin..pageMax, on the foreground
	// list, gone after motion_slow. `place` names the place in front.
	void PageArrives(const RedSquirrelTheme& theme, const char* place, ImVec2 pageMin, ImVec2 pageMax);
	// Every open popup (menus and combo lists too) gets a soft shadow in the crisp look, and its content arrives over
	// motion_fast. Drawn on the popup's own list: no call at the places that open popups.
	void PopupsArrive(const RedSquirrelTheme& theme);
}
