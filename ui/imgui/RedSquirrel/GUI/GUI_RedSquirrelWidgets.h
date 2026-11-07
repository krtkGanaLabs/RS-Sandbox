#pragma once

#include "GUI_RedSquirrelThemeRuntime.h"

namespace redsquirrel
{
	enum class StatusState { Unchecked, Checking, Ready, Failed };

	// Small round status light. Ready glows softly; Checking breathes.
	void StatusDot(const RedSquirrelTheme& theme, StatusState state, const char* tooltip);

	// Icon-only button (Font Awesome glyph). The tooltip names what it does.
	bool IconButton(const char* id, const char* icon, const char* tooltip);

	// Rounded gradient pill with text; breathes while `busy`.
	void Pill(const RedSquirrelTheme& theme, const PillColors& colors, const char* text, bool busy = false);

	// Rounded gradient card around whatever is drawn between the two calls. Cards do not nest.
	void BeginCard(const RedSquirrelTheme& theme);
	void EndCard(const RedSquirrelTheme& theme);
	float CardInnerWidth();   // usable width inside the open card
}
