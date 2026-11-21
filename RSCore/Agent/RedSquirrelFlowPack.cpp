#include "RedSquirrelFlowPack.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>

#include "RedSquirrelFlowLint.h"
#include "nlohmann/json.hpp"
#include "tinyxml2.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		// RedSquirrel's commands a pack Tool may name as they are.
		const std::set<std::string> kCommands = { "ado_board", "ado_item", "ado_pr", "ado_status", "atlas_slots", "atlas_write", "ask", "callees",
			"callers", "class_hierarchy", "file_overview", "find_text", "read_code", "read_symbol", "search_docs", "search_symbols", "branch_diff",
			"branch_file", "branch_grep", "git_status", "list_branches", "change_set", "explain_view", "export_report", "review_changes",
			"pr_context", "pr_draft", "story_check", "static_checks", "test_history", "test_stats", "test_list", "recall" };

		// Steps that post to Azure DevOps or change files, the repository or the rules: an Approval must come first.
		bool PostsOrChanges(const std::string& tool)
		{
			return (tool.rfind("ado_post", 0) == 0 || tool.rfind("ado_update", 0) == 0 || tool.rfind("ado_create", 0) == 0 ||
				tool.rfind("ado_publish", 0) == 0 || tool == "ado_thread_status" || tool == "rules_write" || tool == "write_file" ||
				tool == "git_bisect" || tool.find("push") != std::string::npos);
		}

		std::string Slug(const std::string& text)
		{
			std::string slug;
			for (const char letter : text)
			{
				if (std::isalnum(static_cast<unsigned char>(letter)))
					slug.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(letter))));
				else if (!slug.empty() && slug.back() != '-')
					slug.push_back('-');
			}
			while (!slug.empty() && slug.back() == '-')
				slug.pop_back();
			return slug;
		}

		std::vector<std::string> Split(const std::string& text, char separator)
		{
			std::vector<std::string> parts;
			std::istringstream stream(text);
			for (std::string part; std::getline(stream, part, separator);)
			{
				part.erase(0, part.find_first_not_of(' '));
				part.erase(part.find_last_not_of(' ') + 1);
				if (!part.empty())
					parts.push_back(part);
			}
			return parts;
		}

		std::string Join(const std::vector<std::string>& parts, const std::string& separator)
		{
			std::string text;
			for (const std::string& part : parts)
				text += (text.empty() ? "" : separator) + part;
			return text;
		}

		void Set(FlowNode& node, const std::string& key, const std::string& value)
		{
			if (NodeProperty* property = node.Property(key))
				property->value = value;
		}

		// The {{name}} the pack's arguments hand in ("input"), or empty.
		std::string InputOf(const std::string& args)
		{
			const Json parsed = Json::parse(args, nullptr, false);
			return (parsed.is_object() ? parsed.value("input", std::string()) : std::string());
		}

		std::string ParamOf(const std::string& args)
		{
			const Json parsed = Json::parse(args, nullptr, false);
			return (parsed.is_object() ? parsed.value("param", std::string()) : std::string());
		}

		// Our command's arguments for a pack Tool: the branch is the run's question, a base the run's base value.
		std::string ArgumentsFor(const std::string& command, const std::string& param, const std::string& input, const std::string& title)
		{
			if (command == "branch_diff")
				return R"({ "base": "{{base}}", "head": "{{question}}" })";
			if (command == "change_set")
				return R"({ "base": "{{base}}", "head": "{{question}}", "format": "markdown" })";
			if (command == "review_changes")
				return R"({ "head": "{{question}}" })";
			if (command == "ado_pr")
				return R"({ "id": 0, "branch": "{{question}}" })";
			if (command == "static_checks")
				return (param.empty() ? std::string("{}") : Json({ { "checks", Json::array({ param }) } }).dump());
			if (command == "export_report")
				return Json({ { "title", title }, { "text", input } }).dump();
			if (command == "explain_view")
				return Json({ { "view", param.empty() ? "module_map" : param }, { "target", "{{question}}" } }).dump();
			if (command == "atlas_write")
				return Json({ { "texts", input } }).dump();
			if (command == "search_symbols")
				return R"({ "query": "{{question}}" })";
			if (command == "callers" || command == "callees" || command == "read_symbol")
				return R"({ "symbol": "{{question}}" })";
			if (command == "file_overview" || command == "read_code")
				return R"({ "path": "{{question}}" })";
			if (command == "pr_context" || command == "story_check" || command == "pr_draft")
				return R"({ "branch": "{{question}}" })";
			return "{}";
		}

		struct Mapped
		{
			FlowNode* node = nullptr;
			bool approval = false;
			bool simSetup = false;      // a Test/Setup or AppStart in Sim: motion after it is allowed
			bool motion = false;        // a hook line or process of class motion
			std::string posts;          // the posting or changing command it stands for
		};

		Mapped MapNode(FlowGraph& flow, const FlowRegistry& registry, NodeId id, const std::string& type,
			const std::map<std::string, std::string>& props, const std::vector<PromptPart>& cards, const std::string& flowName, PackFlow& pack)
		{
			const auto prop = [&](const char* key) { const auto found = props.find(key); return (found == props.end() ? std::string() : found->second); };
			Mapped mapped;
			std::string ours;
			const std::string tool = prop("tool");
			if (type == "Approval")
				ours = "NodeApproval";
			else if (type == "Branch")
				ours = "NodeBranch";
			else if (type == "Agent")
				ours = "NodeAgent";
			else if (type == "Logic/ForEach")
				ours = "NodeForEach";
			else if (type == "Logic/Repeat")
				ours = "NodeRepeat";
			else if (type == "Logic/Parallel")
				ours = "NodeParallel";
			else if (type == "Logic/Join")
				ours = "NodeJoin";
			else if (type == "PR/GatherContext")
				ours = "NodeGatherContext";
			else if (type == "Human/Ask")
				ours = "NodeAsk";
			else if (type == "Human/Show")
				ours = "NodeShow";
			else if (type == "Flow/Subflow")
				ours = "NodeSubflow";
			else if (type == "Test/RunSuite")
				ours = "NodeRunSuite";
			else if (type == "Test/Assert")
				ours = "NodeAssert";
			else if (type == "Test/Readback")
				ours = "NodeReadback";
			else if (type == "APACE/AppStart")
				ours = "NodeAppStart";
			else if (type == "APACE/Probe")
				ours = "NodeProbe";
			else if (type == "APACE/HookLine")
				ours = "NodeHookLine";
			else if (type == "APACE/Process")
				ours = "NodeProcess";
			else if (type == "Tool")
			{
				const auto alias = PackCommandAliases().find(tool);
				const std::string command = alias != PackCommandAliases().end() ? alias->second : tool;
				if (command == "(index)")
					ours = "NodeValue";
				else if (command.rfind("(post:", 0) == 0)
					ours = "NodePostComment";
				else if (kCommands.count(command) != 0)
					ours = "NodeCommand";
				if (PostsOrChanges(tool))
					mapped.posts = tool;
			}
			std::unique_ptr<FlowNode> node = ours.empty() ? nullptr : registry.Create(ours);
			const std::string what = type == "Tool" ? tool : type;
			if (!node)
			{
				// Not there yet: a placeholder keeps the step and its settings.
				node = registry.Create("NodePlaceholder");
				Json settings = Json::object();
				for (const auto& [key, value] : props)
					settings[key] = value;
				Set(*node, "wanted", what);
				Set(*node, "param", settings.dump());
				node->name = what;
				if (std::find(pack.missing.begin(), pack.missing.end(), what) == pack.missing.end())
					pack.missing.push_back(what);
				if (type == "Test/Setup" && prop("mode") == "Sim")
					mapped.simSetup = true;
			}
			node->id = id;
			const std::string writes = prop("writes");
			if (ours == "NodeApproval")
			{
				Set(*node, "value", prop("value"));
				if (!prop("noteTo").empty())
					Set(*node, "noteTo", prop("noteTo"));
				mapped.approval = true;
			}
			else if (ours == "NodeBranch")
			{
				Set(*node, "value", prop("value"));
				Set(*node, "match", prop("match"));
			}
			else if (ours == "NodeAgent")
			{
				std::vector<std::string> texts;
				for (const std::string& card : Split(prop("cards"), '|'))
				{
					const PromptPart* found = FindPromptPart(cards, PromptPartKind::Header, card);
					if (found == nullptr)
						found = FindPromptPart(cards, PromptPartKind::Footer, card);
					if (found != nullptr)
						texts.push_back(found->text);
					else
						pack.notes.push_back("card " + card + " is not in cards.json");
				}
				Set(*node, "provider", prop("provider") == "default" ? std::string() : prop("provider"));
				Set(*node, "instructions", Join(texts, "\n\n"));
				Set(*node, "inputs", Join(Split(prop("reads"), ','), "\n"));
				Set(*node, "tools", Join(Split(prop("tools"), ','), "\n"));
				Set(*node, "output", writes);
				if (!prop("maxModelCalls").empty())
					Set(*node, "maxTurns", prop("maxModelCalls"));
				if (!prop("maxAnswerTokens").empty())
					Set(*node, "maxTokens", prop("maxAnswerTokens"));
			}
			else if (ours == "NodeForEach")
			{
				Set(*node, "from", prop("list"));
				Set(*node, "itemTo", prop("bind").empty() ? std::string("item") : prop("bind"));
			}
			else if (ours == "NodeRepeat")
				Set(*node, "times", prop("count"));
			else if (ours == "NodeGatherContext")
			{
				std::string depth = prop("size");
				std::transform(depth.begin(), depth.end(), depth.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				Set(*node, "depth", depth == "full" ? "full" : "small");
				Set(*node, "output", writes.empty() ? std::string("packet") : writes);
			}
			else if (ours == "NodeRunSuite")
				Set(*node, "suite", prop("suite"));
			else if (ours == "NodeAssert")
			{
				Set(*node, "value", prop("what"));
				Set(*node, "op", "exists");
			}
			else if (ours == "NodeReadback")
			{
				Set(*node, "line", "get \"" + prop("what") + "\"");
				if (!writes.empty())
					Set(*node, "output", writes);
			}
			else if (ours == "NodeAppStart")
			{
				mapped.simSetup = prop("mode") == "Sim";
				pack.notes.push_back("APACE/AppStart mode " + prop("mode") + ": the bench file decides simulation or test bench");
			}
			else if (ours == "NodeProbe")
			{
				if (!writes.empty())
					Set(*node, "output", writes);
			}
			else if (ours == "NodeHookLine")
			{
				Set(*node, "line", prop("verb"));
				mapped.motion = prop("class") == "motion";
			}
			else if (ours == "NodeProcess")
			{
				Set(*node, "process", prop("process"));
				mapped.motion = prop("class") == "motion";
			}
			else if (ours == "NodeValue")
			{
				// The index is kept current by RedSquirrel itself; the step hands its input on.
				const std::string input = InputOf(prop("args"));
				Set(*node, "output", writes.empty() ? std::string("indexed") : writes);
				Set(*node, "text", input.empty() ? std::string("The index is current.") : input);
				node->name = "index (kept current)";
			}
			else if (ours == "NodePostComment")
			{
				const std::string kind = PackCommandAliases().at(tool);
				Set(*node, "kind", kind.substr(6, kind.size() - 7));
				Set(*node, "text", InputOf(prop("args")).empty() ? std::string("{{answer}}") : InputOf(prop("args")));
				if (!writes.empty())
					Set(*node, "output", writes);
			}
			else if (ours == "NodeCommand")
			{
				const auto alias = PackCommandAliases().find(tool);
				const std::string command = alias != PackCommandAliases().end() ? alias->second : tool;
				Set(*node, "command", command);
				Set(*node, "arguments", ArgumentsFor(command, ParamOf(prop("args")), InputOf(prop("args")), flowName));
				Set(*node, "output", writes.empty() ? command : writes);
				Set(*node, "dataTo", (writes.empty() ? command : writes) + ".data");
				node->name = tool == command ? command : tool + " (" + command + ")";
			}
			if (const std::string visits = prop("maxVisits"); !visits.empty())
				node->maxVisits = std::max(1, std::atoi(visits.c_str()));
			if (node->name.empty() || node->name == node->Type().substr(4))
				node->name = type;
			mapped.node = node.get();
			flow.AddLoaded(std::move(node));
			return mapped;
		}

		// A path from Start to a node in `targets` that passes none of `guards`; the first target found, or 0.
		NodeId Unguarded(const FlowGraph& flow, const std::set<NodeId>& targets, const std::set<NodeId>& guards)
		{
			std::set<NodeId> seen;
			std::vector<NodeId> pending = { kStartNodeId };
			while (!pending.empty())
			{
				const NodeId current = pending.back();
				pending.pop_back();
				if (!seen.insert(current).second || guards.count(current) != 0)
					continue;
				if (targets.count(current) != 0)
					return current;
				if (const FlowNode* node = flow.Find(current))
					for (const NodeLink& link : node->connections)
						pending.push_back(link.target);
			}
			return 0;
		}
	}

	const std::map<std::string, std::string>& PackCommandAliases()
	{
		static const std::map<std::string, std::string> aliases = {
			{ "static", "static_checks" }, { "report_export", "export_report" }, { "explain", "explain_view" }, { "ado_threads", "ado_pr" },
			{ "index", "(index)" }, { "ado_post_comment", "(post:comment)" }, { "ado_post_reply", "(post:reply)" }, { "ado_update_pr", "(post:description)" },
		};
		return aliases;
	}

	std::vector<PromptPart> PackCards(const std::string& cardsJson, std::vector<std::string>& notes)
	{
		std::vector<PromptPart> parts;
		const Json cards = Json::parse(cardsJson, nullptr, false);
		if (!cards.is_array())
		{
			notes.push_back("cards.json is not a list");
			return parts;
		}
		// Their context providers as our card sets, by what they gather.
		const std::map<std::string, std::vector<std::string>> contexts = { { "ctx.code_slice", { "code", "callers", "findings" } },
			{ "ctx.pr_bundle", { "story", "pr", "changes", "context" } }, { "ctx.workitem", { "story" } }, { "ctx.history", { "commits", "history" } },
			{ "ctx.ui_state", { "ui" } } };
		for (const Json& card : cards)
		{
			if (!card.is_object())
				continue;
			const std::string id = card.value("id", std::string());
			const std::string kind = card.value("kind", std::string());
			if (id.empty())
				continue;
			if (kind == "Header" || kind == "Prompt")
				parts.push_back({ id, PromptPartKind::Header, id, card.value("text", std::string()), {}, 400 });
			else if (kind == "Footer")
				parts.push_back({ id, PromptPartKind::Footer, id, card.value("text", std::string()), {}, 300 });
			else if (kind == "Context")
			{
				const auto set = contexts.find(id);
				if (set == contexts.end())
				{
					notes.push_back("context card " + id + " has no card set here");
					continue;
				}
				parts.push_back({ id, PromptPartKind::Cards, id, {}, set->second, card.value("budgetTokens", 5000) });
			}
			else
				notes.push_back("card " + id + " of kind " + kind + " left out");
		}
		return parts;
	}

	PackFlow ImportPackFlow(const FlowRegistry& registry, const std::string& xml, const std::string& fileStem, const std::vector<PromptPart>& cards)
	{
		PackFlow pack;
		pack.id = "pack-" + Slug(fileStem);
		tinyxml2::XMLDocument document;
		if (document.Parse(xml.c_str(), xml.size()) != tinyxml2::XML_SUCCESS)
		{
			pack.status = "reject";
			pack.reason = "not readable as XML";
			return pack;
		}
		const tinyxml2::XMLElement* root = document.FirstChildElement("APACE");
		const tinyxml2::XMLElement* head = root != nullptr ? root->FirstChildElement("Flow") : nullptr;
		if (head == nullptr)
		{
			pack.status = "reject";
			pack.reason = "no <APACE><Flow>";
			return pack;
		}
		const auto attribute = [](const tinyxml2::XMLElement* element, const char* name) { const char* value = element->Attribute(name); return (value ? std::string(value) : std::string()); };
		pack.test = attribute(root, "FileType") == "RedSquirrelTest";
		pack.sourceId = attribute(head, "Id");
		pack.name = attribute(head, "Name");
		const std::string place = attribute(head, "Place");
		pack.section = pack.test ? "Flow pack: Integration" : "Flow pack: " + (place.empty() ? std::string("Other") : place);

		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = pack.name.empty() ? pack.id : pack.name;
		std::map<NodeId, Mapped> nodes;
		const tinyxml2::XMLElement* list = root->FirstChildElement("Nodes");
		for (const tinyxml2::XMLElement* item = list ? list->FirstChildElement("Node") : nullptr; item; item = item->NextSiblingElement("Node"))
		{
			const NodeId id = static_cast<NodeId>(std::strtoul(attribute(item, "Id").c_str(), nullptr, 10));
			const std::string type = attribute(item, "Type");
			std::map<std::string, std::string> props;
			for (const tinyxml2::XMLElement* property = item->FirstChildElement("Property"); property; property = property->NextSiblingElement("Property"))
				props[attribute(property, "Name")] = attribute(property, "Value");
			FlowNode* node = nullptr;
			if (type == "Start" || type == "End")
			{
				node = flow->Find(type == "Start" ? kStartNodeId : kEndNodeId);
				if (node == nullptr || node->id != id)
				{
					pack.notes.push_back(type + " has id " + std::to_string(id));
					continue;
				}
				Mapped fixed;
				fixed.node = node;
				nodes[id] = fixed;
			}
			else if (id < kFirstCustomNodeId || flow->Find(id) != nullptr)
			{
				pack.notes.push_back("node " + std::to_string(id) + " (" + type + ") has an id that is taken; left out");
				continue;
			}
			else
				node = (nodes[id] = MapNode(*flow, registry, id, type, props, cards, flow->name, pack)).node;
			// "X=40|Y=60"
			const std::string position = attribute(item, "Position");
			const std::size_t bar = position.find('|');
			if (node != nullptr && position.rfind("X=", 0) == 0 && bar != std::string::npos)
				node->position = { std::strtof(position.c_str() + 2, nullptr), std::strtof(position.c_str() + bar + 3, nullptr) };
		}
		// Links: out = ((pin + 0x80) << 24) | node, in = (pin << 24) | node, pins counted from 0.
		const tinyxml2::XMLElement* links = root->FirstChildElement("Links");
		for (const tinyxml2::XMLElement* link = links ? links->FirstChildElement("Link") : nullptr; link; link = link->NextSiblingElement("Link"))
		{
			const unsigned long out = std::strtoul(attribute(link, "out").c_str(), nullptr, 16);
			const unsigned long in = std::strtoul(attribute(link, "in").c_str(), nullptr, 16);
			const NodeId source = static_cast<NodeId>(out & 0xFFFFFF);
			const NodeId target = static_cast<NodeId>(in & 0xFFFFFF);
			const long pinIndex = static_cast<long>(out >> 24) - 0x80;
			const FlowNode* from = flow->Find(source);
			if (from == nullptr || flow->Find(target) == nullptr || pinIndex < 0)
				continue;
			const std::vector<PinInfo> pins = from->OutputPins();
			if (pinIndex >= static_cast<long>(pins.size()))
			{
				pack.notes.push_back("\"" + from->name + "\" output " + std::to_string(pinIndex + 1) + " is not on the mapped node; its link was left out");
				continue;
			}
			const std::string refused = flow->Connect(source, pins[static_cast<std::size_t>(pinIndex)].id, target, kPin1);
			if (!refused.empty() && refused != "already linked")
				pack.notes.push_back("link " + std::to_string(source) + "->" + std::to_string(target) + ": " + refused);
		}
		// Outputs the pack had no pin for (a command's Failed, an ask's Skipped) go where the first one goes.
		for (const auto& node : flow->Nodes())
		{
			if (!node->NeedsSuccessor())
				continue;
			NodeId first = kEndNodeId;
			for (const NodeLink& connection : node->connections)
				if (connection.outputPin == node->OutputPins().front().id)
				{
					first = connection.target;
					break;
				}
			for (const PinInfo& pin : node->OutputPins())
				if (std::none_of(node->connections.begin(), node->connections.end(), [&](const NodeLink& connection) { return connection.outputPin == pin.id; }))
					flow->Connect(node->id, pin.id, first == node->id ? kEndNodeId : first, kPin1);
		}

		// Rules first: posting or changing, and motion outside a simulation, need an Approval before them.
		std::set<NodeId> approvals;
		std::set<NodeId> sims;
		std::set<NodeId> posting;
		std::set<NodeId> motion;
		for (const auto& [id, mapped] : nodes)
		{
			if (mapped.approval)
				approvals.insert(id);
			if (mapped.simSetup)
				sims.insert(id);
			if (!mapped.posts.empty())
				posting.insert(id);
			if (mapped.motion)
				motion.insert(id);
			if (mapped.posts.find("push") != std::string::npos)
				pack.reason = mapped.posts + " pushes; RedSquirrel never pushes";
		}
		if (pack.reason.empty())
			if (const NodeId step = Unguarded(*flow, posting, approvals); step != 0)
				pack.reason = nodes[step].posts + " posts or changes something with no Approval before it";
		if (pack.reason.empty())
		{
			std::set<NodeId> guards = approvals;
			guards.insert(sims.begin(), sims.end());
			if (const NodeId step = Unguarded(*flow, motion, guards); step != 0)
				pack.reason = "\"" + flow->Find(step)->name + "\" moves the machine outside a simulation with no Approval before it";
		}

		pack.flow = std::move(flow);
		pack.flow->section = pack.section;
		pack.flow->tags = { "flowpack", pack.test ? "integration-suite" : Slug(place.empty() ? std::string("other") : place) };
		if (!pack.reason.empty())
			pack.status = "reject";
		else if (!pack.missing.empty())
			pack.status = "future";
		else
		{
			const LintReport lint = LintFlow(*pack.flow);
			if (lint.Clean())
				pack.status = "ready";
			else
			{
				pack.status = "future";
				pack.missing.push_back("mapping");
				pack.reason = lint.errors.front();
			}
		}
		pack.flow->tags.push_back(pack.status == "future" ? "future" : pack.status);
		for (const std::string& what : pack.missing)
			pack.flow->tags.push_back("future:" + what);
		pack.flow->stage = pack.status == "ready" ? "beta" : pack.status;
		pack.flow->description = pack.status == "ready" ? "From the playbook pack (" + pack.sourceId + "); runs offline now"
			: pack.status == "future" ? "From the playbook pack (" + pack.sourceId + "); waits for " + Join(pack.missing, ", ")
			: "From the playbook pack (" + pack.sourceId + "); rejected: " + pack.reason;
		return pack;
	}

	std::string PackStatusMarkdown(const std::vector<PackFlow>& flows)
	{
		std::map<std::string, int> counts;
		std::map<std::string, int> blocks;      // flows that wait for this piece
		std::map<std::string, int> alone;       // flows that wait for this piece only
		for (const PackFlow& flow : flows)
		{
			++counts[flow.status];
			for (const std::string& what : flow.missing)
				++blocks[what];
			if (flow.missing.size() == 1)
				++alone[flow.missing.front()];
		}
		std::string text = "# Flow pack status\n\nThe flow pack's flows and tests mapped onto RedSquirrel's nodes and commands. ready: lints clean and passes an "
			"offline dry run now; future: waits for the pieces named (kept in the library as placeholders, skipped by lint and dry run); "
			"reject: breaks a rule.\n\n| Status | Playbooks |\n|---|---|\n";
		for (const char* status : { "ready", "future", "reject" })
			text += std::string("| ") + status + " | " + std::to_string(counts[status]) + " |\n";
		std::vector<std::pair<std::string, int>> ranked(blocks.begin(), blocks.end());
		std::stable_sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) { return left.second > right.second; });
		text += "\n## What unblocks the most\n\n| Missing piece | Chains waiting | Chains it alone unblocks |\n|---|---|---|\n";
		for (const auto& [what, count] : ranked)
			text += "| " + what + " | " + std::to_string(count) + " | " + std::to_string(alone[what]) + " |\n";
		text += "\n## Chains\n\n| Id | Name | Section | Status | Missing / reason |\n|---|---|---|---|---|\n";
		for (const PackFlow& flow : flows)
		{
			std::string detail = Join(flow.missing, ", ");
			if (!flow.reason.empty())
				detail += (detail.empty() ? "" : "; ") + flow.reason;
			std::replace(detail.begin(), detail.end(), '|', '/');
			text += "| " + flow.sourceId + " | " + flow.name + " | " + flow.section + " | " + flow.status + " | " + (detail.empty() ? "-" : detail) + " |\n";
		}
		return text;
	}
}
