#pragma once

#include <set>
#include <string>
#include <vector>

namespace redsquirrel
{
	// The parts of a Copy to agent packet, for the Agent card's switches: the text before the first "## " heading is the Header, every
	// "## " section is one part (a heading inside a code fence is not one). The parts joined are the packet body exactly, so with nothing
	// switched off the packet text is unchanged, "Content id:" line included. Pure; no model, no IO.
	struct AgentPart
	{
		std::string id;      // stable: the heading in lower case with "_" between words ("answer_format"); "header" for the lead text
		std::string title;   // what the switch says: "Answer format"; a leading "C1 " (a numbered card) is cut
		std::string text;    // the part as it stands in the packet, heading line included
	};

	struct AgentPacketParts
	{
		std::vector<AgentPart> parts;
		std::string tail;    // "\n\nContent id: <id>\n" when the packet has one, else empty
		std::size_t Size() const;   // the characters of every part together
	};

	AgentPacketParts SplitAgentPacket(const std::string& markdown);
	// The packet without the parts named in `off`. Nothing off: the original text. Something off: no "Content id:" line (the id names the
	// whole packet, which this is not) and a last line "Left out on purpose by the sender: ...".
	std::string ComposeAgentPacket(const AgentPacketParts& split, const std::set<std::string>& off);
	// The characters of the parts that are not in `off`.
	std::size_t AgentPacketKeptSize(const AgentPacketParts& split, const std::set<std::string>& off);
}
