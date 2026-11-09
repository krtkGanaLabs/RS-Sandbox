#pragma once

#include <string>
#include <vector>

#include "RedSquirrelMarkdown.h"

namespace redsquirrel
{
	// One card of an rs-html page on the Atlas grid: its size, its tone (from the ok, warn, bad, accent and muted
	// classes) and its content as the same blocks Markdown is drawn from.
	struct HtmlCard
	{
		std::string size = "wide";   // wide (12 columns), half (6) or small (4)
		std::string tone;            // ok, warn, bad, accent, muted or empty
		bool plain = false;          // content outside any card: drawn without a frame
		std::vector<MarkdownBlock> blocks;
	};

	// The cards of a page that CleanHtml has already cleaned: headings, paragraphs, lists, tables, code, quotes,
	// pictures and the inline styles become Markdown blocks; links keep their rs: addresses as targets
	// (rs:page:<key> becomes <key>, rs:code:<name> becomes code:<name>).
	std::vector<HtmlCard> HtmlToCards(const std::string& cleanedHtml);
}
