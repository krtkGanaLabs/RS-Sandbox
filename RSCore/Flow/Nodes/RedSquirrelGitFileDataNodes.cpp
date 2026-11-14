#include "RedSquirrelGitFileDataNodes.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

#include <nlohmann/json.hpp>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr std::uintmax_t kMaxReadBytes = 1024 * 1024;
		constexpr std::size_t kMaxGlobFiles = 2000;

		std::vector<std::string> SplitLines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			std::string line;
			while (std::getline(stream, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				if (!line.empty())
					lines.push_back(line);
			}
			return lines;
		}

		std::string JoinLines(const std::vector<std::string>& lines, const std::string& separator = "\n")
		{
			std::string text;
			for (std::size_t index = 0; index < lines.size(); ++index)
			{
				if (index > 0)
					text += separator;
				text += lines[index];
			}
			return text;
		}

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		// A context value by the key a setting names; null when the setting or the value is missing.
		const std::string* ValueOf(const FlowContext& context, const std::string& key)
		{
			if (key.empty())
				return nullptr;
			const auto found = context.values.find(key);
			return (found == context.values.end() ? nullptr : &found->second);
		}

		void Put(FlowContext& context, const std::string& key, const std::string& value)
		{
			if (!key.empty())
				context.values[key] = value;
		}

		// The repository folder, or why there is none.
		bool RepositoryRoot(const FlowContext& context, fs::path& root, std::string& error)
		{
			if (context.services == nullptr || context.services->root.empty())
			{
				error = "no repository folder is open";
				return false;
			}
			root = context.services->root;
			return true;
		}

		// A path inside the root: relative paths start at the root; anything that leaves it is refused.
		bool ResolveInside(const fs::path& root, const std::string& text, fs::path& resolved, std::string& error)
		{
			if (Trimmed(text).empty())
			{
				error = "no path given";
				return false;
			}
			std::error_code code;
			const fs::path given = FromUtf8(text);
			const fs::path full = given.is_absolute() ? given : (root / given);
			const fs::path canonical = fs::weakly_canonical(full, code);
			const fs::path canonicalRoot = fs::weakly_canonical(root, code);
			const fs::path relative = canonical.lexically_relative(canonicalRoot);
			if (relative.empty() || *relative.begin() == ".." || relative == ".")
			{
				error = "'" + text + "' is outside the repository folder";
				return false;
			}
			resolved = canonical;
			return true;
		}

		// Runs git in the root; the error carries git's stderr.
		bool RunGit(const FlowContext& context, const std::vector<std::string>& arguments, std::string& output, std::string& error)
		{
			fs::path root;
			if (!RepositoryRoot(context, root, error))
				return false;
			const ProcessResult result = RunProcess("git", arguments, root, {}, std::chrono::seconds(30), { { "LC_ALL", "C" } }, context.cancel);
			if (!result.Succeeded())
			{
				error = "git " + (arguments.empty() ? std::string() : arguments.front()) + " failed: " +
					Trimmed(result.errors.empty() ? result.output : result.errors);
				if (result.timedOut)
					error = "git timed out";
				return false;
			}
			output = result.output;
			return true;
		}

		NodeProperty Setting(const char* key, const char* label, const char* value, const char* tooltip, PropertyKind kind = PropertyKind::Text)
		{
			return { key, label, kind, value, {}, tooltip };
		}

		// "a.b[0].c" -> steps; a step is a key or an index.
		bool PickPath(const nlohmann::json& root, const std::string& path, nlohmann::json& found, std::string& error)
		{
			const nlohmann::json* current = &root;
			std::size_t position = 0;
			while (position < path.size())
			{
				if (path[position] == '.')
				{
					++position;
					continue;
				}
				if (path[position] == '[')
				{
					const std::size_t close = path.find(']', position);
					if (close == std::string::npos)
					{
						error = "missing ] in the path";
						return false;
					}
					const std::string digits = path.substr(position + 1, close - position - 1);
					if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos)
					{
						error = "'" + digits + "' is not an index";
						return false;
					}
					const std::size_t index = static_cast<std::size_t>(std::stoul(digits));
					if (!current->is_array() || index >= current->size())
					{
						error = "no item [" + digits + "]";
						return false;
					}
					current = &(*current)[index];
					position = close + 1;
					continue;
				}
				const std::size_t end = path.find_first_of(".[", position);
				const std::string key = path.substr(position, end == std::string::npos ? std::string::npos : end - position);
				if (!current->is_object() || !current->contains(key))
				{
					error = "no key '" + key + "'";
					return false;
				}
				current = &(*current)[key];
				position = (end == std::string::npos ? path.size() : end);
			}
			found = *current;
			return true;
		}

		// * and ? inside one path segment.
		bool WildcardMatch(const std::string& pattern, const std::string& text)
		{
			std::size_t patternIndex = 0;
			std::size_t textIndex = 0;
			std::size_t starIndex = std::string::npos;
			std::size_t starText = 0;
			while (textIndex < text.size())
			{
				if (patternIndex < pattern.size() && (pattern[patternIndex] == '?' || pattern[patternIndex] == text[textIndex]))
				{
					++patternIndex;
					++textIndex;
				}
				else if (patternIndex < pattern.size() && pattern[patternIndex] == '*')
				{
					starIndex = patternIndex++;
					starText = textIndex;
				}
				else if (starIndex != std::string::npos)
				{
					patternIndex = starIndex + 1;
					textIndex = ++starText;
				}
				else
					return false;
			}
			while (patternIndex < pattern.size() && pattern[patternIndex] == '*')
				++patternIndex;
			return (patternIndex == pattern.size());
		}

		std::vector<std::string> Segments(const std::string& path)
		{
			std::vector<std::string> segments;
			std::string current;
			for (const char letter : path)
			{
				if (letter == '/' || letter == '\\')
				{
					if (!current.empty())
						segments.push_back(current);
					current.clear();
				}
				else
					current += letter;
			}
			if (!current.empty())
				segments.push_back(current);
			return segments;
		}

		// ** matches any number of folders (also none).
		bool GlobMatch(const std::vector<std::string>& pattern, std::size_t patternIndex, const std::vector<std::string>& path, std::size_t pathIndex)
		{
			if (patternIndex == pattern.size())
				return (pathIndex == path.size());
			if (pattern[patternIndex] == "**")
			{
				for (std::size_t skip = pathIndex; skip <= path.size(); ++skip)
					if (GlobMatch(pattern, patternIndex + 1, path, skip))
						return true;
				return false;
			}
			return (pathIndex < path.size() && WildcardMatch(pattern[patternIndex], path[pathIndex]) &&
				GlobMatch(pattern, patternIndex + 1, path, pathIndex + 1));
		}

		std::string Unescaped(const std::string& text)
		{
			std::string result;
			for (std::size_t index = 0; index < text.size(); ++index)
			{
				if (text[index] == '\\' && index + 1 < text.size() && (text[index + 1] == 'n' || text[index + 1] == 't'))
				{
					result += (text[index + 1] == 'n' ? '\n' : '\t');
					++index;
				}
				else
					result += text[index];
			}
			return result;
		}

		NodeResult NoValue(const std::string& key)
		{
			return NodeResult("no value named '" + key + "'");
		}
	}

	// ---- Git --------------------------------------------------------------------------------------------------

	NodeGitStatus::NodeGitStatus()
	{
		AddProperty(Setting("branchTo", "Branch to", "git_branch", "Value that gets the branch name"));
		AddProperty(Setting("filesTo", "Changed files to", "git_changed", "Value that gets the changed files, one per line"));
		AddProperty(Setting("cleanTo", "Clean to", "git_clean", "Value that gets true when nothing is changed"));
	}

	NodeResult NodeGitStatus::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		std::string output;
		std::string error;
		if (!RunGit(context, { "status", "--porcelain", "-b" }, output, error))
			return error;
		std::string branch;
		std::vector<std::string> files;
		for (const std::string& line : SplitLines(output))
		{
			if (line.rfind("## ", 0) == 0)
			{
				branch = line.substr(3);
				const std::string noCommits = "No commits yet on ";
				if (branch.rfind(noCommits, 0) == 0)
					branch = branch.substr(noCommits.size());
				branch = branch.substr(0, std::min(branch.find("..."), branch.find(' ')));
			}
			else if (line.size() > 3)
			{
				std::string file = line.substr(3);
				const std::size_t arrow = file.find(" -> ");
				files.push_back(arrow == std::string::npos ? file : file.substr(arrow + 4));
			}
		}
		Put(context, Text("branchTo"), branch);
		Put(context, Text("filesTo"), JoinLines(files));
		Put(context, Text("cleanTo"), files.empty() ? "true" : "false");
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeGitStatus::Simulate(FlowContext& context)
	{
		Put(context, Text("branchTo"), "dry-run");
		Put(context, Text("filesTo"), "");
		Put(context, Text("cleanTo"), "true");
		return NodeResult(NodeState::Done);
	}

	NodeGitChangedFiles::NodeGitChangedFiles()
	{
		AddProperty(Setting("base", "Base", "origin/master", "The branch or commit to compare with (base...HEAD)"));
		AddProperty(Setting("into", "Files to", "changed_files", "Value that gets the files, one per line"));
	}

	NodeResult NodeGitChangedFiles::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		std::string output;
		std::string error;
		const std::string base = Text("base").empty() ? "origin/master" : Text("base");
		if (!RunGit(context, { "diff", "--name-only", "--diff-filter=ACMR", base + "...HEAD" }, output, error))
			return error;
		Put(context, Text("into"), JoinLines(SplitLines(output)));
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeGitChangedFiles::Simulate(FlowContext& context)
	{
		Put(context, Text("into"), "");
		return NodeResult(NodeState::Done);
	}

	NodeGitDiff::NodeGitDiff()
	{
		AddProperty(Setting("from", "Files from", "changed_files", "Value holding the files to diff, one per line; missing or empty: all"));
		AddProperty(Setting("base", "Base", "", "Empty: working tree against HEAD. Else: base...HEAD"));
		AddProperty(Setting("into", "Diff to", "diff", "Value that gets the diff"));
	}

	NodeResult NodeGitDiff::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		std::vector<std::string> arguments = { "diff", Text("base").empty() ? std::string("HEAD") : (Text("base") + "...HEAD"), "--" };
		const std::string* files = ValueOf(context, Text("from"));
		if (files != nullptr)
			for (const std::string& file : SplitLines(*files))
				arguments.push_back(file);
		std::string output;
		std::string error;
		if (!RunGit(context, arguments, output, error))
			return error;
		Put(context, Text("into"), output);
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeGitDiff::Simulate(FlowContext& context)
	{
		Put(context, Text("into"), "");
		return NodeResult(NodeState::Done);
	}

	NodeGitLog::NodeGitLog()
	{
		AddProperty(Setting("count", "Count", "20", "How many commits at most", PropertyKind::Number));
		AddProperty(Setting("range", "Range", "", "Optional, e.g. origin/master..HEAD"));
		AddProperty(Setting("into", "Log to", "git_log", "Value that gets one 'hash subject' line per commit"));
	}

	NodeResult NodeGitLog::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		std::vector<std::string> arguments = { "log", "-n", std::to_string(std::max(1, Number("count", 20))), "--format=%h %s" };
		if (!Trimmed(Text("range")).empty())
			arguments.push_back(Trimmed(Text("range")));
		std::string output;
		std::string error;
		if (!RunGit(context, arguments, output, error))
			return error;
		Put(context, Text("into"), JoinLines(SplitLines(output)));
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeGitLog::Simulate(FlowContext& context)
	{
		Put(context, Text("into"), "");
		return NodeResult(NodeState::Done);
	}

	// ---- Files ------------------------------------------------------------------------------------------------

	NodeFileRead::NodeFileRead()
	{
		AddProperty(Setting("from", "Path from", "", "Value holding the path; empty or missing: the Path setting"));
		AddProperty(Setting("path", "Path", "", "A path in the repository; {{name}} is replaced by that value"));
		AddProperty(Setting("into", "Text to", "file_text", "Value that gets the file's text"));
	}

	NodeResult NodeFileRead::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		fs::path root;
		std::string error;
		if (!RepositoryRoot(context, root, error))
			return error;
		const std::string* given = ValueOf(context, Text("from"));
		const std::string pathText = Trimmed((given != nullptr && !given->empty()) ? *given : FillValues(Text("path"), context.values));
		fs::path file;
		if (!ResolveInside(root, pathText, file, error))
			return error;
		std::error_code code;
		if (!fs::is_regular_file(file, code))
			return ("'" + pathText + "' is not a file");
		const std::uintmax_t size = fs::file_size(file, code);
		if (size > kMaxReadBytes)
			return ("'" + pathText + "' is larger than 1 MB");
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return ("'" + pathText + "' cannot be opened");
		std::ostringstream content;
		content << stream.rdbuf();
		Put(context, Text("into"), content.str());
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeFileRead::Simulate(FlowContext& context)
	{
		Put(context, Text("into"), "");
		return NodeResult(NodeState::Done);
	}

	NodeFileGlob::NodeFileGlob()
	{
		AddProperty(Setting("pattern", "Pattern", "src/**/*.cpp", "* and ? inside a name, ** for any folders; {{name}} is replaced by that value"));
		AddProperty(Setting("into", "Files to", "files", "Value that gets the files, one per line"));
	}

	NodeResult NodeFileGlob::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		fs::path root;
		std::string error;
		if (!RepositoryRoot(context, root, error))
			return error;
		const std::vector<std::string> pattern = Segments(FillValues(Text("pattern"), context.values));
		if (pattern.empty())
			return "no pattern given";
		std::vector<std::string> matches;
		std::error_code code;
		fs::recursive_directory_iterator iterator(root, fs::directory_options::skip_permission_denied, code);
		for (; !code && iterator != fs::recursive_directory_iterator(); iterator.increment(code))
		{
			if (context.Cancelled())
				return NodeState::Error;
			const fs::path& entry = iterator->path();
			if (entry.filename() == ".git")
			{
				iterator.disable_recursion_pending();
				continue;
			}
			std::error_code typeCode;
			if (!iterator->is_regular_file(typeCode))
				continue;
			const std::string relative = ToUtf8(entry.lexically_relative(root).generic_string());
			if (GlobMatch(pattern, 0, Segments(relative), 0))
				matches.push_back(relative);
		}
		std::sort(matches.begin(), matches.end());
		if (matches.size() > kMaxGlobFiles)
			matches.resize(kMaxGlobFiles);
		Put(context, Text("into"), JoinLines(matches));
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeFileGlob::Simulate(FlowContext& context)
	{
		Put(context, Text("into"), "");
		return NodeResult(NodeState::Done);
	}

	NodeFileWrite::NodeFileWrite()
	{
		AddProperty(Setting("pathFrom", "Path from", "", "Value holding the path; empty or missing: the Path setting"));
		AddProperty(Setting("path", "Path", "", "A path in the repository; {{name}} is replaced by that value"));
		AddProperty(Setting("from", "Text from", "file_text", "Value holding the text to write"));
	}

	NodeResult NodeFileWrite::Execute(FlowContext& context)
	{
		if (context.dryRun)
			return *Simulate(context);
		fs::path root;
		std::string error;
		if (!RepositoryRoot(context, root, error))
			return error;
		const std::string* given = ValueOf(context, Text("pathFrom"));
		const std::string pathText = Trimmed((given != nullptr && !given->empty()) ? *given : FillValues(Text("path"), context.values));
		fs::path file;
		if (!ResolveInside(root, pathText, file, error))
			return error;
		const std::string* text = ValueOf(context, Text("from"));
		if (text == nullptr)
			return NoValue(Text("from"));
		std::error_code code;
		fs::create_directories(file.parent_path(), code);
		std::ofstream stream(file, std::ios::binary | std::ios::trunc);
		if (!stream)
			return ("'" + pathText + "' cannot be written");
		stream << *text;
		stream.flush();
		if (!stream)
			return ("writing '" + pathText + "' failed");
		return NodeState::Done;
	}

	std::optional<NodeResult> NodeFileWrite::Simulate(FlowContext&)
	{
		return NodeResult(NodeState::Done);   // never writes in a dry run
	}

	// ---- Data -------------------------------------------------------------------------------------------------

	NodeTemplate::NodeTemplate()
	{
		AddProperty(Setting("template", "Template", "", "{{name}} is replaced by that value", PropertyKind::MultilineText));
		AddProperty(Setting("into", "Text to", "text", "Value that gets the filled text"));
	}

	NodeResult NodeTemplate::Execute(FlowContext& context)
	{
		Put(context, Text("into"), FillValues(Text("template"), context.values));
		return NodeState::Done;
	}

	NodeJsonPick::NodeJsonPick()
	{
		AddProperty(Setting("from", "Json from", "json", "Value holding the JSON text"));
		AddProperty(Setting("path", "Path", "", "Like a.b[0].c; empty: the whole JSON"));
		AddProperty(Setting("into", "Value to", "value", "Value that gets the picked value"));
	}

	NodeResult NodeJsonPick::Execute(FlowContext& context)
	{
		const std::string* source = ValueOf(context, Text("from"));
		if (source == nullptr)
			return NoValue(Text("from"));
		const nlohmann::json document = nlohmann::json::parse(*source, nullptr, false);
		if (document.is_discarded())
			return ("'" + Text("from") + "' is not valid JSON");
		nlohmann::json found;
		std::string error;
		if (!PickPath(document, Trimmed(FillValues(Text("path"), context.values)), found, error))
			return error;
		Put(context, Text("into"), found.is_string() ? found.get<std::string>() : found.dump());
		return NodeState::Done;
	}

	NodeListMap::NodeListMap()
	{
		AddProperty(Setting("from", "List from", "files", "Value holding the list, one item per line"));
		AddProperty(Setting("template", "Template", "{{item}}", "Applied to every item; {{item}} is the item, other {{name}} are values"));
		AddProperty(Setting("into", "List to", "list", "Value that gets the new list"));
	}

	NodeResult NodeListMap::Execute(FlowContext& context)
	{
		const std::string* source = ValueOf(context, Text("from"));
		if (source == nullptr)
			return NoValue(Text("from"));
		std::map<std::string, std::string> values = context.values;
		std::vector<std::string> mapped;
		for (const std::string& item : SplitLines(*source))
		{
			values["item"] = item;
			mapped.push_back(FillValues(Text("template"), values));
		}
		Put(context, Text("into"), JoinLines(mapped));
		return NodeState::Done;
	}

	NodeListFilter::NodeListFilter()
	{
		AddProperty(Setting("from", "List from", "files", "Value holding the list, one item per line"));
		AddProperty({ "mode", "Matches by", PropertyKind::Choice, "contains", { "contains", "regex" }, "A text the item contains, or a regular expression it matches somewhere" });
		AddProperty(Setting("pattern", "Pattern", "", "{{name}} is replaced by that value"));
		AddProperty(Setting("not", "Not", "false", "Keep the items that do not match", PropertyKind::Toggle));
		AddProperty(Setting("into", "List to", "list", "Value that gets the kept items"));
	}

	NodeResult NodeListFilter::Execute(FlowContext& context)
	{
		const std::string* source = ValueOf(context, Text("from"));
		if (source == nullptr)
			return NoValue(Text("from"));
		const std::string pattern = FillValues(Text("pattern"), context.values);
		const bool useRegex = (Text("mode") == "regex");
		const bool invert = Toggle("not");
		std::regex expression;
		if (useRegex)
		{
			try
			{
				expression = std::regex(pattern);
			}
			catch (const std::regex_error&)
			{
				return ("'" + pattern + "' is not a valid regular expression");
			}
		}
		std::vector<std::string> kept;
		for (const std::string& item : SplitLines(*source))
		{
			const bool matches = useRegex ? std::regex_search(item, expression) : (item.find(pattern) != std::string::npos);
			if (matches != invert)
				kept.push_back(item);
		}
		Put(context, Text("into"), JoinLines(kept));
		return NodeState::Done;
	}

	std::vector<std::string> NodeListFilter::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("mode") == "regex" && Text("pattern").find("{{") == std::string::npos)
		{
			try
			{
				const std::regex expression(Text("pattern"));
			}
			catch (const std::regex_error&)
			{
				problems.push_back("the pattern is not a valid regular expression");
			}
		}
		return problems;
	}

	NodeListJoin::NodeListJoin()
	{
		AddProperty(Setting("from", "List from", "list", "Value holding the list, one item per line"));
		AddProperty(Setting("separator", "Separator", ", ", "Put between the items; \\n and \\t are understood"));
		AddProperty(Setting("into", "Text to", "text", "Value that gets the joined text"));
	}

	NodeResult NodeListJoin::Execute(FlowContext& context)
	{
		const std::string* source = ValueOf(context, Text("from"));
		if (source == nullptr)
			return NoValue(Text("from"));
		Put(context, Text("into"), JoinLines(SplitLines(*source), Unescaped(Text("separator"))));
		return NodeState::Done;
	}

	// ---- Registration -----------------------------------------------------------------------------------------

	void RegisterGitFileDataNodes(FlowRegistry& registry)
	{
		registry.Register<NodeGitStatus>("Git/Status");
		registry.Register<NodeGitChangedFiles>("Git/ChangedFiles");
		registry.Register<NodeGitDiff>("Git/Diff");
		registry.Register<NodeGitLog>("Git/Log");
		registry.Register<NodeFileRead>("Files/Read");
		registry.Register<NodeFileGlob>("Files/Glob");
		registry.Register<NodeFileWrite>("Files/Write");
		registry.Register<NodeTemplate>("Data/Template");
		registry.Register<NodeJsonPick>("Data/JsonPick");
		registry.Register<NodeListMap>("Data/ListMap");
		registry.Register<NodeListFilter>("Data/ListFilter");
		registry.Register<NodeListJoin>("Data/ListJoin");
	}

	namespace
	{
		DataPortSpec Port(const char* name, const char* label, PortType type, const char* settingKey, bool required, const char* tooltip)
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

		template <class NodeClass>
		NodeSpec Spec(const char* category, const char* name, const char* id, std::vector<DataPortSpec> inputs, std::vector<DataPortSpec> outputs)
		{
			NodeSpec spec;
			spec.category = category;
			spec.type = std::string("Node") + name;
			spec.title = name;
			spec.id = id;
			spec.summary = std::string(NodeClass::typeSummary);
			spec.docs = std::string(NodeClass::typeDescription);
			spec.inputs = std::move(inputs);
			spec.outputs = std::move(outputs);
			return spec;
		}
	}

	void RegisterGitFileDataSpecs(NodeSpecRegistry& specs)
	{
		specs.Register(Spec<NodeGitStatus>("Git", "Status", "git.status", {},
			{ Port("branch", "Branch", PortType::Text, "branchTo", false, "The current branch"),
				Port("files", "Changed files", PortType::Files, "filesTo", false, "The changed files, one per line"),
				Port("clean", "Clean", PortType::Bool, "cleanTo", false, "true when nothing is changed") }));
		specs.Register(Spec<NodeGitChangedFiles>("Git", "ChangedFiles", "git.changed_files", {},
			{ Port("files", "Files", PortType::Files, "into", false, "The files changed since the base") }));
		specs.Register(Spec<NodeGitDiff>("Git", "Diff", "git.diff",
			{ Port("files", "Files", PortType::Files, "from", false, "The files to diff; else all") },
			{ Port("diff", "Diff", PortType::Diff, "into", false, "The diff") }));
		specs.Register(Spec<NodeGitLog>("Git", "Log", "git.log", {},
			{ Port("log", "Log", PortType::List, "into", false, "One 'hash subject' line per commit") }));
		specs.Register(Spec<NodeFileRead>("Files", "Read", "files.read",
			{ Port("path", "Path", PortType::Text, "from", false, "The file's path; else the Path setting") },
			{ Port("text", "Text", PortType::Text, "into", false, "The file's text") }));
		specs.Register(Spec<NodeFileGlob>("Files", "Glob", "files.glob", {},
			{ Port("files", "Files", PortType::Files, "into", false, "The matching files, sorted") }));
		specs.Register(Spec<NodeFileWrite>("Files", "Write", "files.write",
			{ Port("path", "Path", PortType::Text, "pathFrom", false, "The file's path; else the Path setting"),
				Port("text", "Text", PortType::Text, "from", true, "The text to write") }, {}));
		specs.Register(Spec<NodeTemplate>("Data", "Template", "data.template", {},
			{ Port("text", "Text", PortType::Text, "into", false, "The filled text") }));
		specs.Register(Spec<NodeJsonPick>("Data", "JsonPick", "data.json_pick",
			{ Port("json", "Json", PortType::Json, "from", true, "The JSON text") },
			{ Port("value", "Value", PortType::Any, "into", false, "The picked value") }));
		specs.Register(Spec<NodeListMap>("Data", "ListMap", "data.list_map",
			{ Port("list", "List", PortType::List, "from", true, "The items") },
			{ Port("list", "List", PortType::List, "into", false, "The mapped items") }));
		specs.Register(Spec<NodeListFilter>("Data", "ListFilter", "data.list_filter",
			{ Port("list", "List", PortType::List, "from", true, "The items") },
			{ Port("list", "List", PortType::List, "into", false, "The kept items") }));
		specs.Register(Spec<NodeListJoin>("Data", "ListJoin", "data.list_join",
			{ Port("list", "List", PortType::List, "from", true, "The items") },
			{ Port("text", "Text", PortType::Text, "into", false, "The joined text") }));
	}
}
