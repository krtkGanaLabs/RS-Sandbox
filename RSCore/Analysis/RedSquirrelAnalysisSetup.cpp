#include "RedSquirrelAnalysisSetup.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelAppSettings.h"

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;

		const char* const kAnalyserIds[] = { "msvc", "clang-tidy", "cppcheck" };
		const char* const kPathIds[] = { "msvc", "clang-tidy", "cppcheck", "cmake", "ninja" };
		constexpr size_t kMaxIncludeFolders = 200;

		std::string ReadWholeFile(const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::string Slashes(const fs::path& path)
		{
			return path.generic_string();
		}

		bool HasExtension(const fs::path& path, std::initializer_list<const char*> extensions)
		{
			std::string extension = path.extension().string();
			std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return std::any_of(extensions.begin(), extensions.end(), [&extension](const char* wanted) { return extension == wanted; });
		}

		bool IsSkippedFolder(const std::string& name)
		{
			static const std::set<std::string> skipped = { ".git", "build", "out", "third_party", "external", "node_modules" };
			return (skipped.count(name) != 0);
		}

		// Every folder under root (root too) that holds a header, skipping build and vendor folders.
		std::vector<std::string> HeaderFolders(const fs::path& root)
		{
			std::set<std::string> folders;
			std::error_code error;
			fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error);
			const fs::recursive_directory_iterator end;
			while (!error && it != end && folders.size() < kMaxIncludeFolders)
			{
				const fs::directory_entry entry = *it;
				std::error_code entryError;
				if (entry.is_directory(entryError))
				{
					if (IsSkippedFolder(entry.path().filename().string()))
						it.disable_recursion_pending();
				}
				else if (HasExtension(entry.path(), { ".h", ".hpp", ".hxx" }))
					folders.insert(Slashes(entry.path().parent_path()));
				it.increment(error);
			}
			return std::vector<std::string>(folders.begin(), folders.end());
		}

		// The C++ standard number the project says, else "20".
		std::string ProjectStandard(const fs::path& root)
		{
			std::smatch match;
			const std::string cmake = ReadWholeFile(root / "CMakeLists.txt");
			if (std::regex_search(cmake, match, std::regex(R"(CMAKE_CXX_STANDARD\s+(\d+))")))
				return match[1].str();
			std::error_code error;
			for (const fs::directory_entry& entry : fs::directory_iterator(root, error))
			{
				if (!entry.is_regular_file() || !HasExtension(entry.path(), { ".vcxproj" }))
					continue;
				const std::string project = ReadWholeFile(entry.path());
				if (std::regex_search(project, match, std::regex(R"(<LanguageStandard>stdcpp(\d+))")))
					return match[1].str();
			}
			return "20";
		}

		std::string StandardFlag(const std::string& standard, bool msvcStyle)
		{
			if (msvcStyle)
				return (standard == "23" ? std::string("/std:c++latest") : "/std:c++" + standard);
			return ("-std=c++" + standard);
		}

		std::vector<std::string> LastLines(const std::string& text, size_t count)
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
			if (lines.size() > count)
				lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(count));
			return lines;
		}
	}

	AnalysisChoices ReadAnalysisChoices(AppConfigStore& config)
	{
		AnalysisChoices choices;
		const nlohmann::json tools = nlohmann::json::parse(ReadSetting(config, "analysis_tools_on"), nullptr, false);
		if (tools.is_object())
			for (const auto& item : tools.items())
				if (item.value().is_boolean())
					choices.enabled[item.key()] = item.value().get<bool>();
		for (const char* id : kAnalyserIds)
			choices.levels[id] = AnalysisLevelFrom(ReadSetting(config, std::string("analysis_level_") + id));
		for (const char* id : kPathIds)
		{
			const std::string path = ReadSetting(config, std::string("analysis_path_") + id);
			if (!path.empty())
				choices.overrides[id] = path;
		}
		return choices;
	}

	void WriteAnalysisChoices(AppConfigStore& config, const AnalysisChoices& choices)
	{
		nlohmann::json tools = nlohmann::json::object();
		for (const auto& [id, on] : choices.enabled)
			tools[id] = on;
		WriteSetting(config, "analysis_tools_on", tools.dump());
		for (const char* id : kAnalyserIds)
		{
			const auto level = choices.levels.find(id);
			WriteSetting(config, std::string("analysis_level_") + id,
				AnalysisLevelName(level != choices.levels.end() ? level->second : AnalysisLevel::Recommended));
		}
		for (const char* id : kPathIds)
		{
			const auto path = choices.overrides.find(id);
			WriteSetting(config, std::string("analysis_path_") + id, path != choices.overrides.end() ? path->second : std::string());
		}
	}

	bool AnalyserOn(const AnalysisChoices& choices, const std::string& id, bool found)
	{
		const auto chosen = choices.enabled.find(id);
		return (chosen != choices.enabled.end() ? chosen->second : found);
	}

	AnalysisLevel AnalyserLevel(const AnalysisChoices& choices, const std::string& id)
	{
		const auto chosen = choices.levels.find(id);
		return (chosen != choices.levels.end() ? chosen->second : AnalysisLevel::Recommended);
	}

	CompileDb GuessCompileDb(const std::string& root, const std::vector<std::string>& relativeFiles, bool msvcStyle,
		const std::string& compiler)
	{
		CompileDb db;
		db.source = "guessed";
		db.location = root;
		const fs::path rootPath(root);
		const std::string standard = StandardFlag(ProjectStandard(rootPath), msvcStyle);
		std::vector<std::string> includes;
		for (const std::string& folder : HeaderFolders(rootPath))
			includes.push_back((msvcStyle ? "/I" : "-I") + folder);
		for (const std::string& relative : relativeFiles)
		{
			const fs::path relativePath(relative);
			if (!HasExtension(relativePath, { ".cpp", ".cc", ".cxx", ".c" }))
				continue;
			FileCommand command;
			command.file = Slashes(rootPath / relativePath);
			command.directory = Slashes(rootPath);
			command.compiler = compiler;
			command.msvcStyle = msvcStyle;
			command.arguments = { compiler, standard };
			if (msvcStyle)
				command.arguments.insert(command.arguments.end(), { "/EHsc", "/nologo", "/c" });
			else
				command.arguments.push_back("-c");
			command.arguments.insert(command.arguments.end(), includes.begin(), includes.end());
			command.arguments.push_back(command.file);
			db.commands.push_back(std::move(command));
		}
		return db;
	}

	std::vector<std::string> PrepareCompileDbArguments(const std::string& root, const std::string& outFolder, const ToolInfo& ninja,
		bool useMsvc)
	{
		std::vector<std::string> arguments = { "-S", root, "-B", outFolder, "-G", "Ninja", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
			"-DCMAKE_MAKE_PROGRAM=" + ninja.path, "-DCMAKE_BUILD_TYPE=Debug" };
		if (useMsvc)
		{
			arguments.push_back("-DCMAKE_C_COMPILER=cl");
			arguments.push_back("-DCMAKE_CXX_COMPILER=cl");
		}
		return arguments;
	}

	PrepareResult PrepareCompileDb(const std::string& root, const std::string& outFolder, const ToolInfo& cmake, const ToolInfo& ninja,
		const ToolInfo* msvc, const ProcessEnvironment& msvcEnvironment)
	{
		PrepareResult result;
		if (!fs::exists(fs::path(root) / "CMakeLists.txt"))
		{
			result.message = "No CMakeLists.txt here: use the guessed flags, or open the build folder Visual Studio made";
			return result;
		}
		if (!cmake.found || !ninja.found)
		{
			result.message = (!cmake.found ? "cmake was not found: " + cmake.why : "ninja was not found: " + ninja.why);
			return result;
		}
		const bool useMsvc = (msvc != nullptr && msvc->found);
		const auto started = std::chrono::steady_clock::now();
		const ProcessResult run = RunProcess(cmake.path, PrepareCompileDbArguments(root, outFolder, ninja, useMsvc), fs::path(root), {},
			std::chrono::minutes(10), useMsvc ? msvcEnvironment : ProcessEnvironment{});
		result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		const fs::path database = fs::path(outFolder) / "compile_commands.json";
		if (run.Succeeded() && fs::exists(database))
		{
			result.ok = true;
			result.folder = outFolder;
			const CompileDb db = ReadCompileCommands(ReadWholeFile(database), Slashes(database));
			result.message = "Ready: " + std::to_string(db.commands.size()) + " files";
			return result;
		}
		std::string text;
		for (const std::string& line : LastLines(run.output + "\n" + run.errors, 6))
			text += (text.empty() ? "" : "\n") + line;
		result.message = (run.timedOut ? "cmake took longer than 10 minutes" : text.empty() ? "cmake made no compile_commands.json" : text);
		return result;
	}
}
