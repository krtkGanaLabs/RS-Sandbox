#pragma once

#include <string>

#include "imgui.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct MarkdownEditorOptions
	{
		float height = 0.0f;   // the text's height; 0 grows with the text, from 6 to 30 lines
		std::string picture;   // the picture the Picture button puts in (the newest screenshot); empty: no Picture button
	};

	// A Markdown text box in a rounded card. Near the card's lower right corner a row of formatting buttons fades in on
	// hover: bold, italic, strike, highlight, colour, code, heading, lists, task, callout, link, picture and a preview.
	// The row has a strip of its own inside the card, so neither the text nor what follows the card sits under it.
	// True when the text changed.
	bool MarkdownEditor(const RedSquirrelTheme& theme, const char* id, std::string& text, const MarkdownEditorOptions& options = {});
}
