#pragma once

#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelAtlasPage.h"

namespace redsquirrel
{
	// When an Atlas page or card has something to say, and what it says when the index knows little. Every threshold
	// lives here, so the pages, the exports and the tests agree.

	// A module with this many files or fewer is not a page of its own: its file is shown inside it.
	inline constexpr int kFoldIntoFileMostFiles = 1;
	// A function this short and called this little is "small": counted, not listed.
	inline constexpr int kSmallFunctionMostLines = 5;
	inline constexpr int kSmallFunctionMostCallers = 1;

	bool ModuleFoldsIntoFile(int fileCount);
	bool IsSmallFunction(int lines, int callers);

	// A card with no rows (and nothing left out) is not shown; its note, when it has one, becomes a quiet line.
	bool SectionHasContent(const AtlasSection& section);

	// True when a sentence only repeats the name it describes ("Path str" for path_str) or is empty.
	bool SentenceRepeatsName(const std::string& sentence, const std::string& name);

	// What the index knows about one thing, as facts. Nothing here is written by a model.
	struct AtlasHonestFacts
	{
		int classes = 0;
		int functions = 0;
		int lines = 0;
		std::vector<std::string> callers;   // names, the most important first
		std::string changedSubject;         // the last commit that touched it; empty without git
		std::string changedWhen;            // "3 days ago"
	};

	// "3 functions, called from `A` and `B`; changed last in "fix: x", 2 days ago." Empty when no fact is known.
	std::string HonestLine(const AtlasHonestFacts& facts);

	// "2 files, 1 class": the counts that are not zero, in the order given; empty when all are zero.
	// Each entry is { count, { one, many } }.
	std::string CountsLine(const std::vector<std::pair<int, std::pair<const char*, const char*>>>& counts);

	// A page of a module, file, class, function or field after it is read: empty cards are taken out and their notes
	// kept in page.quiet, and a page whose sentences all say nothing gets the honest line instead.
	void TidyPage(AtlasPage& page, const AtlasHonestFacts& facts);
}
