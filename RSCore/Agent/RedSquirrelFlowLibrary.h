#pragma once

#include <filesystem>
#include <functional>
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
		std::string section;          // the picker's section; a team or personal file without one goes under its origin
		std::filesystem::path file;   // empty for a built-in flow
		bool needsModel = true;       // an agent step: runs only when connected; without one it runs offline too
	};

	class FlowLibrary;

	// What keeps a flow from running as meant: the graph's own problems (dead ends, steps no run reaches, settings),
	// sub-flows that do not exist, run themselves or wait for a person, and steps that change the repository with no
	// approval before them on some path from Start. `changes` tells whether a tool changes the repository.
	std::vector<std::string> CheckFlow(const FlowGraph& flow, const FlowLibrary& library, const std::function<bool(const std::string& tool)>& changes);

	// True when a step of the flow asks a model (an agent or a prompt step); such a flow cannot run offline.
	bool FlowNeedsModel(const FlowGraph& flow);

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
		// Saves the flow as <name>.xml in the person's own folder (Personal) or the repository's (Team, to
		// commit). Returns the problem, empty when it was saved; savedTo gets the file.
		std::string Save(const FlowGraph& flow, FlowOrigin where, std::filesystem::path* savedTo = nullptr) const;
		// Save in two halves, for a caller that must not write on its own thread: PlanSave only reads the flow (no IO) and
		// builds the file text; WriteSave does the IO (any thread but the UI thread) and returns the problem, empty when saved.
		struct SavePlan
		{
			std::string problem;   // not empty: nothing to write
			std::filesystem::path file;
			std::string xml;
		};
		SavePlan PlanSave(const FlowGraph& flow, FlowOrigin where) const;
		static std::string WriteSave(const SavePlan& plan);
		const FlowRegistry& Registry() const { return registry; }

	private:
		const FlowRegistry& registry;
		std::filesystem::path teamFolder;
		std::filesystem::path personalFolder;
	};
}
