#pragma once

#include "imgui.h"

namespace redsquirrel
{
	struct RedSquirrelFonts
	{
		ImFont* body = nullptr;      // Roboto + Font Awesome icons merged in, as in APACE
		ImFont* bold = nullptr;      // same as body until a bold weight is added
		ImFont* mono = nullptr;      // system monospace font, falls back to body
	};

	// Loads the compiled-in fonts into the atlas. Call once, before the first frame.
	RedSquirrelFonts LoadRedSquirrelFonts(ImGuiIO& io, float bodyPixels, float monoPixels);
}
