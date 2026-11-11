#pragma once

// A flow pack from another design: flow and test files in its own XML layout (<APACE FileType="RedSquirrelFlow" or
// "RedSquirrelTest"><Flow Id Name Place/><Nodes><Node Id Type Position><Property Name Value/></Node></Nodes>
// <Links><Link out="0x80000003" node="3" in="0x00000004"/></Links>, pins counted from 0) and a cards.json of
// prompt cards (Header, Prompt, Footer, Context). It is mapped onto RedSquirrel's nodes and commands and each flow is
// classified:
//   ready   every step maps, it lints clean and passes an offline dry run
//   future  a step needs a command or node RedSquirrel does not have yet (tagged future:<what>); kept as a placeholder
//   reject  it breaks a rule: posts or changes something without an Approval before it, moves an axis outside a
//           simulation without one, or pushes
// The input is untrusted: it is only parsed, nothing in it runs.

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelPromptParts.h"

namespace redsquirrel
{
	struct PackFlow
	{
		std::string sourceId;              // "R02"
		std::string id;                    // "pack-r02-performance-review", the preset id
		std::string name;
		std::string section;               // "Flow pack: PR", "Flow pack: Integration", ...
		bool test = false;                 // a RedSquirrelTest file: kept as an integration suite
		std::string status;                // "ready", "future", "reject"
		std::vector<std::string> missing;  // commands and node kinds it waits for
		std::string reason;                // reject: the rule it breaks; future from lint: the first problem
		std::vector<std::string> notes;    // how steps were mapped
		std::unique_ptr<FlowGraph> flow;   // empty for a file that could not be read
	};

	// cards.json as prompt parts: Header -> header, Prompt (task.*) -> header, Footer -> footer, Context -> a card set.
	std::vector<PromptPart> PackCards(const std::string& cardsJson, std::vector<std::string>& notes);

	// One pack file mapped and classified. `cards` resolve an Agent's "hdr.R|task.x|ftr.y" into its instructions.
	PackFlow ImportPackFlow(const FlowRegistry& registry, const std::string& xml, const std::string& fileStem, const std::vector<PromptPart>& cards);

	// The status table: id, name, section, status, missing pieces, then which missing piece unblocks the most flows.
	std::string PackStatusMarkdown(const std::vector<PackFlow>& flows);

	// The pack's command names that RedSquirrel has under another name, or as a step that needs nothing.
	const std::map<std::string, std::string>& PackCommandAliases();
}
