#include "RedSquirrelFlowLibrary.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <system_error>

#include "RedSquirrelBenchNodes.h"
#include "RedSquirrelDefaultFlows.h"
#include "RedSquirrelFlowIds.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		void AddOrReplace(std::vector<FlowEntry>& entries, FlowEntry entry)
		{
			const auto same = std::find_if(entries.begin(), entries.end(), [&](const FlowEntry& known) { return known.name == entry.name; });
			if (same != entries.end())
				*same = std::move(entry);
			else
				entries.push_back(std::move(entry));
		}

		void AddFolder(const FlowRegistry& registry, const std::filesystem::path& folder, FlowOrigin origin, std::vector<FlowEntry>& entries)
		{
			std::error_code error;
			if (folder.empty() || !std::filesystem::is_directory(folder, error))
				return;
			std::vector<std::filesystem::path> files;
			for (const auto& item : std::filesystem::directory_iterator(folder, error))
				if (item.is_regular_file(error) && item.path().extension() == ".xml")
					files.push_back(item.path());
			std::sort(files.begin(), files.end());
			for (const std::filesystem::path& file : files)
			{
				const LoadedFlow loaded = LoadFlow(registry, file);
				if (!loaded.flow)
					continue;
				const std::string name = loaded.flow->name.empty() ? ToUtf8(file.stem()) : loaded.flow->name;
				const std::string section = !loaded.flow->section.empty() ? loaded.flow->section : origin == FlowOrigin::Team ? "The team's" : "Yours";
				AddOrReplace(entries, { name, loaded.flow->description, origin, section, file, FlowNeedsModel(*loaded.flow) });
			}
		}
	}

	bool FlowNeedsModel(const FlowGraph& flow)
	{
		return (std::any_of(flow.Nodes().begin(), flow.Nodes().end(), [](const auto& node) { return node->NeedsModel(); }));
	}

	FlowLibrary::FlowLibrary(const FlowRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder)
		: registry(registry), teamFolder(std::move(teamFolder)), personalFolder(std::move(personalFolder))
	{
	}

	std::vector<FlowEntry> FlowLibrary::List() const
	{
		std::vector<FlowEntry> entries;
		for (const std::unique_ptr<FlowGraph>& flow : MakeBuiltInFlows(registry))
			entries.push_back({ flow->name, flow->description, FlowOrigin::BuiltIn, flow->section, {}, FlowNeedsModel(*flow) });
		AddFolder(registry, teamFolder, FlowOrigin::Team, entries);
		AddFolder(registry, personalFolder, FlowOrigin::Personal, entries);
		return entries;
	}

	std::unique_ptr<FlowGraph> FlowLibrary::Load(const std::string& name, std::vector<std::string>* warnings) const
	{
		for (const FlowEntry& entry : List())
		{
			if (entry.name != name)
				continue;
			if (entry.file.empty())
			{
				for (std::unique_ptr<FlowGraph>& flow : MakeBuiltInFlows(registry))
					if (flow->name == name)
						return std::move(flow);
				return nullptr;
			}
			if (UnavailableReasonOfFile(registry, entry.file) == kTestBenchNotInBuild)
			{
				// A team or personal flow with TestBench nodes is not run with those nodes skipped.
				if (warnings != nullptr)
					*warnings = { kTestBenchNotInBuild };
				return nullptr;
			}
			LoadedFlow loaded = LoadFlow(registry, entry.file);
			if (warnings != nullptr)
				*warnings = std::move(loaded.warnings);
			if (loaded.flow && loaded.flow->name.empty())
				loaded.flow->name = name;
			return std::move(loaded.flow);
		}
		return nullptr;
	}

	std::string FlowLibrary::Save(const FlowGraph& flow, FlowOrigin where, std::filesystem::path* savedTo) const
	{
		const SavePlan plan = PlanSave(flow, where);
		if (!plan.problem.empty())
			return plan.problem;
		if (const std::string problem = WriteSave(plan); !problem.empty())
			return problem;
		if (savedTo != nullptr)
			*savedTo = plan.file;
		return {};
	}

	FlowLibrary::SavePlan FlowLibrary::PlanSave(const FlowGraph& flow, FlowOrigin where) const
	{
		SavePlan plan;
		if (where == FlowOrigin::BuiltIn)
		{
			plan.problem = "Built-in playbooks are saved as a personal or team copy";
			return plan;
		}
		std::string stem;
		for (const char character : flow.name)
			stem += std::isalnum(static_cast<unsigned char>(character)) || character == '-' || character == '_' ? character : '_';
		if (stem.empty() || stem.find_first_not_of('_') == std::string::npos)
		{
			plan.problem = "Give the playbook a name first";
			return plan;
		}
		plan.file = (where == FlowOrigin::Team ? teamFolder : personalFolder) / (stem + ".xml");
		plan.xml = FlowToXml(flow);
		return plan;
	}

	std::string FlowLibrary::WriteSave(const SavePlan& plan)
	{
		if (!plan.problem.empty())
			return plan.problem;
		std::error_code error;
		std::filesystem::create_directories(plan.file.parent_path(), error);
		std::string problem;
		if (!WriteFileAtomic(plan.file, plan.xml, problem, false))   // the old file stays whole when the new one cannot be written
			return ("Could not write " + ToUtf8(plan.file));
		return {};
	}

	namespace
	{
		// Whether a flow (followed into its sub-flows) changes the repository or waits for a person; finds loops.
		void InnerSteps(const FlowLibrary& library, const std::string& name, const std::function<bool(const std::string&)>& changes,
			std::vector<std::string>& path, bool& changing, bool& waits, std::string& loop)
		{
			if (std::find(path.begin(), path.end(), name) != path.end() || path.size() >= 4)
			{
				loop = name;
				return;
			}
			const std::unique_ptr<FlowGraph> flow = library.Load(name);
			if (!flow)
				return;
			path.push_back(name);
			for (const auto& node : flow->Nodes())
			{
				if (node->Type() == "NodeApproval")
					waits = true;
				else if (node->Type() == "NodeTool" && changes(node->Text("tool")))
					changing = true;
				else if (node->Type() == "NodeSubflow")
					InnerSteps(library, node->Text("flow"), changes, path, changing, waits, loop);
			}
			path.pop_back();
		}
	}

	std::vector<std::string> CheckFlow(const FlowGraph& flow, const FlowLibrary& library, const std::function<bool(const std::string& tool)>& changes)
	{
		std::vector<std::string> problems = flow.Problems();
		std::set<std::string> known;
		for (const FlowEntry& entry : library.List())
			known.insert(entry.name);
		std::set<NodeId> changingSteps;
		for (const auto& node : flow.Nodes())
		{
			if (node->Type() == "NodeTool" && changes(node->Text("tool")))
				changingSteps.insert(node->id);
			if (node->Type() == "NodeProcess" || node->Type() == "NodeAppStart")   // they start programs and move the machine (simulated or on the bench)
				changingSteps.insert(node->id);
			if (node->Type() != "NodeSubflow" || node->Text("flow").empty())
				continue;
			const std::string inner = node->Text("flow");
			if (known.count(inner) == 0)
			{
				problems.push_back("\"" + node->name + "\" runs the playbook " + inner + ", which does not exist");
				continue;
			}
			std::vector<std::string> path = { flow.name };
			bool changing = false;
			bool waits = false;
			std::string loop;
			InnerSteps(library, inner, changes, path, changing, waits, loop);
			if (!loop.empty())
				problems.push_back("\"" + node->name + "\" leads back to " + loop + ": sub-playbooks may not run themselves");
			if (waits)
				problems.push_back("\"" + node->name + "\" runs " + inner + ", which waits for a person; put the approval in this playbook");
			if (changing)
				changingSteps.insert(node->id);
		}
		// Every path from Start to a step that changes something passes an approval first.
		std::set<NodeId> reached;
		std::vector<NodeId> pending = { kStartNodeId };
		while (!pending.empty())
		{
			const NodeId current = pending.back();
			pending.pop_back();
			if (!reached.insert(current).second)
				continue;
			const FlowNode* node = flow.Find(current);
			if (node == nullptr || node->Type() == "NodeApproval")
				continue;
			if (changingSteps.count(current) != 0)
				problems.push_back("\"" + node->name + "\" changes the repository with no approval before it");
			for (const NodeLink& connection : node->connections)
				pending.push_back(connection.target);
		}
		return problems;
	}
}
