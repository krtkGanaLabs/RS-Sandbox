#include "RedSquirrelAnalysisProviders.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <regex>
#include <set>
#include <sstream>
#include <tuple>

#include <nlohmann/json.hpp>

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(),
				[](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool StartsWith(const std::string& text, const std::string& prefix)
		{
			return (text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0);
		}

		std::string Slashes(std::string text)
		{
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		// Small hash of the absolute path, hex.
		std::string FileHash(const std::string& file)
		{
			std::ostringstream stream;
			stream << std::hex << std::hash<std::string>{}(file);
			return stream.str();
		}

		std::string SanitisedFileName(const std::string& file)
		{
			std::string name = Slashes(file);
			const size_t slash = name.find_last_of('/');
			if (slash != std::string::npos)
			{
				name = name.substr(slash + 1);
			}
			for (char& letter : name)
			{
				const unsigned char byte = static_cast<unsigned char>(letter);
				if (!std::isalnum(byte) && letter != '.' && letter != '_' && letter != '-')
				{
					letter = '_';
				}
			}
			return name;
		}

		bool WriteText(const fs::path& path, const std::string& text)
		{
			std::error_code error;
			fs::create_directories(path.parent_path(), error);
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			if (!stream)
			{
				return false;
			}
			stream << text;
			return static_cast<bool>(stream);
		}

		// "/I" or "-I" style option of a compile command; '/' only counts for cl-style commands.
		bool IsOptionOf(const std::string& argument, char letter, bool slashAllowed)
		{
			if (argument.size() < 2 || argument[1] != letter)
			{
				return false;
			}
			return (argument[0] == '-' || (slashAllowed && argument[0] == '/'));
		}

		// '/' and '-' options of cl are the same; returns the text after the prefix, or empty.
		std::string ClOption(const std::string& argument)
		{
			if (argument.size() > 1 && (argument[0] == '/' || argument[0] == '-'))
			{
				return argument.substr(1);
			}
			return {};
		}

		bool IsDroppedClOption(const std::string& option)
		{
			static const char* const prefixes[] = { "Fo", "Fd", "Fp", "Fa", "FR", "Yc", "Yu", "MP", "Gm" };
			for (const char* prefix : prefixes)
			{
				if (StartsWith(option, prefix))
				{
					return true;
				}
			}
			return (option == "Zi" || option == "ZI" || option == "showIncludes");
		}

		std::string VsInstallOf(const std::string& clPath)
		{
			const std::string path = Slashes(clPath);
			const size_t position = Lower(path).find("/vc/tools/msvc/");
			if (position == std::string::npos)
			{
				return {};
			}
			return path.substr(0, position);
		}

		class MsvcProvider : public AnalysisProvider
		{
		public:
			MsvcProvider(const ToolInfo& toolInfo, const ProcessEnvironment& environment) : tool(toolInfo), msvcEnvironment(environment) {}

			std::string Id() const override { return "msvc"; }
			std::string Name() const override { return "MSVC Code Analysis"; }
			const ToolInfo& Tool() const override { return tool; }

			std::string CacheKey(AnalysisLevel level) const override
			{
				return ("msvc|" + tool.version + "|" + AnalysisLevelName(level));
			}

			std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel level, const std::string& scratchFolder,
				std::string& why) const override
			{
				if (!command.msvcStyle)
				{
					why = "MSVC Code Analysis needs a cl.exe command; this file is built with " + command.compiler;
					return std::nullopt;
				}
				if (!ScriptsAllowed())
				{
					// cl.exe finds the standard library only through the environment that vcvars (a batch file) sets; with scripts off that
					// environment is only a guess, and every file fails in the library's own headers. Skipped with the reason, the run still finishes.
					why = "MSVC Code Analysis needs the Visual Studio environment, which vcvars (a batch file) sets; Allow scripts is off (Settings > Run APACE)";
					return std::nullopt;
				}
				const std::string vsInstall = VsInstallOf(tool.path);
				if (vsInstall.empty())
				{
					why = "MSVC Code Analysis: cannot find the Visual Studio folder of " + tool.path;
					return std::nullopt;
				}
				const std::string ruleSetFile = Slashes(scratchFolder) + "/redsquirrel-" + AnalysisLevelName(level) + ".ruleset";
				if (!WriteText(fs::path(ruleSetFile), MsvcRuleSetXml(level)))
				{
					why = "MSVC Code Analysis: cannot write " + ruleSetFile;
					return std::nullopt;
				}
				const std::string ruleSetFolder = vsInstall + "/Team Tools/Static Analysis Tools/Rule Sets";
				const std::string clPath = Slashes(tool.path);
				const size_t slash = clPath.find_last_of('/');
				const std::string pluginFolder = (slash == std::string::npos) ? std::string() : clPath.substr(0, slash);
				const std::string sarifFile = Slashes(scratchFolder) + "/" + SanitisedFileName(command.file) + "-" + FileHash(command.file) + ".sarif";

				AnalysisJob job;
				job.program = tool.path;
				job.arguments = MsvcAnalyzeArguments(command, level, sarifFile, ruleSetFile, ruleSetFolder, pluginFolder);
				job.workingDirectory = command.directory;
				job.outputFile = sarifFile;
				job.environment = msvcEnvironment;
				return job;
			}

			std::vector<SarifFinding> ReadOutput(const std::string&, const std::string& outputFileText, const std::string& root) const override
			{
				return ReadSarif(outputFileText, root).findings;
			}

		private:
			ToolInfo tool;
			ProcessEnvironment msvcEnvironment;
		};

		class ClangTidyProvider : public AnalysisProvider
		{
		public:
			explicit ClangTidyProvider(const ToolInfo& toolInfo) : tool(toolInfo) {}

			std::string Id() const override { return "clang-tidy"; }
			std::string Name() const override { return "clang-tidy"; }
			const ToolInfo& Tool() const override { return tool; }

			std::string CacheKey(AnalysisLevel level) const override
			{
				return ("clang-tidy|" + tool.version + "|" + AnalysisLevelName(level));
			}

			std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel level, const std::string& scratchFolder,
				std::string& why) const override
			{
				if (command.file.empty() || command.arguments.empty())
				{
					why = "clang-tidy needs a compile command for this file";
					return std::nullopt;
				}
				if (command.msvcStyle && !ScriptsAllowed())
				{
					// A cl-style command is only understood with the Visual Studio environment that vcvars (a batch file) sets; without it
					// clang-tidy fails on every file in the library's own headers. Skipped with the reason, the run still finishes.
					why = "clang-tidy needs the Visual Studio environment for this cl.exe command, which vcvars (a batch file) sets; Allow scripts is off (Settings > Run APACE)";
					return std::nullopt;
				}
				const std::string dbFolder = Slashes(scratchFolder) + "/" + FileHash(command.file);
				if (!WriteText(fs::path(dbFolder) / "compile_commands.json", OneFileCompileCommands(command)))
				{
					why = "clang-tidy: cannot write the compile database in " + dbFolder;
					return std::nullopt;
				}
				AnalysisJob job;
				job.program = tool.path;
				job.arguments = ClangTidyArguments(command, level, dbFolder);
				job.workingDirectory = command.directory;
				return job;
			}

			std::vector<SarifFinding> ReadOutput(const std::string& stdoutText, const std::string&, const std::string& root) const override
			{
				return ParseClangTidyOutput(stdoutText, root, tool.version);
			}

		private:
			ToolInfo tool;
		};

		class CppcheckProvider : public AnalysisProvider
		{
		public:
			explicit CppcheckProvider(const ToolInfo& toolInfo) : tool(toolInfo) {}

			std::string Id() const override { return "cppcheck"; }
			std::string Name() const override { return "Cppcheck"; }
			const ToolInfo& Tool() const override { return tool; }

			std::string CacheKey(AnalysisLevel level) const override
			{
				return ("cppcheck|" + tool.version + "|" + AnalysisLevelName(level));
			}

			std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel level, const std::string& scratchFolder,
				std::string& why) const override
			{
				if (command.file.empty())
				{
					why = "Cppcheck needs a source file";
					return std::nullopt;
				}
				std::error_code error;
				fs::create_directories(fs::path(scratchFolder), error);
				const std::string sarifFile = Slashes(scratchFolder) + "/" + SanitisedFileName(command.file) + "-" + FileHash(command.file) + ".sarif";
				AnalysisJob job;
				job.program = tool.path;
				job.arguments = CppcheckArguments(command, level, sarifFile);
				job.workingDirectory = command.directory;
				job.outputFile = sarifFile;
				return job;
			}

			std::vector<SarifFinding> ReadOutput(const std::string&, const std::string& outputFileText, const std::string& root) const override
			{
				return ReadSarif(outputFileText, root).findings;
			}

		private:
			ToolInfo tool;
		};
	}

	std::string AnalysisLevelName(AnalysisLevel level)
	{
		switch (level)
		{
		case AnalysisLevel::Bugs:
			return "bugs";
		case AnalysisLevel::Full:
			return "full";
		case AnalysisLevel::Recommended:
			break;
		}
		return "recommended";
	}

	AnalysisLevel AnalysisLevelFrom(const std::string& name)
	{
		const std::string lowered = Lower(name);
		if (lowered == "bugs")
		{
			return AnalysisLevel::Bugs;
		}
		if (lowered == "full")
		{
			return AnalysisLevel::Full;
		}
		return AnalysisLevel::Recommended;
	}

	std::vector<std::string> MsvcAnalyzeArguments(const FileCommand& command, AnalysisLevel level, const std::string& sarifFile,
		const std::string& ruleSetFile, const std::string& ruleSetFolder, const std::string& pluginFolder)
	{
		std::vector<std::string> arguments;
		bool hasCompileOnly = false;
		for (size_t index = 1; index < command.arguments.size(); ++index)
		{
			const std::string& argument = command.arguments[index];
			const std::string option = ClOption(argument);
			if (option == "c")
			{
				hasCompileOnly = true;
			}
			if (StartsWith(option, "Yu"))
			{
				// Precompiled header use becomes a forced include of the header itself.
				const std::string header = option.substr(2);
				if (!header.empty())
				{
					arguments.push_back("/FI" + header);
				}
				continue;
			}
			if (IsDroppedClOption(option))
			{
				continue;
			}
			arguments.push_back(argument);
		}
		if (!hasCompileOnly)
		{
			arguments.push_back("/c");
		}
		arguments.push_back("/analyze");
		arguments.push_back("/analyze:only");
		arguments.push_back("/analyze:quiet");
		arguments.push_back("/analyze:log:format:sarif");
		arguments.push_back("/analyze:log");   // the file name is its own argument
		arguments.push_back(sarifFile);
		arguments.push_back("/analyze:ruleset");
		arguments.push_back(ruleSetFile);
		arguments.push_back("/analyze:rulesetdirectory");
		arguments.push_back(ruleSetFolder);
		if (level != AnalysisLevel::Bugs)
		{
			arguments.push_back("/analyze:plugin");
			arguments.push_back(pluginFolder + "/EspXEngine.dll");
		}
		arguments.push_back("/external:anglebrackets");
		arguments.push_back("/external:W0");
		arguments.push_back("/analyze:external-");
		return arguments;
	}

	std::string MsvcRuleSetXml(AnalysisLevel level)
	{
		std::vector<std::string> includes;
		switch (level)
		{
		case AnalysisLevel::Bugs:
			includes = { "NativeMinimumRules.ruleset" };
			break;
		case AnalysisLevel::Recommended:
			includes = { "NativeRecommendedRules.ruleset", "CppCoreCheckLifetimeRules.ruleset", "CppCoreCheckConcurrencyRules.ruleset" };
			break;
		case AnalysisLevel::Full:
			includes = { "NativeRecommendedRules.ruleset", "CppCoreCheckRules.ruleset" };
			break;
		}
		std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
		xml += "<RuleSet Name=\"RedSquirrel " + AnalysisLevelName(level) + "\" ToolsVersion=\"17.0\">\n";
		for (const std::string& include : includes)
		{
			xml += "\t<Include Path=\"" + include + "\" Action=\"Default\" />\n";
		}
		xml += "</RuleSet>\n";
		return xml;
	}

	std::string ClangTidyChecks(AnalysisLevel level)
	{
		const std::string bugs = "-*,bugprone-*,-bugprone-easily-swappable-parameters,clang-analyzer-core.*,clang-analyzer-cplusplus.*,clang-analyzer-deadcode.*";
		const std::string recommended = bugs + ",performance-*,concurrency-*,cppcoreguidelines-pro-type-member-init,cppcoreguidelines-virtual-class-destructor,"
			"modernize-use-override,modernize-use-nullptr,misc-unused-*,misc-redundant-expression";
		const std::string full = recommended + ",cppcoreguidelines-*,modernize-*,readability-*,-modernize-use-trailing-return-type,"
			"-readability-identifier-length,-readability-magic-numbers,-cppcoreguidelines-avoid-magic-numbers";
		switch (level)
		{
		case AnalysisLevel::Bugs:
			return bugs;
		case AnalysisLevel::Full:
			return full;
		case AnalysisLevel::Recommended:
			break;
		}
		return recommended;
	}

	std::vector<std::string> ClangTidyArguments(const FileCommand& command, AnalysisLevel level, const std::string& compileDbFolder)
	{
		return { "--quiet", "-p", compileDbFolder, "--checks=" + ClangTidyChecks(level), command.file };
	}

	std::string OneFileCompileCommands(const FileCommand& command)
	{
		nlohmann::json entry = nlohmann::json::object();
		entry["directory"] = command.directory;
		entry["file"] = command.file;
		entry["arguments"] = command.arguments;
		nlohmann::json list = nlohmann::json::array();
		list.push_back(entry);
		return list.dump(1, '\t');
	}

	std::vector<SarifFinding> ParseClangTidyOutput(const std::string& text, const std::string& root, const std::string& version)
	{
		static const std::regex lineRegex(R"(^(.+?):(\d{1,9}):(\d{1,9}): (warning|error): (.*)$)");
		static const std::regex checkRegex(R"(^(.*) \[([^\]\s]+)\]$)");

		std::string rootPrefix = Slashes(root);
		while (!rootPrefix.empty() && rootPrefix.back() == '/')
		{
			rootPrefix.pop_back();
		}
		rootPrefix = Lower(rootPrefix) + "/";

		std::vector<SarifFinding> findings;
		std::set<std::tuple<std::string, int, std::string>> seen;
		std::istringstream stream(text);
		std::string line;
		while (std::getline(stream, line))
		{
			if (!line.empty() && line.back() == '\r')
			{
				line.pop_back();
			}
			std::smatch match;
			if (!std::regex_match(line, match, lineRegex))
			{
				continue;
			}
			SarifFinding finding;
			finding.tool = "clang-tidy";
			finding.toolVersion = version;
			finding.level = match[4].str();
			finding.line = std::stoi(match[2].str());
			finding.column = std::stoi(match[3].str());
			finding.endLine = finding.line;

			std::string message = match[5].str();
			std::smatch checkMatch;
			if (std::regex_match(message, checkMatch, checkRegex))
			{
				std::string check = checkMatch[2].str();
				const size_t comma = check.find(',');
				if (comma != std::string::npos)
				{
					check = check.substr(0, comma);
				}
				finding.ruleId = check;
				message = checkMatch[1].str();
			}
			else
			{
				finding.ruleId = "clang-diagnostic-error";
			}
			finding.message = message;

			std::string path = Slashes(match[1].str());
			if (root.size() > 0 && Lower(path).compare(0, rootPrefix.size(), rootPrefix) == 0)
			{
				path = path.substr(rootPrefix.size());
			}
			finding.path = path;

			const size_t dash = finding.ruleId.find('-');
			if (dash != std::string::npos && dash > 0 && dash + 1 < finding.ruleId.size())
			{
				const std::string group = finding.ruleId.substr(0, dash);
				if (group != "clang")
				{
					finding.helpUri = "https://clang.llvm.org/extra/clang-tidy/checks/" + group + "/" + finding.ruleId.substr(dash + 1) + ".html";
				}
			}
			if (seen.insert(std::make_tuple(finding.path, finding.line, finding.ruleId)).second)
			{
				findings.push_back(finding);
			}
		}
		return findings;
	}

	std::vector<std::string> CppcheckArguments(const FileCommand& command, AnalysisLevel level, const std::string& sarifFile)
	{
		std::vector<std::string> arguments = { "--output-format=sarif", "--output-file=" + sarifFile, "--quiet", "--inline-suppr",
			"--std=c++20", "--language=c++" };
		for (size_t index = 1; index < command.arguments.size(); ++index)
		{
			const std::string& argument = command.arguments[index];
			for (const char letter : { 'I', 'D' })
			{
				if (!IsOptionOf(argument, letter, command.msvcStyle))
				{
					continue;
				}
				std::string value = argument.substr(2);
				if (value.empty() && index + 1 < command.arguments.size())
				{
					value = command.arguments[++index];
				}
				if (!value.empty())
				{
					arguments.push_back(std::string("-") + letter + value);
				}
				break;
			}
		}
		if (level == AnalysisLevel::Recommended)
		{
			arguments.push_back("--enable=warning,performance,portability");
		}
		else if (level == AnalysisLevel::Full)
		{
			arguments.push_back("--enable=all");
			arguments.push_back("--suppress=missingIncludeSystem");
			arguments.push_back("--suppress=unusedFunction");
		}
		arguments.push_back(command.file);
		return arguments;
	}

	std::vector<std::unique_ptr<AnalysisProvider>> MakeAnalysisProviders(const std::vector<ToolInfo>& tools,
		const ProcessEnvironment& msvcEnvironment)
	{
		std::vector<std::unique_ptr<AnalysisProvider>> providers;
		for (const ToolInfo& tool : tools)
		{
			if (!tool.found)
			{
				continue;
			}
			if (tool.id == "msvc")
			{
				providers.push_back(std::make_unique<MsvcProvider>(tool, msvcEnvironment));
			}
			else if (tool.id == "clang-tidy")
			{
				providers.push_back(std::make_unique<ClangTidyProvider>(tool));
			}
			else if (tool.id == "cppcheck")
			{
				providers.push_back(std::make_unique<CppcheckProvider>(tool));
			}
		}
		return providers;
	}

#ifdef _WIN32
	namespace
	{
		// When vcvars cannot be run: INCLUDE built from the cl.exe folder and the newest Windows 10/11 SDK, which is all
		// /analyze:only needs (it never links).
		ProcessEnvironment MsvcFallbackEnvironment(const ToolInfo& msvc)
		{
			ProcessEnvironment environment;
			std::error_code error;
			std::string clPath = msvc.path;
			std::replace(clPath.begin(), clPath.end(), '\\', '/');
			const std::size_t bin = clPath.find("/bin/");
			if (bin == std::string::npos)
				return environment;
			const std::string toolsFolder = clPath.substr(0, bin);   // .../VC/Tools/MSVC/<version>
			std::string include = toolsFolder + "/include;" + toolsFolder + "/ATLMFC/include";
			const fs::path kits = "C:/Program Files (x86)/Windows Kits/10/Include";
			std::string newest;
			for (const fs::directory_entry& entry : fs::directory_iterator(kits, error))
			{
				const std::string name = entry.path().filename().string();
				if (entry.is_directory(error) && name.rfind("10.", 0) == 0 && fs::exists(entry.path() / "ucrt", error) && name > newest)
					newest = name;
			}
			if (!newest.empty())
				for (const char* part : { "ucrt", "shared", "um", "winrt", "cppwinrt" })
					include += ";" + (kits / newest / part).generic_string();
			environment.emplace_back("INCLUDE", include);
			return environment;
		}
	}
#endif

	ProcessEnvironment CaptureVcvarsEnvironment(const ToolInfo& msvc, const std::atomic<bool>* cancel)
	{
		ProcessEnvironment captured;
#ifdef _WIN32
		if (msvc.vcvars.empty())
		{
			return captured;
		}
		if (!ScriptsAllowed())
		{
			return MsvcFallbackEnvironment(msvc);   // vcvars is a .bat run through cmd: with scripts off the compiler's folders are set without it
		}
		const std::chrono::milliseconds timeout = std::chrono::seconds(60);
		const ProcessResult before = RunProcess("cmd.exe", { "/c", "set" }, fs::current_path(), {}, timeout, {}, cancel);
		// The call goes through a small .cmd file: a quoted path inside a cmd /c argument gets its quotes escaped by the
		// process layer, which cmd does not understand (vcvars then never ran and cl found no <thread>).
		std::error_code error;
		const fs::path scriptFile = fs::temp_directory_path(error) / "redsquirrel-vcvars.cmd";
		{
			std::ofstream script(scriptFile, std::ios::binary | std::ios::trunc);
			script << "@call \"" << msvc.vcvars << "\" >nul\r\n@set\r\n";
		}
		const ProcessResult after = RunProcess("cmd.exe", { "/d", "/c", scriptFile.string() }, fs::current_path(), {}, timeout, {}, cancel);
		fs::remove(scriptFile, error);
		if (after.output.find("INCLUDE=") == std::string::npos && after.output.find("Include=") == std::string::npos)
		{
			return MsvcFallbackEnvironment(msvc);
		}
		const std::map<std::string, std::string> beforeVariables = ParseSetOutput(before.output);
		const std::map<std::string, std::string> afterVariables = ParseSetOutput(after.output);
		static const std::set<std::string> wanted = { "include", "lib", "libpath", "path", "vctoolsinstalldir", "windowssdkdir" };
		static const char* const prefixes[] = { "vs", "vc", "ucrt", "windowssdk" };
		for (const std::string& name : EnvironmentDifference(beforeVariables, afterVariables))
		{
			const std::string lowered = Lower(name);
			bool keep = (wanted.count(lowered) > 0);
			for (const char* prefix : prefixes)
			{
				keep = keep || StartsWith(lowered, prefix);
			}
			if (keep)
			{
				captured.emplace_back(name, afterVariables.at(name));
			}
		}
#else
		(void)msvc;
		(void)cancel;
#endif
		return captured;
	}
}
