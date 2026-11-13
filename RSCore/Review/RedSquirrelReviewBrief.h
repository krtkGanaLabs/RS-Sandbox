#pragma once

#include <string>

#include "RedSquirrelReview.h"

namespace redsquirrel
{
	struct BriefOptions
	{
		bool full = false;          // Small: checks, commits, functions and callers. Full: also every file's diff.
		bool askForPage = true;     // ask the agent for one Markdown page the Atlas opens as it is
	};

	// What "Copy for agent" puts on the clipboard for a review: the task, what RedSquirrel found without
	// a model, a Mermaid picture of the change, and, when asked, the page the agent should write back.
	// Any model or a colleague can read it; nothing in it is specific to one vendor.
	std::string ReviewBrief(const ReviewReport& report, const BriefOptions& options);

	// The review as a page: the offline review the PR panel shows, as Markdown for notes and export.
	std::string ReviewPage(const ReviewReport& report);

	// The section asked of the agent: plain Markdown with fixed headings and Mermaid diagrams, so the
	// answer reads well anywhere and the Atlas opens it as a page.
	// diagramAbove: the brief it follows carries a Mermaid diagram to start from; without one the request does not point at it.
	std::string PageRequest(const std::string& subject, bool diagramAbove = false);
	// One paragraph on the formatting the Atlas draws, for every request that asks a model or agent for a page.
	std::string AtlasFormattingGuide();

	// A Mermaid flowchart of the changed functions and who calls them.
	std::string ReviewMermaid(const ReviewReport& report, std::size_t maxFunctions = 6);
}
