#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelGraphLayout.h"

namespace redsquirrel
{
	// One box of a function's flowchart, from its syntax alone: no model, exact.
	struct FlowStep
	{
		std::string id;
		std::string kind;   // start, step, decision, loop, return, jump, end
		std::string text;   // the code it stands for, first line
		int line = 0;       // in the file
		int column = 0;     // 0 is the main path; branches step to the right
		int row = 0;        // top to bottom, in reading order
	};

	struct FlowLink
	{
		std::string from;
		std::string to;
		std::string label;  // yes, no, each, done, repeat, case 3, throws
		bool back = false;  // a loop's way back
	};

	struct FunctionFlow
	{
		std::vector<FlowStep> steps;
		std::vector<FlowLink> links;
		bool cut = false;   // the function has more boxes than are drawn
	};

	// The flowchart of the first function in code (a definition as written; firstLine is its line in the file).
	// Runs of plain statements share a box; if, loops, switch, try, return, break and continue get their own.
	FunctionFlow BuildFunctionFlow(std::string_view code, int firstLine, int maxSteps = 120);

	// Returns that say the same thing ("return nullptr;" after each failed check) become one box to the right, so the
	// main path reads straight down and the ways out read as one. Its text says in how many places.
	void JoinRepeatedReturns(FunctionFlow& flow);

	// The flowchart placed for the graph canvas: rows downwards, branches to the right, loops dashed back.
	GraphFigure FigureOfFlow(const FunctionFlow& flow);
}
