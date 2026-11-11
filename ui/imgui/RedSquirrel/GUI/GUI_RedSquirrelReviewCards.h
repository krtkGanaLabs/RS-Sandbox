#pragma once

#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelDiffModel.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelGraphLayout.h"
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
		GraphFigure figure;     // the functions the change touches and their calls
		GraphView figureView;
	};

	PlanView PlanFromJson(const Json& plan);

	// The plan figure from the core: nodes {id, label, rel_path, kind} and edges {from, to}; laid out here.
	GraphFigure FigureFromJson(const Json& figure);

	// From get_proposal: coloured hunks when the core kept the original text, else the unified text.
	std::vector<DiffFile> DiffFilesFromProposal(const Json& proposal);

	// From the approval interrupt: unified text only, shown until the coloured diff arrives.
	DiffFile DiffFileFromInterrupt(const std::string& relPath, const Json& diff);

	void DrawPlanCard(const RedSquirrelTheme& theme, PlanView& plan);

	// A whole file as code: one line-number column, syntax colours, `highlightLine` tinted.
	// `scrollToLine` is consumed (set back to 0) once the view has scrolled there.
	// Lines picked in the code with the mouse: a click picks one, shift-click or a drag extends. 0 is none.
	struct CodeLines
	{
		int first = 0;
		int last = 0;
		bool Has() const { return first > 0; }
		bool Contains(int line) const { return first > 0 && line >= first && line <= last; }
	};

	// marks: a line's tone for a dot in the gutter (the code overlays' findings), when given.
	void DrawCodeRows(const RedSquirrelTheme& theme, const std::vector<DiffRow>& rows, ImFont* codeFont, ImVec2 size,
		int& scrollToLine, int highlightLine, CodeLines* picked = nullptr, const std::map<int, Token>* marks = nullptr);

	// A whole diff at `size`: unified with both line numbers, or side by side (old | new).
	void DrawDiffBody(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, ImVec2 size, bool sideBySide);

	// `codeFont` may be null (the current font is used). Long diffs scroll inside `maxRows` rows.
	void DrawDiffFile(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, int maxRows = 18);
}
