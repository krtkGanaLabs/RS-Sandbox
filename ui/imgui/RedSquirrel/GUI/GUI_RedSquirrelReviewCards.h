#pragma once

#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelDiffModel.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct PlanView
	{
		struct Function { std::string name; std::string relPath; std::string why; };
		struct Step { std::string goal; std::vector<std::string> files; };

		std::string title;
		std::vector<std::string> concepts;
		std::vector<Function> functions;
		std::vector<Step> steps;
		std::vector<std::string> risks;
	};

	PlanView PlanFromJson(const Json& plan);

	// From get_proposal: coloured hunks when the core kept the original text, else the unified text.
	std::vector<DiffFile> DiffFilesFromProposal(const Json& proposal);

	// From the approval interrupt: unified text only, shown until the coloured diff arrives.
	DiffFile DiffFileFromInterrupt(const std::string& relPath, const Json& diff);

	void DrawPlanCard(const RedSquirrelTheme& theme, const PlanView& plan);

	// `codeFont` may be null (the current font is used). Long diffs scroll inside `maxRows` rows.
	void DrawDiffFile(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, int maxRows = 18);
}
