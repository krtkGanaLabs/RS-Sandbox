#pragma once

#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// One column of a sequence diagram: a class, or the free functions of a module, or a thread a call hands over to.
	struct SequenceLane
	{
		std::string name;
		bool thread = false;
	};

	// A call in the order the code makes it.
	struct SequenceMessage
	{
		int from = 0;            // lane indexes
		int to = 0;
		std::string target;      // the qualified name called
		std::string how;         // may run, hands over, wakes, calls back, or empty for a plain call
		std::string relPath;     // where the call is written
		int line = 0;
		int depth = 1;           // 1 is a call of the function itself
		bool expanded = false;   // its own calls follow
	};

	struct Sequence
	{
		std::vector<SequenceLane> lanes;
		std::vector<SequenceMessage> messages;
		bool cut = false;
		std::string error;
	};

	// What a function does, in order: its calls by source line, then theirs, up to depth steps. A function already
	// shown is not opened again, so recursion and shared helpers stay readable.
	Sequence BuildSequence(Database& database, const std::string& repositoryId, const std::string& function, int depth,
		double minConfidence, int maxMessages = 60);

	std::string SequenceToMermaid(const Sequence& sequence);
	Json SequenceToJson(const Sequence& sequence);
	Sequence SequenceFromJson(const Json& json);
}
