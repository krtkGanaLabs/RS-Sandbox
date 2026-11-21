#include "RedSquirrelFlowDsl.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <mutex>
#include <set>
#include <sstream>

#include "RedSquirrelFlowControl.h"

namespace redsquirrel
{
	namespace
	{
		// ---- reading the line ----------------------------------------------------------------------------------------
		class Parser
		{
		public:
			explicit Parser(const std::string& text) : text(text) {}

			DslSequence Sequence(int depth)
			{
				DslSequence sequence;
				for (;;)
				{
					sequence.push_back(Stage(depth));
					if (!error.empty())
						return {};
					SkipSpace();
					if (Peek() != '>')
						return sequence;
					++position;
				}
			}

			bool AtEnd()
			{
				SkipSpace();
				return position >= text.size();
			}

			std::string Error() const { return error; }
			void Fail(const std::string& why)
			{
				if (error.empty())
					error = why + " at " + std::to_string(position + 1);
			}
			char Peek() const { return position < text.size() ? text[position] : '\0'; }

		private:
			DslStage Stage(int depth)
			{
				DslStage stage;
				for (;;)
				{
					stage.branches.push_back(Item(depth));
					if (!error.empty())
						return {};
					SkipSpace();
					if (Peek() != '|')
						return stage;
					++position;
				}
			}

			DslItem Item(int depth)
			{
				DslItem item;
				if (depth > 16)
				{
					Fail("nested too deep");
					return item;
				}
				SkipSpace();
				if (Peek() == '(')
				{
					++position;
					item.body = Sequence(depth + 1);
					Close();
					return item;
				}
				while (position < text.size() && (std::isalnum(static_cast<unsigned char>(text[position])) || text[position] == '_' ||
					text[position] == '.' || text[position] == '-'))
					item.name.push_back(text[position++]);
				if (item.name.empty())
				{
					Fail(position >= text.size() ? "a step is missing" : std::string("unexpected '") + text[position] + "'");
					return item;
				}
				if (Peek() == ':')
				{
					++position;
					item.param = Param();
				}
				if (Peek() == '(')
				{
					++position;
					item.hasBody = true;
					item.body = Sequence(depth + 1);
					Close();
				}
				return item;
			}

			std::string Param()
			{
				std::string param;
				if (Peek() == '"')
				{
					++position;
					while (position < text.size() && text[position] != '"')
					{
						if (text[position] == '\\' && position + 1 < text.size())
							++position;
						param.push_back(text[position++]);
					}
					if (Peek() != '"')
						Fail("a quoted parameter is not closed");
					else
						++position;
					return param;
				}
				while (position < text.size() && std::string_view("><|() \t\r\n").find(text[position]) == std::string_view::npos)
					param.push_back(text[position++]);
				return param;
			}

			void Close()
			{
				SkipSpace();
				if (Peek() != ')')
					Fail("')' is missing");
				else
					++position;
			}

			void SkipSpace()
			{
				while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position])))
					++position;
			}

			const std::string& text;
			std::size_t position = 0;
			std::string error;
		};

		std::string QuotedParam(const std::string& param)
		{
			const bool plain = !param.empty() && param.find_first_of("><|() \t\r\n\"\\") == std::string::npos;
			if (plain)
				return param;
			std::string quoted = "\"";
			for (const char letter : param)
			{
				if (letter == '"' || letter == '\\')
					quoted.push_back('\\');
				quoted.push_back(letter);
			}
			return (quoted + "\"");
		}

		std::string ItemText(const DslItem& item);

		std::string StageText(const DslStage& stage)
		{
			std::string text;
			for (const DslItem& item : stage.branches)
			{
				std::string branch = ItemText(item);
				// A branch of several stages needs its parentheses; a group that is one plain step does not.
				if (stage.branches.size() > 1 && item.name.empty() && item.body.size() > 1)
					branch = "(" + FlowDslText(item.body) + ")";
				text += (text.empty() ? "" : "|") + branch;
			}
			return text;
		}

		std::string ItemText(const DslItem& item)
		{
			if (item.name.empty())
				return (item.body.size() == 1 ? StageText(item.body.front()) : "(" + FlowDslText(item.body) + ")");
			std::string text = item.name;
			if (!item.param.empty())
				text += ":" + QuotedParam(item.param);
			if (item.hasBody)
				text += "(" + FlowDslText(item.body) + ")";
			return text;
		}

		// ---- the catalog -----------------------------------------------------------------------------------------------
		CatalogStep Command(const std::string& name, const std::string& command, const std::string& arguments, const std::string& accepts,
			const std::string& writes, const std::string& output, const std::string& summary, const std::string& paramDefault = {})
		{
			CatalogStep step;
			step.name = name;
			step.nodeType = "NodeCommand";
			step.settings = { { "command", command }, { "arguments", arguments }, { "output", "{{out}}" }, { "dataTo", "{{out}}.data" } };
			step.accepts = accepts;
			step.writes = writes;
			step.output = output;
			step.summary = summary;
			step.paramDefault = paramDefault;
			return step;
		}

		CatalogStep Node(const std::string& name, const std::string& type, std::map<std::string, std::string> settings, const std::string& accepts,
			const std::string& writes, const std::string& output, const std::string& summary, const std::string& paramDefault = {})
		{
			CatalogStep step;
			step.name = name;
			step.nodeType = type;
			step.settings = std::move(settings);
			step.accepts = accepts;
			step.writes = writes;
			step.output = output;
			step.summary = summary;
			step.paramDefault = paramDefault;
			return step;
		}

		CatalogStep Loop(const std::string& name, const std::string& type, std::map<std::string, std::string> settings, const std::string& accepts,
			const std::string& itemKind, const std::string& itemValue, const std::string& summary, const std::string& paramDefault = {})
		{
			CatalogStep step = Node(name, type, std::move(settings), accepts, {}, {}, summary, paramDefault);
			step.itemKind = itemKind;
			step.itemValue = itemValue;
			return step;
		}

		std::vector<std::string> SplitList(const std::string& text, char separator)
		{
			std::vector<std::string> parts;
			std::istringstream stream(text);
			for (std::string part; std::getline(stream, part, separator);)
				if (!part.empty())
					parts.push_back(part);
			return parts;
		}

		std::mutex resolverMutex;
		std::function<std::optional<std::string>(const std::string&)>& Resolver()
		{
			static std::function<std::optional<std::string>(const std::string&)> resolver;
			return resolver;
		}

		std::string PartText(const std::string& id)
		{
			std::lock_guard<std::mutex> lock(resolverMutex);
			if (Resolver())
				if (const std::optional<std::string> text = Resolver()(id))
					return *text;
			return id;
		}

		// {{in}}, {{in.name}}, {{out}}, {{out.self}} (a reference to the output), {{param}}, {{param.list}} (a JSON list of the
		// parameter's parts between +) and {{param?x}} in a catalog setting; any other {{name}} stays for the run to fill.
		std::string Fill(const std::string& text, const std::string& in, const std::string& out, const std::string& param)
		{
			std::string filled;
			std::size_t position = 0;
			for (std::size_t open = text.find("{{"); open != std::string::npos; open = text.find("{{", position))
			{
				const std::size_t close = text.find("}}", open + 2);
				if (close == std::string::npos)
					break;
				filled.append(text, position, open - position);
				const std::string token = text.substr(open + 2, close - open - 2);
				position = close + 2;
				const auto reference = [&](const std::string& name) -> std::string
				{
					if (name == "in")
						return (in.empty() ? std::string() : "{{" + in + "}}");   // the first step reads nothing
					return (name == "in.name" ? in : "{{" + name + "}}");
				};
				if (token == "in" || token == "in.name")
					filled += reference(token);
				else if (token == "out")
					filled += out;
				else if (token == "param")
					filled += param;
				else if (token == "param.list")
				{
					std::string list = "[";
					for (const std::string& part : SplitList(param, '+'))
						list += (list.size() > 1 ? ", \"" : "\"") + part + "\"";
					filled += list + "]";
				}
				else if (token.rfind("param?", 0) == 0)
					filled += param.empty() ? reference(token.substr(6)) : param;
				else if (token == "param.part")
					filled += PartText(param);
				else if (token.size() == 7 && token.rfind("param.", 0) == 0 && token[6] >= '1' && token[6] <= '9')
				{
					const std::vector<std::string> parts = SplitList(param, '/');
					const std::size_t index = static_cast<std::size_t>(token[6] - '1');
					filled += index < parts.size() ? parts[index] : std::string();
				}
				else if (token == "out.self")
					filled += "{{" + out + "}}";
				else
					filled += "{{" + token + "}}";
			}
			filled.append(text, position, std::string::npos);
			return filled;
		}

		// ---- building the flow ------------------------------------------------------------------------------------------
		struct Flowing
		{
			std::string value;   // the value the next step reads
			std::string kind;
		};

		struct Tail
		{
			NodeId node = 0;
			PinId pin = kPin1;
		};

		class Builder
		{
		public:
			Builder(FlowGraph& flow, const FlowRegistry& registry, const FlowCatalog& catalog, std::vector<std::string>& problems)
				: flow(flow), registry(registry), catalog(catalog), problems(problems) {}

			std::vector<Tail> Sequence(const DslSequence& sequence, std::vector<Tail> tails, Flowing& flowing, NodeId fallback)
			{
				for (const DslStage& stage : sequence)
					tails = Stage(stage, tails, flowing, fallback);
				return tails;
			}

		private:
			std::vector<Tail> Stage(const DslStage& stage, const std::vector<Tail>& tails, Flowing& flowing, NodeId fallback)
			{
				if (stage.branches.size() == 1)
					return Item(stage.branches.front(), tails, flowing, fallback);
				FlowNode* parallel = flow.Add("NodeParallel", "Parallel");
				const int count = static_cast<int>(std::min<std::size_t>(stage.branches.size(), NodeParallel::kMostBranches));
				if (stage.branches.size() > NodeParallel::kMostBranches)
					problems.push_back("A stage has " + std::to_string(stage.branches.size()) + " branches; the first 8 are kept");
				parallel->Property("branches")->value = std::to_string(count);
				LinkAll(tails, parallel->id);
				FlowNode* join = flow.Add("NodeJoin", "Join");
				join->Property("waysIn")->value = std::to_string(count);   // one input per branch
				std::vector<std::string> merged;
				std::set<std::string> kinds;
				for (int branch = 0; branch < count; ++branch)
				{
					Flowing inBranch = flowing;
					const std::vector<Tail> ends = Item(stage.branches[static_cast<std::size_t>(branch)], { { parallel->id, static_cast<PinId>(branch + 1) } }, inBranch, fallback);
					LinkAll(ends, join->id, static_cast<PinId>(branch + 1));
					if (inBranch.value != flowing.value && std::find(merged.begin(), merged.end(), inBranch.value) == merged.end())
						merged.push_back(inBranch.value);
					kinds.insert(inBranch.kind);
				}
				std::string list;
				for (const std::string& value : merged)
					list += (list.empty() ? "" : "\n") + value;
				join->Property("merge")->value = list;
				const std::string output = Unique("joined");
				join->Property("output")->value = output;
				flowing = { output, kinds.size() == 1 ? *kinds.begin() : "text" };
				return { { join->id, kPin1 } };
			}

			std::vector<Tail> Item(const DslItem& item, const std::vector<Tail>& tails, Flowing& flowing, NodeId fallback)
			{
				if (item.name.empty())
					return Sequence(item.body, tails, flowing, fallback);
				const CatalogStep* step = catalog.Find(item.name);
				FlowNode* node = nullptr;
				std::string tag = item.name + (item.param.empty() ? "" : ":" + item.param);
				if (step != nullptr)
					node = flow.Add(step->nodeType, Title(item));
				else if (const std::string raw = RawType(item.name); !raw.empty())
					node = flow.Add(raw, Title(item));
				if (node == nullptr)
				{
					node = flow.Add("NodePlaceholder", item.name);
					node->Property("wanted")->value = item.name;
					node->Property("param")->value = item.param;
					problems.push_back("Unknown step \"" + item.name + "\": a placeholder holds its place until it is mapped or replaced");
					if (step != nullptr)
						problems.back() = "Step \"" + item.name + "\" needs the node type " + step->nodeType + ", which this build does not have";
					step = nullptr;
					tag.clear();
				}
				node->dslStep = tag;
				LinkAll(tails, node->id);
				if (step != nullptr)
				{
					if (!step->accepts.empty() && !flowing.kind.empty() && !FlowCatalog::Accepts(step->accepts, flowing.kind))
						problems.push_back("\"" + item.name + "\" reads " + step->accepts + ", but the step before it writes " + flowing.kind);
					const std::string param = item.param.empty() ? step->paramDefault : item.param;
					const std::string out = step->output.empty() ? std::string() : Unique(step->output);
					for (const auto& [key, value] : step->settings)
					{
						NodeProperty* property = node->Property(key);
						if (property == nullptr)
						{
							problems.push_back(step->nodeType + " has no setting " + key + " (catalog step " + step->name + ")");
							continue;
						}
						property->value = Fill(value, flowing.value, out, param);
					}
					if (!out.empty())
						flowing = { out, step->writes };
				}
				else if (!item.param.empty() && node->Type() != "NodePlaceholder")
					ApplyRawSettings(*node, item.param);
				// Every other output goes on somewhere, so the flow has no loose ends.
				const bool loop = node->Rounds() > 0;
				for (const PinInfo& pin : node->OutputPins())
					if (pin.id != kPin1 && !(loop && pin.id == kPin2))
						flow.Connect(node->id, pin.id, fallback, kPin1);
				if (loop)
				{
					Flowing item_ = { step != nullptr && !step->itemValue.empty() ? step->itemValue : "item", step != nullptr ? step->itemKind : "text" };
					const std::vector<Tail> ends = Sequence(item.body, { { node->id, kPin1 } }, item_, node->id);
					LinkAll(ends, node->id);
					if (item_.value != (step != nullptr ? step->itemValue : "item"))
						flowing = item_;
					return { { node->id, kPin2 } };
				}
				if (item.hasBody)
					problems.push_back("\"" + item.name + "\" is not a loop; its body is left out");
				return { { node->id, kPin1 } };
			}

			std::string Title(const DslItem& item) const
			{
				return (item.param.empty() || item.param.size() > 24 ? item.name : item.name + " " + item.param);
			}

			std::string RawType(const std::string& name) const
			{
				for (const NodeTypeEntry& entry : registry.Types())
					if (entry.forUser && (entry.type == name || entry.type == "Node" + name))
						return entry.type;
				return {};
			}

			void ApplyRawSettings(FlowNode& node, const std::string& param)
			{
				for (const std::string& pair : SplitList(param, ';'))
				{
					const std::size_t equals = pair.find('=');
					NodeProperty* property = equals == std::string::npos ? nullptr : node.Property(pair.substr(0, equals));
					if (property == nullptr)
						problems.push_back("\"" + node.name + "\": " + pair + " is not key=value of a setting it has");
					else
						property->value = pair.substr(equals + 1);
				}
			}

			std::string Unique(const std::string& base)
			{
				const int count = ++used[base];
				return (count == 1 ? base : base + "_" + std::to_string(count));
			}

			void LinkAll(const std::vector<Tail>& tails, NodeId target, PinId inputPin = kPin1)
			{
				for (const Tail& tail : tails)
					flow.Connect(tail.node, tail.pin, target, inputPin);
			}

			FlowGraph& flow;
			const FlowRegistry& registry;
			const FlowCatalog& catalog;
			std::vector<std::string>& problems;
			std::map<std::string, int> used;
		};

		NodeId PrimaryNext(const FlowNode& node, PinId pin = kPin1)
		{
			for (const NodeLink& connection : node.connections)
				if (connection.outputPin == pin)
					return connection.target;
			return 0;
		}

		class Exporter
		{
		public:
			Exporter(const FlowGraph& flow, const FlowCatalog& catalog) : flow(flow), catalog(catalog) {}

			std::string Chain(NodeId first, NodeId stop, int depth)
			{
				std::string text;
				NodeId current = first;
				for (int guard = 0; guard < 500 && error.empty(); ++guard)
				{
					if (current == stop || (stop != kEndNodeId && current == kEndNodeId))
					{
						if (current != stop)
							error = "a loop body ends the playbook";
						return text;
					}
					if (current == kEndNodeId)
						return text;
					const FlowNode* node = flow.Find(current);
					if (node == nullptr || depth > 16)
					{
						error = node == nullptr ? "a link leads nowhere" : "nested too deep";
						return text;
					}
					if (std::any_of(node->connections.begin(), node->connections.end(), [](const NodeLink& link) { return link.outputPin == kErrorPin; }))
					{
						error = "\"" + node->name + "\" has an on-error link, which the one-line form cannot hold";
						return text;
					}
					std::string stage;
					if (node->Type() == "NodeParallel")
					{
						const NodeId join = JoinOf(*node);
						if (join == 0)
						{
							error = "\"" + node->name + "\" has branches that do not meet at one Join";
							return text;
						}
						for (const PinInfo& pin : node->OutputPins())
						{
							std::string branch = Chain(PrimaryNext(*node, pin.id), join, depth + 1);
							if (branch.find('>') != std::string::npos)
								branch = "(" + branch + ")";
							stage += (stage.empty() ? "" : "|") + branch;
						}
						current = PrimaryNext(*flow.Find(join));
					}
					else if (node->Rounds() > 0)
					{
						stage = StepText(*node) + "(" + Chain(PrimaryNext(*node, kPin1), node->id, depth + 1) + ")";
						current = PrimaryNext(*node, kPin2);
					}
					else if (node->Type() == "NodeJoin")
					{
						error = "a Join without its Parallel";
						return text;
					}
					else
					{
						stage = StepText(*node);
						current = PrimaryNext(*node);
					}
					if (current == 0)
					{
						error = "\"" + node->name + "\" has no next step";
						return text;
					}
					text += (text.empty() ? "" : ">") + stage;
				}
				if (error.empty())
					error = "the playbook is too long or goes round without a loop step";
				return text;
			}

			std::string error;

		private:
			// The Join the first branch reaches, when every branch reaches it.
			NodeId JoinOf(const FlowNode& parallel) const
			{
				NodeId found = 0;
				for (const PinInfo& pin : parallel.OutputPins())
				{
					NodeId current = PrimaryNext(parallel, pin.id);
					for (int guard = 0; guard < 500 && current != 0; ++guard)
					{
						const FlowNode* node = flow.Find(current);
						if (node == nullptr || node->Type() == "NodeJoin")
							break;
						if (node->Type() == "NodeParallel")
							current = JoinOf(*node) != 0 ? PrimaryNext(*flow.Find(JoinOf(*node))) : 0;
						else
							current = node->Rounds() > 0 ? PrimaryNext(*node, kPin2) : PrimaryNext(*node);
					}
					if (current == 0 || (found != 0 && found != current))
						return 0;
					found = current;
				}
				return found;
			}

			std::string StepText(const FlowNode& node) const
			{
				if (node.Type() == "NodePlaceholder")
				{
					const std::string param = node.Text("param");
					return (node.Text("wanted") + (param.empty() ? "" : ":" + QuotedParam(param)));
				}
				std::string name;
				std::string param;
				SplitDslStep(node.dslStep, name, param);
				const CatalogStep* step = CatalogStepOf(node, catalog);
				if (step != nullptr && name != step->name)
				{
					name = step->name;
					param.clear();
				}
				if (step == nullptr)
				{
					name = node.Type().rfind("Node", 0) == 0 ? node.Type().substr(4) : node.Type();
					param.clear();
				}
				return (name + (param.empty() ? "" : ":" + QuotedParam(param)));
			}

			const FlowGraph& flow;
			const FlowCatalog& catalog;
		};
	}

	DslSequence ParseFlowDsl(const std::string& text, std::string& error)
	{
		Parser parser(text);
		if (parser.AtEnd())
		{
			error = "The line is empty";
			return {};
		}
		DslSequence sequence = parser.Sequence(0);
		if (parser.Error().empty() && !parser.AtEnd())
			parser.Fail(std::string("unexpected '") + parser.Peek() + "'");
		error = parser.Error();
		return (error.empty() ? sequence : DslSequence{});
	}

	std::string FlowDslText(const DslSequence& sequence)
	{
		std::string text;
		for (const DslStage& stage : sequence)
			text += (text.empty() ? "" : ">") + StageText(stage);
		return text;
	}

	FlowCatalog::FlowCatalog()
	{
		const std::string head = R"("head": "{{question}}")";
		steps = {
			// The branch and its pull request (a source reads nothing; the branch is the run's question)
			Command("git.diff", "review_changes", "{ " + head + R"(, "format": "markdown" })", "", "diff", "diff",
				"The branch's change: changed files, touched functions and the callers to check (data: files)"),
			Command("git.changes", "change_set", R"({ "base": "{{param}}", )" + head + R"(, "format": "markdown" })", "", "changes", "changes",
				"The change symbol by symbol against a base (param: the base, default master)", "master"),
			Command("git.status", "git_status", "{}", "", "text", "status", "The branch and the uncommitted files"),
			Command("git.branches", "list_branches", "{}", "", "list", "branches", "The branches"),
			Command("git.grep", "branch_grep", R"({ "pattern": "{{param?question}}", "ref": "HEAD" })", "", "matches", "matches",
				"Searches the branch's text (param: a regular expression)"),
			Node("pr.context", "NodeGatherContext", { { "branch", "{{question}}" }, { "depth", "{{param}}" }, { "flow", "Review" }, { "output", "{{out}}" } },
				"", "packet", "packet", "The pull request packet with Gather Context (param: small or full)", "small"),
			Command("pr.story", "story_check", R"({ "branch": "{{question}}" })", "", "story", "story", "The branch against its story's acceptance criteria"),
			Command("pr.draft", "pr_draft", R"({ "branch": "{{question}}" })", "", "draft", "draft", "A pull request title and description from facts, no model"),
			Command("ado.pr", "ado_pr", R"({ "id": 0, "branch": "{{question}}" })", "", "pr", "pr", "The pull request from the Azure DevOps copy: checklist, stories, threads"),
			// The code, from the index
			Command("ts.parse", "review_changes", "{ " + head + R"(, "format": "json" })", "diff", "ast", "symbols",
				"The changed functions and symbols of the branch, from the tree-sitter index"),
			Command("ts.query", "static_checks", R"({ "checks": {{param.list}}, "level": 1 })", "diff,changes,ast,file,text", "findings", "findings",
				"Static checks by group or id, + between several (risky, concurrency, size, headers, hygiene, perf, rules)", "perf"),
			Command("code.read", "read_symbol", R"({ "symbol": "{{param?question}}" })", "", "code", "code", "The code of a function or class (param: its name)"),
			Command("code.callers", "callers", R"({ "symbol": "{{param?question}}" })", "", "callers", "callers", "Who calls a function"),
			Command("code.callees", "callees", R"({ "symbol": "{{param?question}}" })", "", "callees", "callees", "What a function calls"),
			Command("code.family", "class_hierarchy", R"({ "class": "{{param?question}}" })", "", "family", "family", "A class's bases, derived classes and methods"),
			Command("code.find", "find_text", R"({ "pattern": "{{param?question}}" })", "", "matches", "matches", "Searches the code's text (param: a regular expression)"),
			Command("code.search", "search_symbols", R"({ "query": "{{param?question}}" })", "", "symbols", "symbols", "Finds functions and classes by name"),
			Command("code.ask", "ask", R"({ "question": "{{param?question}}" })", "", "text", "found", "Answers from the index alone, without a model"),
			Command("code.view", "explain_view", R"({ "view": "{{param}}", "target": "{{question}}" })", "", "view", "view",
				"A picture of the code: module_map, call_flow, impact, class_tree, include_cycles, file_impact", "module_map"),
			Command("code.file", "file_overview", R"({ "path": "{{param?file.path}}" })", "any", "text", "overview",
				"A file's symbols, its includes and who includes it (param: the path; in each.file the item)"),
			Command("atlas.slots", "atlas_slots", R"({ "scope": "{{param}}" })", "", "slots", "slots", "The Atlas places to write and their facts", "repository"),
			Command("memory.recall", "recall", R"({ "query": "{{param?question}}" })", "", "memory", "memory", "What was remembered about the repository"),
			// Tests
			Command("test.static", "static_checks", R"({ "checks": {{param.list}}, "level": 1 })", "", "findings", "findings",
				"Static checks on the whole repository (param: groups or ids; empty: level 1)"),
			Command("test.static.file", "static_checks", R"({ "paths": [ "{{file.path}}" ], "checks": {{param.list}} })", "file", "findings", "findings",
				"Static checks on the file of an each.file round"),
			Command("test.baseline", "static_checks", R"({ "baseline": "{{param}}" })", "", "findings", "baseline",
				"Static checks compared with a branch's baseline (param: the branch)", "master"),
			Command("test.list", "test_list", "{}", "", "tests", "tests", "The integration suites and their tests"),
			Command("test.history", "test_history", R"({ "suite": "{{param}}" })", "", "history", "history", "The last runs of a suite (param: the suite)"),
			Command("test.stats", "test_stats", R"({ "suite": "{{param}}" })", "", "stats", "stats", "Pass rate, flaky tests and timing (param: the suite)"),
			Node("test.run", "NodeRunSuite", { { "suite", "{{param}}" }, { "output", "{{out}}" } }, "", "report", "testRun",
				"Runs an approved integration suite (param: the suite)"),
			Node("nightly.step", "NodeNightlyStep", { { "step", "{{param}}" }, { "output", "{{out}}" } }, "", "text", "nightly",
				"Runs one step of the Nightly check (param: build, suites, static, scale or report)", "build"),
			Node("apace.probe", "NodeProbe", { { "expect", "{{param}}" }, { "output", "{{out}}" } }, "", "text", "environment",
				"Where APACE runs: simulation or test bench", "any"),
			// A model (needs one connected; skipped in an offline dry run)
			Node("prompt", "NodePromptParts", { { "header", "{{param.1}}" }, { "cards", "{{param.2}}" }, { "footer", "{{param.3}}" }, { "output", "{{out}}" } },
				"any", "prompt", "prompt", "The prompt from parts by id, no model (param: header/cards/footer, e.g. review.strict/pr.small/list)",
				"review.strict/pr.small/list"),
			Node("llm.prompt", "NodePrompt", { { "instructions", "{{param.part}}" }, { "prompt", "{{in}}" }, { "output", "{{out}}" }, { "maxTokens", "2048" } },
				"any", "answer", "answer", "Asks a model once with the text before it (param: a header part id, or the instructions)", "Answer briefly and exactly."),
			Node("llm.summarize", "NodeSummarize", { { "text", "{{in}}" }, { "output", "{{out}}" } }, "any", "text", "summary", "Shortens the text with a model"),
			Node("agent", "NodeAgent", { { "provider", "{{param}}" }, { "inputs", "question\n{{in.name}}" }, { "output", "{{out}}" } }, "any", "answer", "answer",
				"A model with the read-only code tools (param: small, standard or strong)"),
			Node("agent.loop", "NodeAgentLoop", { { "taskFrom", "question" }, { "contextFrom", "{{in.name}}" }, { "maxSteps", "{{param}}" }, { "resultTo", "{{out}}" }, { "model", "stub" } },
				"any", "text", "result", "Works on the question in checked steps with retries; asks you when they run out (param: most steps; the stub model plans and checks offline)", "6"),
			// A person
			Node("human.approve", "NodeApproval", { { "value", "{{in.name}}" } }, "any", "", "", "Waits for a person to approve what the step before wrote"),
			Node("human.ask", "NodeAsk", { { "question", "{{param}}" }, { "output", "{{out}}" } }, "", "text", "reply", "Asks the person (param: the question)",
				"What should the next step use?"),
			Node("human.show", "NodeShow", { { "title", "{{param}}" }, { "text", "{{in}}" } }, "any", "", "", "Shows the text before it as a card", "Result"),
			// Posting (an approval comes first; RedSquirrel puts it in the outbox, a person posts it)
			Node("ado.pr_comment", "NodePostComment", { { "kind", "comment" }, { "text", "{{in}}" } }, "any", "", "", "A comment for the pull request"),
			Node("ado.reply", "NodePostComment", { { "kind", "reply" }, { "text", "{{in}}" } }, "any", "", "", "Replies to the pull request's threads"),
			Node("ado.pr_description", "NodePostComment", { { "kind", "description" }, { "text", "{{in}}" } }, "any", "", "", "The pull request's description"),
			// Values and reports
			Node("value", "NodeValue", { { "output", "{{out}}" }, { "text", "{{param}}" } }, "", "text", "text", "Writes a text ({{name}} filled in)"),
			Node("collect", "NodeValue", { { "output", "{{out}}" }, { "text", "{{out.self}}{{in}}\n\n" } }, "any", "list", "results",
				"Adds the text before it to a list (in a loop: one entry per round)"),
			Command("report.export", "export_report", R"({ "title": "{{param}}", "text": "{{in}}" })", "any", "report", "report",
				"A shareable report file with pictures of the code", "Report"),
			Node("flow", "NodeSubflow", { { "flow", "{{param}}" } }, "any", "", "", "Runs another playbook by its name"),
			Node("merge.step", "NodeMergeStep", { { "step", "{{param}}" } }, "", "", "", "A step of the Merge agent branch playbook (param: check, branch, merge, resolve, commit, build, tests or move)", "check"),
			// Loops (name(body)); the body reads the item
			Loop("each.file", "NodeForEach", { { "from", "{{in.name}}.data" }, { "split", "json" }, { "path", "files" }, { "itemTo", "file" }, { "most", "200" },
				{ "onError", "skip" } }, "diff", "file", "file", "Once per changed file of git.diff (file.path)"),
			Loop("each.finding", "NodeForEach", { { "from", "{{in.name}}.data" }, { "split", "json" }, { "path", "findings" }, { "itemTo", "finding" },
				{ "most", "200" }, { "onError", "skip" } }, "findings", "finding", "finding", "Once per finding (finding.path, finding.line, finding.message)"),
			Loop("each.line", "NodeForEach", { { "from", "{{param?in.name}}" }, { "itemTo", "item" } }, "any", "text", "item", "Once per line of a value"),
			Loop("each.tag", "NodeForEach", { { "from", "{{param?in.name}}" }, { "itemTo", "tag" }, { "most", "50" } }, "any", "tag", "tag", "Once per tag (one per line)"),
			Loop("each.commit", "NodeForEach", { { "from", "{{param?in.name}}" }, { "itemTo", "commit" } }, "any", "commit", "commit", "Once per commit (one per line)"),
			Loop("each.test", "NodeForEach", { { "from", "{{param?in.name}}" }, { "itemTo", "test" } }, "any", "test", "test", "Once per test case (one per line)"),
			Loop("repeat", "NodeRepeat", { { "times", "{{param}}" } }, "", "text", "round", "The body a number of times (param)", "3"),
			Loop("while", "NodeWhile", { { "condition", "{{param}}" } }, "", "text", "round", "The body while a condition holds (param)", "status != done"),
		};
		for (CatalogStep& step : steps)
		{
			step.posts = step.nodeType == "NodePostComment";
			step.needsModel = step.nodeType == "NodePrompt" || step.nodeType == "NodeSummarize" || step.nodeType == "NodeAgent";
		}
	}

	const CatalogStep* FlowCatalog::Find(const std::string& name) const
	{
		const auto found = std::find_if(steps.begin(), steps.end(), [&](const CatalogStep& step) { return step.name == name; });
		return (found == steps.end() ? nullptr : &*found);
	}

	void FlowCatalog::Add(CatalogStep step)
	{
		const auto found = std::find_if(steps.begin(), steps.end(), [&](const CatalogStep& known) { return known.name == step.name; });
		if (found != steps.end())
			*found = std::move(step);
		else
			steps.push_back(std::move(step));
	}

	bool FlowCatalog::Accepts(const std::string& accepts, const std::string& kind)
	{
		if (accepts.empty() || kind.empty())
			return true;
		for (const std::string& one : SplitList(accepts, ','))
			if (one == "any" || one == kind)
				return true;
		return false;
	}

	std::string FlowCatalog::Table() const
	{
		std::string table = "| Step | Node | Reads | Writes | What it does |\n|---|---|---|---|---|\n";
		for (const CatalogStep& step : steps)
			table += "| `" + step.name + "` | " + step.nodeType.substr(4) + " | " + (step.accepts.empty() ? "-" : step.accepts) + " | " +
				(!step.itemKind.empty() ? "each " + step.itemKind : step.writes.empty() ? "-" : step.writes) + " | " + step.summary +
				(step.needsModel ? " (needs a model)" : "") + (step.posts ? " (an approval first)" : "") + " |\n";
		return table;
	}

	void SetPromptPartResolver(std::function<std::optional<std::string>(const std::string& id)> resolver)
	{
		std::lock_guard<std::mutex> lock(resolverMutex);
		Resolver() = std::move(resolver);
	}

	const FlowCatalog& DefaultFlowCatalog()
	{
		static const FlowCatalog catalog;
		return catalog;
	}

	void SplitDslStep(const std::string& tag, std::string& name, std::string& param)
	{
		const std::size_t colon = tag.find(':');
		name = tag.substr(0, colon);
		param = colon == std::string::npos ? std::string() : tag.substr(colon + 1);
	}

	const CatalogStep* CatalogStepOf(const FlowNode& node, const FlowCatalog& catalog)
	{
		std::string name;
		std::string param;
		SplitDslStep(node.dslStep, name, param);
		if (const CatalogStep* tagged = catalog.Find(name); tagged != nullptr && tagged->nodeType == node.Type())
			return tagged;
		// Drawn by hand: a Command step by its command, other steps when the type has one catalog step only.
		const CatalogStep* match = nullptr;
		int count = 0;
		for (const CatalogStep& step : catalog.Steps())
		{
			if (step.nodeType != node.Type())
				continue;
			if (node.Type() == "NodeCommand")
			{
				const auto command = step.settings.find("command");
				if (command != step.settings.end() && command->second == node.Text("command"))
					return &step;
				continue;
			}
			match = &step;
			++count;
		}
		return (count == 1 ? match : nullptr);
	}

	DslImport FlowFromDsl(const FlowRegistry& registry, const std::string& text, const FlowCatalog& catalog)
	{
		DslImport imported;
		std::string error;
		const DslSequence sequence = ParseFlowDsl(text, error);
		if (!error.empty())
		{
			imported.problems.push_back("Not a playbook line: " + error);
			return imported;
		}
		imported.flow = std::make_unique<FlowGraph>(registry);
		if (FlowNode* start = imported.flow->Find(kStartNodeId))
			if (NodeProperty* asks = start->Property("asks"))
				asks->value = "branch";
		Builder builder(*imported.flow, registry, catalog, imported.problems);
		Flowing flowing;
		const std::vector<Tail> ends = builder.Sequence(sequence, { { kStartNodeId, kPin1 } }, flowing, kEndNodeId);
		for (const Tail& tail : ends)
			imported.flow->Connect(tail.node, tail.pin, kEndNodeId, kPin1);
		imported.flow->Arrange(210.0f, [](const FlowNode&) { return 72.0f; });
		return imported;
	}

	namespace
	{
		// A step as its type, tag and settings: what the line must bring back.
		std::string Signature(const FlowNode& node)
		{
			std::string text = node.Type() + "|" + node.dslStep;
			for (const NodeProperty& property : node.properties)
				if (!(property.key == "waysIn" && node.Type() == "NodeJoin"))   // the line sets it from the branches it has
					text += "|" + property.key + "=" + property.value;
			return text;
		}
	}

	std::string FlowToDsl(const FlowGraph& flow, std::string& error, const FlowCatalog& catalog, std::vector<std::string>* warnings)
	{
		const FlowNode* start = flow.Find(kStartNodeId);
		const NodeId first = start != nullptr ? PrimaryNext(*start) : 0;
		if (first == 0 || first == kEndNodeId)
		{
			error = "the playbook has no steps";
			return {};
		}
		Exporter exporter(flow, catalog);
		const std::string text = exporter.Chain(first, kEndNodeId, 0);
		error = exporter.error;
		if (!error.empty())
			return {};
		if (warnings != nullptr)
		{
			// Read the line back and name every step whose settings it does not bring back.
			const DslImport again = FlowFromDsl(flow.Registry(), text, catalog);
			std::multiset<std::string> made;
			if (again.flow)
				for (const auto& node : again.flow->Nodes())
					if (node->id != kStartNodeId && node->id != kEndNodeId)
						made.insert(Signature(*node));
			for (const auto& node : flow.Nodes())
			{
				if (node->id == kStartNodeId || node->id == kEndNodeId || node->Type() == "NodeNote")
					continue;
				const auto found = made.find(Signature(*node));
				if (found != made.end())
					made.erase(found);
				else
					warnings->push_back("\"" + node->name + "\": its settings are not all in the one-line form");
			}
		}
		return text;
	}

	NodePlaceholder::NodePlaceholder()
	{
		AddProperty({ "wanted", "Step", PropertyKind::Text, "", {}, "The step name the imported playbook used" });
		AddProperty({ "param", "Parameter", PropertyKind::Text, "", {}, "Its parameter" });
	}

	NodeResult NodePlaceholder::Execute(FlowContext&)
	{
		return NodeResult("\"" + Text("wanted") + "\" is not a known step; map it in the playbook catalog or replace this node");
	}

	std::vector<std::string> NodePlaceholder::Problems() const
	{
		return { "placeholder for the unknown step \"" + Text("wanted") + "\": map it in the playbook catalog or replace it" };
	}
}
