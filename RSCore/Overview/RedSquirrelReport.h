#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphLayout.h"

namespace redsquirrel
{
	struct ReportSection
	{
		std::string heading;
		std::string text;           // Markdown, as written by a person or a model
		bool hasView = false;
		ExplainView view;           // drawn as an embedded SVG image, never a path to a file
	};

	struct Report
	{
		std::string title;
		std::string repository;
		std::string author;
		std::string createdAt;      // NowUtc() when empty
		std::vector<ReportSection> sections;
	};

	// One .rsreport.md file that opens anywhere Markdown does: front matter, the sections with their
	// pictures as data: images, and at the end an ```rs-report block with the views as JSON so
	// RedSquirrel, Claude or Copilot can read the figures back without parsing the prose.
	std::string ReportToMarkdown(const Report& report, const SvgColors& colors = {});
	// The ```rs-report block of a report file; null when there is none.
	Json ReportDataFromMarkdown(std::string_view markdown);
	std::string Base64(std::string_view bytes);
}
