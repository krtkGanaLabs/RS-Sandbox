#include "RedSquirrelFlowLint.h"

#include <algorithm>
#include <functional>
#include <fstream>
#include <map>
#include <sstream>

#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// Settings whose whole value is the name of a value read, or a list of such names.
		const std::set<std::string> kReadNames = { "value", "from", "inputs", "merge" };
		// Settings whose whole value is the name of a value written.
		const std::set<std::string> kWriteNames = { "output", "writes", "itemTo", "indexTo", "roundTo", "noteTo", "errorsTo", "dataTo" };
		// Commands and tools that change the repository, RedSquirrel's shared state or the machine, or that decide. Writing
		// the Atlas is not among them: it is RedSquirrel's own page, kept with its history.
		const std::set<std::string> kChanging = { "apply_diff", "create_branch", "merge_it", "remember", "forget", "note",
			"share_memory", "import_page", "set_setting", "handoff_save", "flow_save", "flow_draft", "test_approve", "test_run", "test_import",
			"gear_record_start", "gear_record_stop", "gear_mark" };

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
			{
				const std::size_t first = line.find_first_not_of(" \t\r");
				const std::size_t last = line.find_last_not_of(" \t\r");
				if (first != std::string::npos)
					lines.push_back(line.substr(first, last - first + 1));
			}
			return lines;
		}

		void Placeholders(const std::string& text, std::vector<std::string>& names)
		{
			for (std::size_t open = text.find("{{"); open != std::string::npos; open = text.find("{{", open + 2))
			{
				const std::size_t close = text.find("}}", open + 2);
				if (close == std::string::npos)
					return;
				const std::string name = text.substr(open + 2, close - open - 2);
				if (!name.empty() && name.find('{') == std::string::npos)
					names.push_back(name);
			}
		}

		// Covers: the writer wrote the name itself, or a value it is part of ("packet" covers "packet.card.story").
		bool Covers(const std::string& written, const std::string& read)
		{
			return (written == "*" || written == read || (read.size() > written.size() && read.rfind(written, 0) == 0 && read[written.size()] == '.'));
		}

		std::map<NodeId, std::set<NodeId>> Reachable(const FlowGraph& flow)
		{
			std::map<NodeId, std::set<NodeId>> reach;
			for (const auto& node : flow.Nodes())
			{
				std::set<NodeId>& seen = reach[node->id];
				std::vector<NodeId> pending;
				for (const NodeLink& link : node->connections)
					pending.push_back(link.target);
				while (!pending.empty())
				{
					const NodeId current = pending.back();
					pending.pop_back();
					if (!seen.insert(current).second)
						continue;
					if (const FlowNode* next = flow.Find(current))
						for (const NodeLink& link : next->connections)
							pending.push_back(link.target);
				}
			}
			return reach;
		}

		std::string Quoted(const FlowNode& node)
		{
			return ("\"" + (node.name.empty() ? node.Type() : node.name) + "\"");
		}

		// The kind of value a step writes, by its catalog step: what it writes, or for a loop the kind of its item.
		std::string KindWritten(const FlowNode& node, const FlowCatalog& catalog)
		{
			const CatalogStep* step = CatalogStepOf(node, catalog);
			if (step == nullptr)
				return {};
			return (!step->itemKind.empty() ? step->itemKind : step->writes);
		}

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		ImportedFlow FromDslFields(const FlowRegistry& registry, const std::string& dsl, const std::string& id, const std::string& name,
			const std::string& section, const std::string& description, const std::vector<std::string>& tags, const std::string& stage)
		{
			ImportedFlow imported;
			DslImport made = FlowFromDsl(registry, dsl);
			imported.problems = std::move(made.problems);
			imported.flow = std::move(made.flow);
			imported.id = id;
			if (imported.flow)
			{
				imported.flow->name = name.empty() ? id : name;
				imported.flow->section = section;
				imported.flow->description = description;
				imported.flow->tags = tags;
				imported.flow->stage = stage;
			}
			return imported;
		}
	}

	std::vector<std::string> ValuesRead(const FlowNode& node)
	{
		std::vector<std::string> names;
		if (node.Type() == "NodeNote" || node.Type() == "NodePlaceholder")
			return names;
		for (const NodeProperty& property : node.properties)
		{
			Placeholders(property.value, names);
			if (kReadNames.count(property.key) != 0 && property.value.find("{{") == std::string::npos)
				for (const std::string& line : Lines(property.value))
					names.push_back(line);
		}
		std::sort(names.begin(), names.end());
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	std::vector<std::string> ValuesWritten(const FlowNode& node)
	{
		std::vector<std::string> names;
		if (node.Type() == "NodeSubflow")
			return { "*" };   // a sub-flow may hand back any value
		for (const NodeProperty& property : node.properties)
			if (kWriteNames.count(property.key) != 0 && !property.value.empty())
				names.push_back(property.value);
		if (node.Type() == "NodeCounter")
			names.push_back(node.Text("value"));
		if (node.Type() == "NodeAgentLoop")
			for (const char* key : { "resultTo", "journalTo", "statusTo" })
				if (!node.Text(key).empty())
					names.push_back(node.Text(key));
		if (node.Type() == "NodeApproval")
			names.push_back(kApprovedValue);
		if (node.Type() == "NodeExtract")
			for (const std::string& line : Lines(node.Text("fields")))
				names.push_back(line.substr(0, line.find(':')));
		return names;
	}

	bool ChangesOrPosts(const FlowNode& node)
	{
		if (node.Posts())
			return true;
		const std::string& type = node.Type();
		if (type == "NodeProcess" || type == "NodeAppStart" || type == "NodeRunSuite")
			return true;
		if (type == "NodeTool")
			return (kChanging.count(node.Text("tool")) != 0);
		if (type == "NodeCommand")
			return (kChanging.count(node.Text("command")) != 0);
		return false;
	}

	std::string LintReport::Text() const
	{
		std::string text = flow + (file.empty() ? "" : " (" + ToUtf8(file.filename()) + ")") + ": " +
			(errors.empty() ? "clean" : std::to_string(errors.size()) + (errors.size() == 1 ? " error" : " errors")) + "\n";
		for (const std::string& error : errors)
			text += "  error: " + error + "\n";
		for (const std::string& warning : warnings)
			text += "  warning: " + warning + "\n";
		if (!needsModel.empty())
		{
			std::string steps;
			for (const std::string& step : needsModel)
				steps += (steps.empty() ? "" : ", ") + step;
			text += "  needs model: " + steps + " (skipped in an offline dry run)\n";
		}
		if (!dryRunMessage.empty())
			text += "  dry run: " + dryRunMessage + "\n";
		return text;
	}

	LintReport LintFlow(const FlowGraph& flow, const std::vector<std::string>& loadWarnings, const LintOptions& options)
	{
		const FlowCatalog& catalog = options.catalog != nullptr ? *options.catalog : DefaultFlowCatalog();
		LintReport report;
		report.flow = flow.name.empty() ? std::string("(no name)") : flow.name;
		for (const std::string& warning : loadWarnings)
			report.errors.push_back("load: " + warning);
		for (const std::string& problem : flow.Problems())
			report.errors.push_back(problem);
		if (flow.name.empty())
			report.errors.push_back("the playbook has no name");

		// Typed values: each value read has a writer before it (or the reader itself, when it adds to what it wrote).
		const std::map<NodeId, std::set<NodeId>> reach = Reachable(flow);
		// Ways in: a Join counts the branches of a Parallel before it, so one with none never waits; a Merge never waits,
		// so after a Parallel the steps behind it run once per branch.
		for (const auto& node : flow.Nodes())
		{
			if (node->Type() != "NodeJoin" && node->Type() != "NodeMerge")
				continue;
			// Reached from a Parallel's branches before any Join closed them.
			bool afterParallel = false;
			for (const auto& other : flow.Nodes())
			{
				if (other->Type() != "NodeParallel")
					continue;
				std::set<NodeId> seen;
				std::vector<NodeId> pending;
				for (const NodeLink& link : other->connections)
					pending.push_back(link.target);
				while (!pending.empty() && !afterParallel)
				{
					const NodeId current = pending.back();
					pending.pop_back();
					if (!seen.insert(current).second)
						continue;
					afterParallel = current == node->id;
					const FlowNode* next = flow.Find(current);
					if (next != nullptr && next->Type() != "NodeJoin")
						for (const NodeLink& link : next->connections)
							pending.push_back(link.target);
				}
			}
			if (node->Type() == "NodeJoin" && !afterParallel)
				report.warnings.push_back(Quoted(*node) + " is a Join with no Parallel before it; a Merge brings ways together");
			if (node->Type() == "NodeMerge" && afterParallel)
				report.warnings.push_back(Quoted(*node) + " is a Merge after a Parallel: it does not wait, use a Join");
		}
		bool catches = false;
		for (const auto& node : flow.Nodes())
			catches = catches || std::any_of(node->connections.begin(), node->connections.end(), [](const NodeLink& link) { return link.outputPin == kErrorPin; });
		for (const auto& reader : flow.Nodes())
		{
			const CatalogStep* readerStep = CatalogStepOf(*reader, catalog);
			for (const std::string& name : ValuesRead(*reader))
			{
				if (name.empty() || name.front() == '_' || options.runInputs.count(name) != 0)
					continue;
				if (catches && (name == "error" || name == "error.step"))
					continue;
				bool written = false;
				for (const auto& writer : flow.Nodes())
				{
					const std::vector<std::string> outputs = ValuesWritten(*writer);
					if (std::none_of(outputs.begin(), outputs.end(), [&](const std::string& output) { return Covers(output, name); }))
						continue;
					const bool before = writer->id == reader->id || reach.at(writer->id).count(reader->id) != 0;
					if (!before)
						continue;
					written = true;
					if (readerStep != nullptr && !readerStep->accepts.empty())
					{
						const std::string kind = KindWritten(*writer, catalog);
						if (!kind.empty() && !FlowCatalog::Accepts(readerStep->accepts, kind))
							report.errors.push_back(Quoted(*reader) + " (" + readerStep->name + ") reads " + readerStep->accepts + ", but " + name +
								" is " + kind + " from " + Quoted(*writer));
					}
				}
				if (!written)
					report.errors.push_back(Quoted(*reader) + " reads \"" + name + "\", which no step before it writes");
			}
		}

		// Sub-flows: what they do counts as done by the Subflow step.
		std::set<NodeId> changingSubflows;
		for (const auto& node : flow.Nodes())
		{
			if (node->Type() != "NodeSubflow")
				continue;
			const std::string inner = node->Text("flow");
			if (!options.loadFlow)
			{
				report.warnings.push_back(Quoted(*node) + " runs the playbook " + inner + ", which was not checked");
				continue;
			}
			std::vector<std::string> path = { flow.name };
			std::function<void(const std::string&)> visit = [&](const std::string& name)
			{
				if (std::find(path.begin(), path.end(), name) != path.end() || path.size() > 4)
				{
					report.errors.push_back(Quoted(*node) + " leads back to " + name + ": sub-playbooks may not run themselves");
					return;
				}
				const std::unique_ptr<FlowGraph> loaded = options.loadFlow(name);
				if (!loaded)
				{
					report.errors.push_back(Quoted(*node) + " runs the playbook " + name + ", which does not exist");
					return;
				}
				path.push_back(name);
				for (const auto& step : loaded->Nodes())
				{
					if (step->Type() == "NodeApproval" || step->Type() == "NodeAsk")
						report.errors.push_back(Quoted(*node) + " runs " + name + ", which waits for a person; put the approval in this playbook");
					if (ChangesOrPosts(*step))
						changingSubflows.insert(node->id);
					if (step->NeedsModel())
						report.needsModel.push_back(node->name + " > " + (step->name.empty() ? step->Type() : step->name));
					if (step->Type() == "NodeSubflow")
						visit(step->Text("flow"));
				}
				path.pop_back();
			};
			visit(inner);
		}

		// Posting and changing steps wait for a person.
		std::set<NodeId> reached;
		std::vector<NodeId> pending = { kStartNodeId };
		while (!pending.empty())
		{
			const NodeId current = pending.back();
			pending.pop_back();
			if (!reached.insert(current).second)
				continue;
			const FlowNode* node = flow.Find(current);
			if (node == nullptr)
				continue;
			if (node->Type() == "NodeApproval")
			{
				// Only its Approved output is approved: a step after Rejected or on its on-error way still needs one.
				for (const NodeLink& connection : node->connections)
					if (connection.outputPin != kPin1)
						pending.push_back(connection.target);
				continue;
			}
			if (ChangesOrPosts(*node) || changingSubflows.count(node->id) != 0)
				report.errors.push_back(Quoted(*node) + (node->Posts() ? " posts" : " changes something") + " with no Approval before it");
			for (const NodeLink& connection : node->connections)
				pending.push_back(connection.target);
		}

		for (const auto& node : flow.Nodes())
			if (node->NeedsModel())
				report.needsModel.push_back(node->name.empty() ? node->Type() : node->name);
		report.offline = report.needsModel.empty();

		if (options.dryRun && report.errors.empty())
		{
			FlowContext context;
			context.dryRun = true;
			context.values["question"] = "feature/lint";
			FlowRun run(flow, std::move(context));
			run.Start();
			run.WaitUntilStopped();
			const RunSnapshot snapshot = run.Snapshot();
			const bool failed = std::any_of(snapshot.states.begin(), snapshot.states.end(), [](const auto& state) { return state.second == NodeState::Error; });
			report.dryRunClean = snapshot.status == RunStatus::Finished && !failed;
			report.dryRunMessage = report.dryRunClean ? "finished, " + std::to_string(snapshot.stubbed.size()) + " steps skipped"
				: std::string(RunStatusName(snapshot.status)) + (snapshot.message.empty() ? "" : ": " + snapshot.message);
			if (!report.dryRunClean)
				report.errors.push_back("the offline dry run did not finish: " + report.dryRunMessage);
		}
		return report;
	}

	LintReport LintFlowFile(const FlowRegistry& registry, const std::filesystem::path& file, const LintOptions& options)
	{
		LoadedFlow loaded = LoadFlow(registry, file);
		LintReport report;
		if (!loaded.flow)
		{
			report.flow = ToUtf8(file.stem());
			report.errors = loaded.warnings;
		}
		else if (loaded.flow->stage == "future")
		{
			report.flow = loaded.flow->name;
			report.skipped = true;
			report.dryRunMessage = "skipped: " + loaded.flow->description;
		}
		else
			report = LintFlow(*loaded.flow, loaded.warnings, options);
		report.file = file;
		return report;
	}

	std::vector<ImportedFlow> ImportFlowJson(const FlowRegistry& registry, const std::string& text, std::string& error)
	{
		std::vector<ImportedFlow> flows;
		const Json document = Json::parse(text, nullptr, false);
		if (document.is_discarded() || !document.is_object())
		{
			error = "Not a JSON object";
			return flows;
		}
		const Json list = document.contains("flows") ? document["flows"] : Json::array({ document });
		if (!list.is_array())
		{
			error = "\"flows\" is not a list";
			return flows;
		}
		const auto string = [](const Json& item, const char* key) { return (item.contains(key) && item[key].is_string() ? item[key].get<std::string>() : std::string()); };
		for (const Json& item : list)
		{
			if (!item.is_object() || !item.contains("dsl") || !item["dsl"].is_string())
			{
				error = "A playbook without \"dsl\" (the one-line playbook) was left out";
				continue;
			}
			std::vector<std::string> tags;
			if (item.contains("tags") && item["tags"].is_array())
				for (const Json& tag : item["tags"])
					if (tag.is_string())
						tags.push_back(tag.get<std::string>());
			const std::string description = !string(item, "description").empty() ? string(item, "description") : string(item, "purpose");
			flows.push_back(FromDslFields(registry, item["dsl"].get<std::string>(), string(item, "id"), string(item, "name"), string(item, "section"),
				description, tags, string(item, "stage")));
		}
		return flows;
	}

	std::vector<ImportedFlow> ImportFlowFile(const FlowRegistry& registry, const std::filesystem::path& file, std::string& error)
	{
		std::vector<ImportedFlow> flows;
		std::error_code code;
		if (!std::filesystem::is_regular_file(file, code))
		{
			error = "No such file: " + ToUtf8(file);
			return flows;
		}
		const std::string text = ReadText(file);
		const std::string extension = ToUtf8(file.extension());
		const std::string stem = ToUtf8(file.stem());
		if (extension == ".xml")
		{
			LoadedFlow loaded = FlowFromXml(registry, text);
			if (!loaded.flow)
			{
				error = loaded.warnings.empty() ? "Not a playbook file" : loaded.warnings.front();
				return flows;
			}
			ImportedFlow imported;
			imported.flow = std::move(loaded.flow);
			imported.problems = std::move(loaded.warnings);
			imported.id = stem;
			if (imported.flow->name.empty())
				imported.flow->name = stem;
			flows.push_back(std::move(imported));
			return flows;
		}
		if (extension == ".json")
		{
			flows = ImportFlowJson(registry, text, error);
			for (ImportedFlow& imported : flows)
				if (imported.id.empty())
					imported.id = flows.size() == 1 ? stem : stem + "-" + std::to_string(&imported - &flows.front() + 1);
			return flows;
		}
		if (extension == ".txt" || extension == ".flow")
		{
			std::string name = stem;
			std::string section;
			std::string description;
			std::vector<std::string> tags;
			std::string dsl;
			for (const std::string& line : Lines(text))
			{
				if (line.front() != '#')
				{
					dsl += line;
					continue;
				}
				const std::size_t colon = line.find(':');
				if (colon == std::string::npos)
					continue;
				std::string key = line.substr(1, colon - 1);
				key.erase(0, key.find_first_not_of(' '));
				std::string value = line.substr(colon + 1);
				value.erase(0, value.find_first_not_of(' '));
				if (key == "name")
					name = value;
				else if (key == "section")
					section = value;
				else if (key == "description" || key == "purpose")
					description = value;
				else if (key == "tags")
				{
					std::istringstream words(value);
					for (std::string tag; std::getline(words, tag, ',');)
					{
						tag.erase(0, tag.find_first_not_of(' '));
						tag.erase(tag.find_last_not_of(' ') + 1);
						if (!tag.empty())
							tags.push_back(tag);
					}
				}
			}
			flows.push_back(FromDslFields(registry, dsl, stem, name, section, description, tags, {}));
			return flows;
		}
		error = "Import takes .xml, .json or .txt files";
		return flows;
	}
}
