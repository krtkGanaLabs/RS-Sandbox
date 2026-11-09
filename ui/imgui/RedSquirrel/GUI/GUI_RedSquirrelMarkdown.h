#pragma once

#include <functional>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelHtmlBlocks.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Draws parsed Markdown into `width` pixels. `codeFont` may be null (the current font is used).
	void DrawMarkdown(const RedSquirrelTheme& theme, const std::vector<MarkdownBlock>& blocks, float width, ImFont* codeFont);

	// An rs-html page's cards on a 12-column grid: wide takes the row, half 6 columns, small 4; cards in a row line up at
	// the top and the next row starts under the tallest. Each card is framed in its tone and drawn like Markdown inside.
	void DrawHtmlCards(const RedSquirrelTheme& theme, const std::vector<HtmlCard>& cards, float width, ImFont* codeFont);

	// What a click on an `inline code` name does (open it in the side panel). Empty: names are plain text. UI thread only.
	void SetInlineCodeAction(std::function<void(const std::string&)> action);
	// What a click on a [link](target) does (open a page or a file). Empty: the address is copied. UI thread only.
	void SetLinkAction(std::function<void(const std::string&)> action);
	// Draws a picture line (![alt](path)) as a picture card; false falls back to a plain chip with the name.
	using ImageDrawer = std::function<bool(const RedSquirrelTheme& theme, const std::string& path, const std::string& alt, float width)>;
	void SetImageDrawer(ImageDrawer drawer);

	// Swaps the action while it lives, e.g. the side panel moves forward in its tab instead of opening another.
	class ScopedInlineCodeAction
	{
	public:
		explicit ScopedInlineCodeAction(std::function<void(const std::string&)> action);
		~ScopedInlineCodeAction();
		ScopedInlineCodeAction(const ScopedInlineCodeAction&) = delete;
		ScopedInlineCodeAction& operator=(const ScopedInlineCodeAction&) = delete;

	private:
		std::function<void(const std::string&)> previous;
	};
}
