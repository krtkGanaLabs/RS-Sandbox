#pragma once

#include "imgui.h"

namespace redsquirrel
{
	struct RedSquirrelFonts
	{
		ImFont* body = nullptr;      // Inter + Font Awesome icons merged in
		ImFont* bold = nullptr;      // Inter Bold + icons
		ImFont* mono = nullptr;      // system monospace font, falls back to body
	};

	// Loads the compiled-in fonts into the atlas. Call once, before the first frame.
	RedSquirrelFonts LoadRedSquirrelFonts(ImGuiIO& io, float bodyPixels, float monoPixels);
}
