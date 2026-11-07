#pragma once

#include <vector>

#include "imgui.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Draws parsed Markdown into `width` pixels. `codeFont` may be null (the current font is used).
	void DrawMarkdown(const RedSquirrelTheme& theme, const std::vector<MarkdownBlock>& blocks, float width, ImFont* codeFont);
}
