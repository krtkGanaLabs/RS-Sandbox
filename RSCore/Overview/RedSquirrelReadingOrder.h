#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace redsquirrel
{
	// The order the Atlas is read in. The walkthrough, the module map and the Next / Previous links of every page take
	// their order from here, so they cannot disagree.

	// One thing to be put in reading order: a part, a file, a function.
	struct ReadingNode
	{
		std::string name;
		bool entryPoint = false;   // main(), a program, a part or file that holds one
		int depth = -1;            // steps from an entry point along calls or includes; -1 when none reaches it
		int leanedOn = 0;          // how many callers, or files that include it
		int size = 0;              // functions, lines or files: what there is to read
	};

	// The one order: entry points first, then by depth from them (nearest first, the unreached last), then what is leaned on
	// most, then the biggest. Equal nodes keep the order they were given in (give them by name for a stable result).
	// Returns indexes into nodes.
	std::vector<std::size_t> ReadingOrder(const std::vector<ReadingNode>& nodes);

	// Breadth first from the entry nodes along edges (from, to): each node's steps from the nearest entry, -1 when none reaches it.
	std::vector<int> DepthsFrom(std::size_t count, const std::vector<std::pair<std::size_t, std::size_t>>& edges, const std::vector<std::size_t>& entries);

	// main, wmain, WinMain or wWinMain, by their last name part.
	bool IsEntryPointName(const std::string& name);

	// A part the tour may visit. main: a library or program; tests, tooling and the root folder are not main.
	struct TourCandidate
	{
		std::string name;
		bool main = false;
	};

	// Whether a part belongs to the first tour: not the root ("." or empty), not tests, not tooling. roleOrMeta is the
	// part's role word or its card's meta line ("40 files . tests").
	bool TourMain(const std::string& label, const std::string& roleOrMeta);

	// The parts the tour visits, as indexes into candidates and in their order: the main parts first, at most `most`; tests,
	// tooling and the root only when fewer than three main parts exist. Never empty when there is a candidate.
	std::vector<std::size_t> SelectTourSteps(const std::vector<TourCandidate>& candidates, std::size_t most = 12);

	// The neighbours of one item in an ordered list: the index before and after, or `names.size()` for none.
	struct ReadingNeighbours
	{
		std::size_t previous = 0;
		std::size_t next = 0;
	};
	ReadingNeighbours NeighboursOf(const std::vector<std::string>& names, const std::string& name);
}
