#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// What `rs flows lint` checks in a flow, so a preset handed to testers never fails in front of them:
	//  - every node type is known (no placeholder, nothing the loader skipped) and the graph has no problems;
	//  - typed values: every value a step reads ({{name}} in a setting, or a setting that names a value) is written by a
	//    step before it or is a run input, and a step made from the catalog reads a kind it accepts;
	//  - a step that posts or changes something (a pull request comment, a tool that changes the repository, a process on
	//    the machine, a sub-flow that does one of these) has an Approval before it on every path from Start. Paths count:
	//    an Approval in one Parallel branch does not cover the other branches or the steps after the Join (at run time the
	//    approval is one value of the run, so this check is what keeps such a flow out);
	//  - a sub-flow exists, does not wait for a person and does not run itself;
	//  - steps that need a model are listed, and the flow passes an offline dry run: it finishes, with those skipped.
	struct LintOptions
	{
		std::set<std::string> runInputs = { "question", "branch", "base", "feedback" };
		bool dryRun = true;
		const FlowCatalog* catalog = nullptr;   // empty: the default one
		// Sub-flows by name, so a Subflow step is checked for what its flow does; without it a Subflow is a warning.
		std::function<std::unique_ptr<FlowGraph>(const std::string& name)> loadFlow;
	};

	struct LintReport
	{
		std::string flow;
		std::filesystem::path file;
		std::vector<std::string> errors;
		std::vector<std::string> warnings;
		std::vector<std::string> needsModel;   // the steps an offline run skips
		bool offline = true;                   // no step needs a model
		bool dryRunClean = false;
		std::string dryRunMessage;
		bool skipped = false;                  // a "future" flow: listed, not linted or dry-run (it waits for missing steps)

		bool Clean() const { return errors.empty(); }
		std::string Text() const;   // one block: the flow, then a line per error, warning and model step
	};

	LintReport LintFlow(const FlowGraph& flow, const std::vector<std::string>& loadWarnings = {}, const LintOptions& options = {});
	// Loads and lints a flow file (.xml); a flow of stage "future" is only listed (skipped).
	LintReport LintFlowFile(const FlowRegistry& registry, const std::filesystem::path& file, const LintOptions& options = {});

	// The values a step reads and the ones it writes (names; a written "packet" also covers "packet.card.story").
	std::vector<std::string> ValuesRead(const FlowNode& node);
	std::vector<std::string> ValuesWritten(const FlowNode& node);

	// True for a step that sends or changes something outside the run: it posts (FlowNode::Posts), starts a program or a
	// process on the machine, or is a Tool or Command step with a command that changes the repository or decides.
	bool ChangesOrPosts(const FlowNode& node);

	// ---- Importing ------------------------------------------------------------------------------------------------------
	// A flow from a file: .xml (a flow file), .txt (the one-line format; "# name:", "# section:", "# tags:" and
	// "# description:" lines name it) or .json ({ "name", "section", "description", "tags", "dsl" } or { "flows": [...] }).
	struct ImportedFlow
	{
		std::unique_ptr<FlowGraph> flow;
		std::vector<std::string> problems;
		std::string id;    // from the JSON "id" or the file name
	};
	std::vector<ImportedFlow> ImportFlowFile(const FlowRegistry& registry, const std::filesystem::path& file, std::string& error);
	// The flows of a JSON text (one flow object, or { "flows": [ ... ] }).
	std::vector<ImportedFlow> ImportFlowJson(const FlowRegistry& registry, const std::string& text, std::string& error);
}
