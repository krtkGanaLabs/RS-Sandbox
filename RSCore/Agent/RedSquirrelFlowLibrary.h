#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	enum class FlowOrigin { BuiltIn, Team, Personal };

	struct FlowEntry
	{
		std::string name;          // what the flow picker shows
		std::string description;
		FlowOrigin origin = FlowOrigin::BuiltIn;
		std::filesystem::path file;   // empty for a built-in flow
	};

	// The flows the chat can run: the built-in Ask and Build, the team's flows from the repository
	// (.redsquirrel/flows) and the person's own (their data folder). A file wins over a built-in
	// flow of the same name, and a personal one over a team one, so both can be changed without code.
	class FlowLibrary
	{
	public:
		FlowLibrary(const FlowRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder);

		std::vector<FlowEntry> List() const;   // reads the folders each time, so new files show at once
		// A fresh copy to run; empty for an unknown name. Warnings tell what a file got wrong.
		std::unique_ptr<FlowGraph> Load(const std::string& name, std::vector<std::string>* warnings = nullptr) const;

	private:
		const FlowRegistry& registry;
		std::filesystem::path teamFolder;
		std::filesystem::path personalFolder;
	};
}
