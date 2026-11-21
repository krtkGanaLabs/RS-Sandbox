#include "RedSquirrelCodeSearchNode.h"

#include <algorithm>
#include <set>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCodeGrepTool.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return std::string();
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		// The value of a wired input (the context key the "from"-style setting names), else the node's own setting.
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

		DataPortSpec GrepPort(const char* name, const char* label, PortType type, const char* settingKey, bool required, const char* tooltip)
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
	}

	NodeGrep::NodeGrep()
	{
		AddProperty({ "pattern", "Pattern", PropertyKind::Text, "", {}, "The text or regular expression; a wired text wins" });
		AddProperty({ "from", "Reads", PropertyKind::Text, "", {}, "The value holding the pattern (a wire sets it)" });
		AddProperty({ "regex", "Regular expression", PropertyKind::Toggle, "false", {}, "The pattern is a regular expression" });
		AddProperty({ "case", "Match case", PropertyKind::Toggle, "false", {}, "Upper and lower case differ" });
		AddProperty({ "word", "Whole words", PropertyKind::Toggle, "false", {}, "Only whole words match" });
		AddProperty({ "include", "Only files", PropertyKind::Text, "", {}, "Globs separated by commas, e.g. *.cpp, src/**" });
		AddProperty({ "exclude", "Skip files", PropertyKind::Text, "", {}, "Globs separated by commas, e.g. *.json, tests/**" });
		AddProperty({ "maxHits", "At most", PropertyKind::Number, "50", {}, "Up to 200 hits" });
		AddProperty({ "context", "Context lines", PropertyKind::Number, "1", {}, "Lines around a hit in the summary, 0 to 5" });
		AddProperty({ "scope", "Folder", PropertyKind::Text, "", {}, "Only below this folder of the repository; empty is the whole repository" });
		AddProperty({ "scopeFrom", "Folder from", PropertyKind::Text, "", {}, "The value holding the folder (a wire sets it)" });
		AddProperty({ "into", "Writes hits", PropertyKind::Text, "grepHits", {}, "One line per hit: path:line: text" });
		AddProperty({ "jsonTo", "Writes JSON", PropertyKind::Text, "grepHitsJson", {}, "The hits as JSON: path, line, column, text, symbol" });
		AddProperty({ "summaryTo", "Writes summary", PropertyKind::Text, "grepSummary", {}, "The hits grouped by file, for a packet" });
		AddProperty({ "countTo", "Writes count", PropertyKind::Text, "grepCount", {}, "How many hits" });
	}

	NodeResult NodeGrep::Execute(FlowContext& context)
	{
		const std::string pattern = ReadInput(*this, context, "from", "pattern");
		if (pattern.empty())
			return "Nothing to search for: the pattern is empty";
		if (context.Cancelled())
			return "Cancelled";
		if (context.services == nullptr || context.services->root.empty())
			return "This playbook needs a repository folder to search; start it from the app or rs";
		const std::string scope = ReadInput(*this, context, "scopeFrom", "scope");
		Json arguments = { { "pattern", pattern }, { "regex", Toggle("regex") }, { "case", Toggle("case") }, { "word", Toggle("word") },
			{ "include", Text("include") }, { "exclude", Text("exclude") }, { "max_hits", (std::clamp)(Number("maxHits", 50), 1, 200) },
			{ "context", (std::clamp)(Number("context", 1), 0, 5) } };
		if (!scope.empty())
		{
			if (!InsideRoot(context.services->root, scope))
				return "The folder '" + scope + "' is outside the repository";
			std::string folder = scope;
			std::replace(folder.begin(), folder.end(), '\\', '/');
			while (!folder.empty() && folder.back() == '/')
				folder.pop_back();
			// Paths stay relative to the repository, so the scope narrows the include globs.
			grep::SearchQuery given;
			grep::QueryFromArguments({ { "pattern", "x" }, { "include", Text("include") } }, given);
			Json globs = Json::array();
			if (given.includeGlobs.empty())
				globs.push_back(folder + "/**");
			for (const std::string& glob : given.includeGlobs)
				globs.push_back(glob.find('/') == std::string::npos ? folder + "/**/" + glob : folder + "/" + glob);
			arguments["include"] = globs;
		}
		const grep::GrepToolOutput found = grep::RunCodeGrep(context.services->root, arguments, std::chrono::milliseconds(5000), context.cancel, nullptr);
		if (context.Cancelled() || found.result.cancelled)
			return "Cancelled";
		if (found.isError)
			return found.text;
		std::string lines;
		std::set<std::string> files;
		for (const grep::SearchHit& hit : found.result.hits)
		{
			lines += (lines.empty() ? "" : "\n") + hit.path + ":" + std::to_string(hit.line) + ": " + hit.text;
			files.insert(hit.path);
		}
		context.values[Text("into")] = lines;
		context.values[Text("jsonTo")] = grep::HitsToJson(found.result).dump();
		context.values[Text("summaryTo")] = found.text;
		context.values[Text("countTo")] = std::to_string(found.result.hits.size());
		std::string message = (found.result.hits.empty() ? std::string("Nothing found") : std::to_string(found.result.hits.size()) + " hits in " +
			std::to_string(files.size()) + " files");
		if (found.result.truncated)
			message += " (more were left out)";
		return NodeResult(NodeState::Done, kPin1, message, found.result.timedOut);
	}

	std::optional<NodeResult> NodeGrep::Simulate(FlowContext& context)
	{
		context.values[Text("into")] = "src/Axis.cpp:12: void Axis::Home()";
		context.values[Text("jsonTo")] = R"json([{"path":"src/Axis.cpp","line":12,"column":6,"text":"void Axis::Home()","symbol":"Axis::Home"}])json";
		context.values[Text("summaryTo")] = "src/Axis.cpp:12: void Axis::Home()\n  in Axis::Home\n";
		context.values[Text("countTo")] = "1";
		return NodeResult(NodeState::Done, kPin1, "Simulated: 1 hit in 1 files");
	}

	std::vector<std::string> NodeGrep::Problems() const
	{
		if (Text("pattern").empty() && Text("from").empty())
			return { "no pattern: write one or wire a text" };
		return {};
	}

	void RegisterCodeSearchNode(FlowRegistry& registry)
	{
		registry.Register<NodeGrep>("Code/Grep");
	}

	void RegisterCodeSearchSpec(NodeSpecRegistry& specs)
	{
		NodeSpec spec;
		spec.category = "Code";
		spec.type = "NodeGrep";
		spec.title = "Code search";
		spec.id = "code.grep";
		spec.summary = std::string(NodeGrep::typeSummary);
		spec.docs = std::string(NodeGrep::typeDescription);
		spec.inputs = { GrepPort("pattern", "Pattern", PortType::Text, "from", false, "The text or regular expression; else the Pattern setting is used"),
			GrepPort("scope", "Folder", PortType::Text, "scopeFrom", false, "Only below this folder of the repository; else the Folder setting is used") };
		spec.outputs = { GrepPort("hits", "Hits", PortType::List, "into", false, "One line per hit: path:line: text"),
			GrepPort("hitsJson", "Hits (JSON)", PortType::Json, "jsonTo", false, "path, line, column, text and enclosing symbol of each hit"),
			GrepPort("summary", "Summary", PortType::Text, "summaryTo", false, "The hits grouped by file, for a packet"),
			GrepPort("count", "Count", PortType::Number, "countTo", false, "How many hits") };
		specs.Register(std::move(spec));
	}
}
