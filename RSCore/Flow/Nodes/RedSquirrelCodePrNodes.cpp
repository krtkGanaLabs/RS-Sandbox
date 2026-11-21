#include "RedSquirrelCodePrNodes.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAnalysisProviders.h"
#include "RedSquirrelAnalysisRunner.h"
#include "RedSquirrelAnalysisSetup.h"
#include "RedSquirrelCodeSearchNode.h"
#include "RedSquirrelCompileDb.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelToolFinder.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kNoCommands = "This playbook needs RedSquirrel's commands; start it from the app or rs";

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return std::string();
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		// The value of a wired input (the context key the "from" setting names), else the node's own setting.
		std::string ReadInput(const FlowNode& node, const FlowContext& context, const char* fromKey, const char* literalKey)
		{
			const std::string key = node.Text(fromKey);
			if (!key.empty())
			{
				const auto found = context.values.find(key);
				if (found != context.values.end() && !Trimmed(found->second).empty())
					return Trimmed(found->second);
			}
			return Trimmed(node.Text(literalKey));
		}

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::size_t start = 0;
			while (start <= text.size())
			{
				const std::size_t end = (std::min)(text.find('\n', start), text.size());
				std::string line = Trimmed(text.substr(start, end - start));
				if (!line.empty())
					lines.push_back(std::move(line));
				start = end + 1;
			}
			return lines;
		}

		std::string JoinLines(const std::vector<std::string>& lines)
		{
			std::string text;
			for (const std::string& line : lines)
				text += (text.empty() ? "" : "\n") + line;
			return text;
		}

		// Relative paths, one per line or as a JSON array; '\\' becomes '/'.
		std::vector<std::string> FilesFrom(const std::string& text)
		{
			std::vector<std::string> files;
			const Json parsed = Json::parse(text, nullptr, false);
			if (parsed.is_array())
			{
				for (const Json& entry : parsed)
					if (entry.is_string() && !Trimmed(entry.get<std::string>()).empty())
						files.push_back(Trimmed(entry.get<std::string>()));
			}
			else
				files = SplitLines(text);
			for (std::string& file : files)
				std::replace(file.begin(), file.end(), '\\', '/');
			return files;
		}

		// Runs one RedSquirrel command as the run's caller. Nothing back on success, else the node's error.
		std::optional<NodeResult> RunCommand(FlowNode& node, FlowContext& context, const std::string& name, const Json& arguments, CommandResult& result)
		{
			const AgentServices* services = context.services;
			if (services == nullptr || services->commands == nullptr)
				return NodeResult(kNoCommands);
			const Command* command = services->commands->Find(name);
			if (command == nullptr)
				return NodeResult("This RedSquirrel has no command '" + name + "'; update it or use a Command node");
			if (command->tier > services->caller.maxTier)
				return NodeResult("'" + name + "' is above what this run may do (" + services->caller.client + ")");
			result = services->commands->Run(name, arguments, services->caller);
			if (services->onToolCall)
				services->onToolCall(node.id, { "", name, arguments }, { result.error.empty() ? result.text : result.error, !result.error.empty() });
			if (!result.error.empty())
				return NodeResult(result.error);
			return std::nullopt;
		}

		// A line of a "No callers found" kind says nothing was found; headings of several names are dropped.
		std::vector<std::string> ListLines(const std::string& text)
		{
			std::vector<std::string> lines;
			for (const std::string& line : SplitLines(text))
			{
				if (line.rfind("## ", 0) == 0 || line.rfind("No ", 0) == 0)
					continue;
				lines.push_back(line);
			}
			return lines;
		}

		NodeResult WriteList(FlowNode& node, FlowContext& context, const std::vector<std::string>& lines)
		{
			context.values[node.Text("into")] = JoinLines(lines);
			return NodeResult(NodeState::Done, kPin1, lines.empty() ? "Nothing found" : std::to_string(lines.size()) + " found");
		}

		bool LooksLikeFile(const std::string& target)
		{
			if (target.find('/') != std::string::npos || target.find('\\') != std::string::npos)
				return true;
			static const char* const suffixes[] = { ".h", ".hpp", ".hh", ".cpp", ".cc", ".cxx", ".c", ".inl", ".ixx" };
			for (const char* suffix : suffixes)
			{
				const std::string tail = suffix;
				if (target.size() > tail.size() && target.compare(target.size() - tail.size(), tail.size(), tail) == 0)
					return true;
			}
			return false;
		}

		int StaticLevelOf(const std::string& group)
		{
			if (group == "style")
				return 2;
			if (group == "other")
				return 3;
			return 1;
		}

		std::string FindingsJson(const StaticRun& run)
		{
			return StaticReportJson(run);
		}

		// The cancel flag as the engines' question.
		std::function<bool()> CancelQuestion(const FlowContext& context)
		{
			return [&context] { return context.Cancelled(); };
		}

		std::string RootOf(const FlowContext& context)
		{
			if (context.services == nullptr || context.services->root.empty())
				return std::string();
			return ToUtf8(context.services->root);
		}

		void SetFindings(FlowNode& node, FlowContext& context, const StaticRun& run)
		{
			context.values[node.Text("into")] = FindingsJson(run);
			context.values[node.Text("countTo")] = std::to_string(run.findings.size());
		}

		std::set<std::string> IdsFrom(const std::string& text)
		{
			std::set<std::string> ids;
			std::string current;
			for (const char letter : text + ",")
			{
				if (letter == ',' || letter == ';' || letter == '\n' || letter == ' ')
				{
					if (!current.empty())
						ids.insert(current);
					current.clear();
				}
				else
					current += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
			}
			return ids;
		}
	}

	// ---- Code/Find ------------------------------------------------------------------------------------------

	NodeCodeFind::NodeCodeFind()
	{
		AddProperty({ "query", "Query", PropertyKind::Text, "", {}, "Names or words, e.g. 'Axis Home'; a wired text wins" });
		AddProperty({ "limit", "At most", PropertyKind::Number, "15", {}, "Up to 50 hits" });
		AddProperty({ "from", "Reads", PropertyKind::Text, "", {}, "The value holding the query (a wire sets it)" });
		AddProperty({ "into", "Writes", PropertyKind::Text, "codeFound", {}, "The value that gets one line per hit: kind name path:line" });
	}

	NodeResult NodeCodeFind::Execute(FlowContext& context)
	{
		const std::string query = ReadInput(*this, context, "from", "query");
		if (query.empty())
			return "Nothing to find: the query is empty";
		CommandResult result;
		if (const auto failed = RunCommand(*this, context, "search_symbols", { { "query", query }, { "limit", (std::clamp)(Number("limit", 15), 1, 50) } }, result))
			return *failed;
		std::vector<std::string> lines;
		if (result.data.is_array())
			for (const Json& hit : result.data)
				lines.push_back(hit.value("kind", std::string()) + " " + hit.value("name", std::string()) + " " + hit.value("path", std::string()) + ":" +
					std::to_string(hit.value("line", 0)));
		else
			lines = ListLines(result.text);
		return WriteList(*this, context, lines);
	}

	std::optional<NodeResult> NodeCodeFind::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "function Axis::Home src/Axis.cpp:120\nclass Axis src/Axis.h:15";
		return NodeResult(NodeState::Done, kPin1, "Simulated: 2 found");
	}

	std::vector<std::string> NodeCodeFind::Problems() const
	{
		if (Text("query").empty() && Text("from").empty())
			return { "no query: write one or wire a text" };
		return {};
	}

	// ---- Code/Callers and Code/Callees ------------------------------------------------------------------------

	namespace
	{
		NodeResult RunSymbolList(FlowNode& node, FlowContext& context, const char* commandName)
		{
			const std::string symbol = ReadInput(node, context, "from", "symbol");
			if (symbol.empty())
				return "Nothing to look up: the symbol is empty";
			CommandResult result;
			if (const auto failed = RunCommand(node, context, commandName, { { "symbol", symbol } }, result))
				return *failed;
			return WriteList(node, context, ListLines(result.text));
		}
	}

	NodeCodeCallers::NodeCodeCallers()
	{
		AddProperty({ "symbol", "Function", PropertyKind::Text, "", {}, "Qualified or short name, e.g. Axis::Home; a wired text wins" });
		AddProperty({ "from", "Reads", PropertyKind::Text, "", {}, "The value holding the symbol (a wire sets it)" });
		AddProperty({ "into", "Writes", PropertyKind::Text, "codeCallers", {}, "The value that gets one caller per line" });
	}

	NodeResult NodeCodeCallers::Execute(FlowContext& context) { return RunSymbolList(*this, context, "callers"); }

	std::optional<NodeResult> NodeCodeCallers::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "Process::Run  src/Process.cpp:88\nMain::Start  src/Main.cpp:30";
		return NodeResult(NodeState::Done, kPin1, "Simulated: 2 found");
	}

	std::vector<std::string> NodeCodeCallers::Problems() const
	{
		if (Text("symbol").empty() && Text("from").empty())
			return { "no function: write one or wire a text" };
		return {};
	}

	NodeCodeCallees::NodeCodeCallees()
	{
		AddProperty({ "symbol", "Function", PropertyKind::Text, "", {}, "Qualified or short name, e.g. Axis::Home; a wired text wins" });
		AddProperty({ "from", "Reads", PropertyKind::Text, "", {}, "The value holding the symbol (a wire sets it)" });
		AddProperty({ "into", "Writes", PropertyKind::Text, "codeCallees", {}, "The value that gets one callee per line" });
	}

	NodeResult NodeCodeCallees::Execute(FlowContext& context) { return RunSymbolList(*this, context, "callees"); }

	std::optional<NodeResult> NodeCodeCallees::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "Axis::SetVelocity  src/Axis.cpp:210\nAxis::WaitInPosition  src/Axis.cpp:260";
		return NodeResult(NodeState::Done, kPin1, "Simulated: 2 found");
	}

	std::vector<std::string> NodeCodeCallees::Problems() const
	{
		if (Text("symbol").empty() && Text("from").empty())
			return { "no function: write one or wire a text" };
		return {};
	}

	// ---- Code/Explain -----------------------------------------------------------------------------------------

	NodeCodeExplain::NodeCodeExplain()
	{
		AddProperty({ "target", "Symbol or file", PropertyKind::Text, "", {}, "A function, a class or a repository path; a wired text wins" });
		AddProperty({ "kind", "Is a", PropertyKind::Choice, "auto", { "auto", "symbol", "file" }, "auto takes a path-like target as a file" });
		AddProperty({ "from", "Reads", PropertyKind::Text, "", {}, "The value holding the target (a wire sets it)" });
		AddProperty({ "into", "Writes", PropertyKind::Text, "codeExplanation", {}, "The value that gets the explanation" });
	}

	NodeResult NodeCodeExplain::Execute(FlowContext& context)
	{
		const std::string target = ReadInput(*this, context, "from", "target");
		if (target.empty())
			return "Nothing to explain: the target is empty";
		const std::string kind = Text("kind");
		const bool isFile = (kind == "file" || (kind != "symbol" && LooksLikeFile(target)));
		CommandResult result;
		if (const auto failed = RunCommand(*this, context, "explain_view",
			{ { "view", isFile ? "file_impact" : "call_flow" }, { "target", target }, { "format", "text" } }, result))
			return *failed;
		context.values[Text("into")] = result.text;
		return NodeResult(NodeState::Done, kPin1);
	}

	std::optional<NodeResult> NodeCodeExplain::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "Axis::Home calls Axis::SetVelocity and Axis::WaitInPosition (simulated).";
		return NodeResult(NodeState::Done, kPin1, "Simulated");
	}

	std::vector<std::string> NodeCodeExplain::Problems() const
	{
		if (Text("target").empty() && Text("from").empty())
			return { "no symbol or file: write one or wire a text" };
		return {};
	}

	// ---- Code/StaticChecks ------------------------------------------------------------------------------------

	NodeCodeStaticChecks::NodeCodeStaticChecks()
	{
		AddProperty({ "group", "Group", PropertyKind::Choice, "team", { "team", "style", "other" },
			"team: essentials and the team's checks. style: adds style checks. other: everything" });
		AddProperty({ "from", "Files from", PropertyKind::Text, "", {}, "The value holding the files, one path per line; empty: the whole repository" });
		AddProperty({ "into", "Findings to", PropertyKind::Text, "staticFindings", {}, "The value that gets the findings as JSON" });
		AddProperty({ "countTo", "Count to", PropertyKind::Text, "staticCount", {}, "The value that gets the number of findings" });
	}

	NodeResult NodeCodeStaticChecks::Execute(FlowContext& context)
	{
		const std::string root = RootOf(context);
		if (root.empty())
			return "This playbook needs a repository; start it from the app or rs";
		std::vector<std::string> wanted;
		const std::string key = Text("from");
		if (!key.empty())
			if (const auto found = context.values.find(key); found != context.values.end())
				wanted = FilesFrom(found->second);
		StaticOptions options;
		options.checks = StaticChecksUpTo(StaticLevelOf(Text("group")));
		options.cancelled = CancelQuestion(context);
		StaticRun run = RunStaticChecks(root, StaticFilesUnder(root, wanted), options);
		if (run.cancelled || context.Cancelled())
			return "Cancelled";
		run.scope = (wanted.empty() ? "Repository" : std::to_string(wanted.size()) + " files");
		SetFindings(*this, context, run);
		return NodeResult(NodeState::Done, kPin1, std::to_string(run.findings.size()) + " findings in " + std::to_string(run.files) + " files");
	}

	std::optional<NodeResult> NodeCodeStaticChecks::Simulate(FlowContext& context)
	{
		StaticRun run;
		run.scope = "Simulated";
		run.findings.push_back(StaticFinding("empty-catch", "src/Axis.cpp", 42, 44, "Axis::Home", "The catch block is empty: the error is swallowed without a trace."));
		SetFindings(*this, context, run);
		return NodeResult(NodeState::Done, kPin1, "Simulated: 1 finding");
	}

	// ---- Code/Analysers ---------------------------------------------------------------------------------------

	NodeCodeAnalysers::NodeCodeAnalysers()
	{
		AddProperty({ "tools", "Tools", PropertyKind::Text, "msvc,clang-tidy", {}, "Which analysers to use: msvc, clang-tidy, cppcheck" });
		AddProperty({ "level", "Level", PropertyKind::Choice, "recommended", { "bugs", "recommended", "full" }, "How much each tool checks" });
		AddProperty({ "from", "Files from", PropertyKind::Text, "", {}, "The value holding the files, one path per line; empty: the whole repository" });
		AddProperty({ "into", "Findings to", PropertyKind::Text, "analysisFindings", {}, "The value that gets the findings as JSON" });
		AddProperty({ "countTo", "Count to", PropertyKind::Text, "analysisCount", {}, "The value that gets the number of findings" });
	}

	NodeResult NodeCodeAnalysers::Execute(FlowContext& context)
	{
		const std::string root = RootOf(context);
		if (root.empty())
			return "This playbook needs a repository; start it from the app or rs";
		StaticRun run;
		run.scope = "Analysers";
		run.root = root;
		const std::set<std::string> wantedIds = IdsFrom(Text("tools"));
		std::vector<ToolInfo> chosen;
		std::string missing;
		for (const ToolInfo& tool : FindAnalysisTools({}, context.cancel))
		{
			if (tool.id != "msvc" && tool.id != "clang-tidy" && tool.id != "cppcheck")
				continue;
			if (wantedIds.count(tool.id) == 0)
				continue;
			if (tool.found)
				chosen.push_back(tool);
			else
				missing += (missing.empty() ? "" : "; ") + tool.id + ": " + tool.why;
		}
		if (context.Cancelled())
			return "Cancelled";
		if (chosen.empty())
		{
			SetFindings(*this, context, run);
			return NodeResult(NodeState::Done, kPin1, "No analysis tool found" + (missing.empty() ? std::string() : " (" + missing + ")") + "; 0 findings", true);
		}

		std::vector<std::string> wanted;
		const std::string key = Text("from");
		if (!key.empty())
			if (const auto found = context.values.find(key); found != context.values.end())
				wanted = FilesFrom(found->second);
		const std::vector<std::string> files = StaticFilesUnder(root, wanted);
		const auto msvc = std::find_if(chosen.begin(), chosen.end(), [](const ToolInfo& tool) { return tool.id == "msvc"; });
		const ProcessEnvironment environment = (msvc != chosen.end() ? CaptureVcvarsEnvironment(*msvc, context.cancel) : ProcessEnvironment());
		const std::vector<std::unique_ptr<AnalysisProvider>> owned = MakeAnalysisProviders(chosen, environment);
		std::vector<const AnalysisProvider*> providers;
		for (const std::unique_ptr<AnalysisProvider>& provider : owned)
			providers.push_back(provider.get());

		CompileDb db = FindCompileDb(root, {});
		if (db.commands.empty())
			db = GuessCompileDb(root, files, msvc != chosen.end(), msvc != chosen.end() ? "cl" : "c++");
		AnalysisRequest request;
		request.root = root;
		request.files = files;
		request.level = AnalysisLevelFrom(Text("level"));
		request.db = &db;
		request.scratchFolder = ToUtf8(std::filesystem::temp_directory_path() / "redsquirrel_flow_analysis");
		std::error_code ignored;
		std::filesystem::create_directories(FromUtf8(request.scratchFolder), ignored);
		request.cancelled = CancelQuestion(context);
		const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr);
		if (outcome.cancelled || context.Cancelled())
			return "Cancelled";
		run.files = static_cast<int>(files.size());
		MergeAnalysisIntoRun(run, outcome, providers);
		SetFindings(*this, context, run);
		return NodeResult(NodeState::Done, kPin1, std::to_string(run.findings.size()) + " findings from " + std::to_string(providers.size()) + " tools");
	}

	std::optional<NodeResult> NodeCodeAnalysers::Simulate(FlowContext& context)
	{
		StaticRun run;
		run.scope = "Simulated";
		run.findings.push_back(StaticFinding("clang-tidy:bugprone-use-after-move", "src/Axis.cpp", 77, 77, "", "Simulated finding"));
		SetFindings(*this, context, run);
		return NodeResult(NodeState::Done, kPin1, "Simulated: 1 finding");
	}

	// ---- PR/BuildPacket ---------------------------------------------------------------------------------------

	NodePrBuildPacket::NodePrBuildPacket()
	{
		AddProperty({ "size", "Size", PropertyKind::Choice, "small", { "small", "full" }, "small: changed code, signatures, types. full: adds call sites, callee bodies, tests, commits" });
		AddProperty({ "branch", "Branch", PropertyKind::Text, "", {}, "The branch of the packet; empty: the checked-out one. Its base comes from the pull request or the git status" });
		AddProperty({ "into", "Writes", PropertyKind::Text, "prPacket", {}, "The value that gets the packet" });
	}

	NodeResult NodePrBuildPacket::Execute(FlowContext& context)
	{
		Json arguments = { { "depth", Text("size") == "full" ? "full" : "small" } };
		if (!Trimmed(Text("branch")).empty())
			arguments["branch"] = Trimmed(Text("branch"));
		CommandResult result;
		if (const auto failed = RunCommand(*this, context, "pr_context", arguments, result))
			return *failed;
		context.values[Text("into")] = (result.text.empty() ? result.data.dump() : result.text);
		return NodeResult(NodeState::Done, kPin1);
	}

	std::optional<NodeResult> NodePrBuildPacket::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "# Packet (simulated)\n\nStory 1000: a small change.\n\n## Diff\n- old\n+ new\n";
		return NodeResult(NodeState::Done, kPin1, "Simulated");
	}

	// ---- PR/CopyToAgent ---------------------------------------------------------------------------------------

	NodePrCopyToAgent::NodePrCopyToAgent()
	{
		AddProperty({ "from", "Reads", PropertyKind::Text, "prPacket", {}, "The value holding the text to hand over (a wire sets it)" });
		AddProperty({ "target", "Target", PropertyKind::Choice, "file", { "clipboard", "file" },
			"Both write .redsquirrel/agent-packet.md; the app copies it to the clipboard from there" });
		AddProperty({ "into", "Path to", PropertyKind::Text, "agentPacketPath", {}, "The value that gets the file's path" });
	}

	NodeResult NodePrCopyToAgent::Execute(FlowContext& context)
	{
		const auto found = context.values.find(Text("from"));
		if (found == context.values.end() || Trimmed(found->second).empty())
			return "Nothing to hand over: the text is empty";
		if (context.services == nullptr || context.services->root.empty())
			return "This playbook needs a repository; start it from the app or rs";
		const std::filesystem::path folder = context.services->root / ".redsquirrel";
		const std::filesystem::path file = folder / "agent-packet.md";
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		if (error || !out)
			return "Could not write " + ToUtf8(file);
		out << found->second;
		out.close();
		if (!out)
			return "Could not write " + ToUtf8(file);
		context.values[Text("into")] = ToUtf8(file);
		return NodeResult(NodeState::Done, kPin1, Text("target") == "clipboard" ? "Saved for the clipboard: " + ToUtf8(file) : "Saved " + ToUtf8(file));
	}

	std::optional<NodeResult> NodePrCopyToAgent::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = ".redsquirrel/agent-packet.md";
		return NodeResult(NodeState::Done, kPin1, "Simulated: nothing written");
	}

	std::vector<std::string> NodePrCopyToAgent::Problems() const
	{
		if (Text("from").empty())
			return { "no text to hand over: name the value or wire a text" };
		return {};
	}

	// ---- Registration -----------------------------------------------------------------------------------------

	void RegisterCodePrNodes(FlowRegistry& registry)
	{
		registry.Register<NodeCodeFind>("Code/Find");
		RegisterCodeSearchNode(registry);
		registry.Register<NodeCodeCallers>("Code/Callers");
		registry.Register<NodeCodeCallees>("Code/Callees");
		registry.Register<NodeCodeExplain>("Code/Explain");
		registry.Register<NodeCodeStaticChecks>("Code/StaticChecks");
		registry.Register<NodeCodeAnalysers>("Code/Analysers");
		registry.Register<NodePrBuildPacket>("PR/BuildPacket");
		registry.Register<NodePrCopyToAgent>("PR/CopyToAgent");
	}

	namespace
	{
		DataPortSpec CodePort(const char* name, const char* label, PortType type, const char* settingKey, bool required, const char* tooltip)
		{
			DataPortSpec port;
			port.name = name;
			port.label = label;
			port.type = type;
			port.settingKey = settingKey;
			port.required = required;
			port.tooltip = tooltip;
			return port;
		}

		std::string Split(const std::string& name, char separator, bool lower)
		{
			std::string split;
			for (std::size_t index = 0; index < name.size(); ++index)
			{
				const unsigned char letter = static_cast<unsigned char>(name[index]);
				if (index > 0 && std::isupper(letter))
					split += separator;
				split += static_cast<char>(lower ? std::tolower(letter) : letter);
			}
			return split;
		}

		template <class NodeClass>
		NodeSpec CodeSpec(const std::string& path, std::vector<DataPortSpec> inputs, std::vector<DataPortSpec> outputs)
		{
			const std::size_t slash = path.rfind('/');
			const std::string name = path.substr(slash + 1);
			NodeSpec spec;
			spec.category = path.substr(0, slash);
			spec.type = "Node" + name;
			spec.title = Split(name, ' ', false);
			spec.id = Split(spec.category, '_', true) + "." + Split(name, '_', true);
			spec.summary = std::string(NodeClass::typeSummary);
			spec.docs = std::string(NodeClass::typeDescription);
			spec.inputs = std::move(inputs);
			spec.outputs = std::move(outputs);
			return spec;
		}
	}

	void RegisterCodePrSpecs(NodeSpecRegistry& specs)
	{
		RegisterCodeSearchSpec(specs);
		specs.Register(CodeSpec<NodeCodeFind>("Code/Find",
			{ CodePort("query", "Query", PortType::Text, "from", false, "Names or words; else the Query setting is used") },
			{ CodePort("hits", "Hits", PortType::List, "into", false, "One line per hit: kind name path:line") }));
		specs.Register(CodeSpec<NodeCodeCallers>("Code/Callers",
			{ CodePort("symbol", "Function", PortType::Text, "from", false, "The function; else the Function setting is used") },
			{ CodePort("callers", "Callers", PortType::List, "into", false, "One caller per line") }));
		specs.Register(CodeSpec<NodeCodeCallees>("Code/Callees",
			{ CodePort("symbol", "Function", PortType::Text, "from", false, "The function; else the Function setting is used") },
			{ CodePort("callees", "Callees", PortType::List, "into", false, "One callee per line") }));
		specs.Register(CodeSpec<NodeCodeExplain>("Code/Explain",
			{ CodePort("target", "Symbol or file", PortType::Text, "from", false, "A function, class or path; else the setting is used") },
			{ CodePort("explanation", "Explanation", PortType::Text, "into", false, "The explanation as text") }));
		specs.Register(CodeSpec<NodeCodeStaticChecks>("Code/StaticChecks",
			{ CodePort("files", "Files", PortType::Files, "from", false, "Files to check; empty: the whole repository") },
			{ CodePort("findings", "Findings", PortType::Findings, "into", false, "The findings as JSON"),
				CodePort("count", "Count", PortType::Number, "countTo", false, "How many findings") }));
		specs.Register(CodeSpec<NodeCodeAnalysers>("Code/Analysers",
			{ CodePort("files", "Files", PortType::Files, "from", false, "Files to analyse; empty: the whole repository") },
			{ CodePort("findings", "Findings", PortType::Findings, "into", false, "The findings as JSON"),
				CodePort("count", "Count", PortType::Number, "countTo", false, "How many findings") }));
		specs.Register(CodeSpec<NodePrBuildPacket>("PR/BuildPacket", {},
			{ CodePort("packet", "Packet", PortType::Text, "into", false, "The PR context packet") }));
		specs.Register(CodeSpec<NodePrCopyToAgent>("PR/CopyToAgent",
			{ CodePort("text", "Text", PortType::Text, "from", true, "The text to hand to the agent") },
			{ CodePort("path", "Path", PortType::Text, "into", false, "Where the packet was saved") }));
	}
}
